#!/usr/bin/env python3
"""The I2C trigger on the scope, against a bus played by an RP2040-Zero debug probe running bench/i2c-source: every condition
at 100 kHz, 400 kHz, 1 MHz and 3.4 MHz, hands-off over the two USB cables, in a few minutes.

    python tools/host/i2cbench.py --target-off [--only NAME ...]
    python tools/host/i2cbench.py --check | --list

Connect: 1. Take the debug target OFF the probe's leads: SWCLK and SWDIO are driven push-pull at 3.3 V.
            --target-off says that this is done; without it nothing is driven.
         2. CH1's probe on SDA = GP13 = SWDIO, CH2's on SCL = GP12 = SWCLK, both ground clips on GND, both probes at 10X.
         3. The board runs the source from RAM (bench/i2c-source/README.md: picotool load -x). Leave the scope's keys alone.

Before anything is driven both lines must rest at about 3.3 V, on the source's pins and on the scope.
For each condition the trigger must take, a Single: both channels' record is read and decoded here, and the event asked for
must lie at the trigger. For each it must not, Normal, which has to wait while the bus goes on. Then SDA and SCL the
other way round (the source swaps them, the scope's DEC:I2C:SDA follows), slow edges, and the UART and edge triggers.
--check only reads: who is there, whether firmware and FPGA image have the trigger, both lines' levels.
Every exit gives the scope's settings back and lets the lines go. The results: a table, and out/i2cbench/<time>.json.
Exit code: 0 all passed, 1 something failed, was refused or cut short.
"""
from __future__ import annotations

import argparse
import contextlib
import dataclasses
import json
import re
import signal
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import hds25s  # noqa: E402

ERR = hds25s.HDS25SError
SOURCE = "FreeHDS I2C source"           # its USB product, bench/i2c-source/CMakeLists.txt
SOURCE_ID = "FreeHDS-I2C-source 1 "     # and its answer to `id`: name and version
RPI, PID_SOURCE, PID_PROBE, PID_BOOT = 0x2E8A, 0x000A, 0x000C, 0x0003
WIRING = ("take the debug target OFF the probe's leads, then CH1 to SDA/GP13/SWDIO, CH2 to SCL/GP12/SWCLK, both grounds to GND, "
          "both probes at 10X")

# Every name of the scope's I2C trigger (docs/scpi.md "I2C trigger"), by what a condition (Want) calls it
TRIG = ":TRIG:I2C"
NAME = {"type": f"{TRIG}:TYPE", "addr": f"{TRIG}:PATT:ADDR", "addr_mask": f"{TRIG}:PATT:ADDR:MASK", "rw": f"{TRIG}:DIR",
        "data": f"{TRIG}:PATT:DATA", "data_mask": f"{TRIG}:PATT:DATA:MASK", "data2": f"{TRIG}:PATT:DATA2",
        "data2_mask": f"{TRIG}:PATT:DATA2:MASK", "qual": f"{TRIG}:QUAL",
        "nth": f"{TRIG}:BYTE", "ack": f"{TRIG}:ACKN"}
STATUS, SDA = f"{TRIG}:STAT", "DEC:I2C:SDA"
UART = ":TRIG:UART"

SPEEDS = {100000: 1e-4, 400000: 5e-5, 1000000: 1e-5, 3400000: 5e-6}     # and s/div: a transaction fits before the trigger
SLOW, SLOW_DIV = 50000, 2e-4            # open drain, on the source's pull-ups
LEVEL, HYST = 1.65, 0.4                 # volts, of both lines; what the decoder here wants either side
SPIKE_S = 45e-9                         # shorter pulses are left out, as the trigger does up to 40 ns (docs/gateware-i2c.md)
# The trigger is at the event itself: the firmware takes the receiver's 18 clocks off (docs/scpi.md). Its place is a
# whole sample of the FPGA's 8 ns, seen here in the record's samples; the rest is the probes' edges
PLACE_S, PLACE_SAMPLES = 30e-9, 1.5
SLOW_PLACE_S = 1.5e-6                   # with open drain: an edge of some us, and the hysteresis on it
REST_V = 2.4, 4.2                       # a line at rest, about 3.3 V by the source's weak pull-ups
SINGLE_S, WAIT_S, LIMIT_S = 4.0, 0.6, 900.0     # a Single; before Normal is judged (a capture from before); the whole run
STATES = 10

# kept() gives them back in this order within each of its ranks: what limits a setting comes before it
KEYS = (
    *(f"CHAN{ch}:{k}" for k in ("PROB", "SCAL", "OFFS", "COUP", "BWL", "DISP") for ch in (1, 2)),
    "TIM:SCAL", "TIM:OFFS", "ACQ:MODE", "ACQ:TYPE", "ACQ:MDEP", "ACQ:ROLL", "TRIG:COUP", "TRIG:EDGE:SOUR", "TRIG:EDGE:SLOP",
    "TRIG:EDGE:NREJ", "DEC:PROT", SDA, *(f"DEC:UART:{k}" for k in ("BAUD", "BITS", "PAR", "STOP", "POL", "SOUR")),
    *(f"{UART}:{k}" for k in ("TYPE", "QUAL", "DATA", "BURS")), *NAME.values(), "TRIG:MODE", "TRIG:HOLD", "TRIG:EDGE:LEV", "TRIG:SWE",
    "WAV:SOUR", "WAV:POIN", "WAV:STAR", "WAV:STOP",
)  # fmt: skip


# --- what is asked for, and what a record holds ---------------------------------------------------------------


@dataclasses.dataclass
class Want:
    """A trigger condition; None: any."""

    type: str  # STAR STOP REST ADDR DATA NACK
    addr: int | None = None
    addr_mask: int = 0x7F
    rw: str = "EITH"  # READ WRIT
    data: int | None = None
    data_mask: int = 0xFF
    data2: int | None = None
    data2_mask: int = 0xFF
    qual: str = "EQU"  # NOT GRE LESS
    nth: int | None = None
    ack: str = "ANY"  # ACK NACK

    def commands(self) -> list[str]:
        """All of it each time, a mask after its value."""
        out = []
        for k, name in NAME.items():
            v = getattr(self, k)
            if k.endswith("_mask"):
                if getattr(self, k[:-5]) is not None:
                    out.append(f"{name} {v}")
            else:
                out.append(f"{name} {('ANY' if k == 'nth' else -1) if v is None else v}")
        return out

    def fits(self, e: Event) -> bool:
        if self.type in ("STAR", "STOP", "REST"):
            # "S?": the record's first START, which may be a repeated one
            return e.kind in {"STAR": ("S", "R", "S?"), "STOP": ("P",), "REST": ("R", "S?")}[self.type]
        if e.kind != "B" or (self.addr is not None and (e.addr ^ self.addr) & self.addr_mask):
            return False
        if self.rw != "EITH" and e.read != (self.rw == "READ"):
            return False
        if self.type == "NACK":
            return not e.ack
        if self.ack != "ANY" and e.ack != (self.ack == "ACK"):
            return False
        if self.type == "ADDR":
            return e.nth == 0
        place, value, wanted, mask = e.nth, e.value, self.data, self.data_mask
        if self.data2 is not None:  # DATA is the byte before
            if e.nth < 2 or (self.data is not None and (e.before ^ self.data) & self.data_mask):
                return False
            place, wanted, mask = e.nth - 1, self.data2, self.data2_mask
        if place < 1 or (self.nth is not None and place != self.nth):
            return False
        if wanted is None:
            return True
        a, b = value & mask, wanted & mask
        return {"EQU": a == b, "NOT": a != b, "GRE": a > b, "LESS": a < b}[self.qual]


@dataclasses.dataclass
class Event:
    kind: str  # S START, R repeated START, S? one or the other, P STOP, B a whole byte
    t: float  # its SDA edge, or SCL's rise at the acknowledge
    value: int = 0  # the address as sent, or the byte
    ack: bool = False
    nth: int = 0  # 0 the address, 1 the first byte after it
    addr: int = 0
    read: bool = False
    before: int = 0

    def __str__(self) -> str:
        if self.kind != "B":
            return {"S": "START", "R": "repeated START", "S?": "START", "P": "STOP"}[self.kind]
        text = f"{self.addr:02X}{'R' if self.read else 'W'}" if self.nth == 0 else f"{self.value:02X}"
        return text + ("+" if self.ack else "-")


def edges(t: np.ndarray, v: np.ndarray, shortest: float) -> tuple[bool, list[tuple[float, bool]]]:
    """The line's level at the record's start, and its edges (time at LEVEL, level after). Pulses under SHORTEST are left out."""
    state = np.where(v > LEVEL + HYST, 1, np.where(v < LEVEL - HYST, -1, 0))
    at = np.flatnonzero(state)
    if not len(at):
        return True, []
    out: list[tuple[float, bool]] = []
    for k in np.flatnonzero(np.diff(state[at])):
        a, b = at[k], at[k + 1]
        up = bool(state[b] > 0)
        seg = v[a : b + 1]
        i = a + int(np.flatnonzero(seg[1:] > LEVEL if up else seg[1:] <= LEVEL)[0])
        when = float(t[i] + (LEVEL - v[i]) / (v[i + 1] - v[i]) * (t[i + 1] - t[i]))
        if out and when - out[-1][0] < shortest:
            out.pop()
        else:
            out.append((when, up))
    return bool(state[at[0]] > 0), out


def decode(t: np.ndarray, sda: np.ndarray, scl: np.ndarray) -> list[Event]:
    """The bus's events as the scope's decoder means them (src/decode/i2c.c), with their times."""
    shortest = max(SPIKE_S, 1.2 * (t[1] - t[0]))  # one sample alone may be a spike, too
    (d, d_edges), (c, c_edges) = edges(t, sda, shortest), edges(t, scl, shortest)
    out: list[Event] = []
    frame: bool | None = None  # None: not known yet, the record began somewhere
    first, bits, v, nth, addr, read, before = False, 0, 0, 0, 0, False, 0
    for when, is_scl, up in sorted([(a, True, u) for a, u in c_edges] + [(a, False, u) for a, u in d_edges]):
        if not is_scl:
            d = up
            if not c:
                continue
            out.append(Event("P" if up else {None: "S?", True: "R", False: "S"}[frame], when))
            frame, first, bits, v = not up, not up, 0, 0
            continue
        c = up
        if not up or not frame:
            continue
        if bits < 8:
            v, bits = v << 1 | d, bits + 1
            continue
        if first:
            addr, read, nth = v >> 1, bool(v & 1), 0
        else:
            nth += 1
        out.append(Event("B", when, v, not d, nth, addr, read, before))
        first, bits, before, v = False, 0, v, 0
    return out


def told(events: list[Event], t: float = 0.0) -> str:
    """The transaction under way at T as the source writes it, "" if the record doesn't hold all of it."""
    begin = [i for i, e in enumerate(events) if e.kind in ("S", "S?") and e.t <= t + 1e-6]
    if not begin:
        return ""
    out = ""
    for e in events[begin[-1] :]:
        if e.kind == "P":
            return out + "P"
        out += (" S" if out else "S") if e.kind != "B" else str(e) if out.endswith("S") else f" {e}"
    return ""


def sent(script: str) -> str:
    """What a script's transactions look like, as a pattern: no stretching, no spikes, any byte for one that counts."""
    plain = re.sub(r"~\d+ ?|\^[DC]", "", script).replace("P S", "P|S")
    return "|".join(re.escape(p).replace(r"\#", "[0-9A-F]{2}") for p in plain.split("|"))


def place(dt: float, slow: bool = False) -> float:
    """How far from the trigger the event may lie."""
    return PLACE_S + PLACE_SAMPLES * dt + (SLOW_PLACE_S if slow else 0)


def at_trigger(t: np.ndarray, events: list[Event], want: Want, script: str, slow: bool = False) -> tuple[str, float | None]:
    """What is wrong with the record ("" nothing), and the event's place in seconds."""
    near = sorted(events, key=lambda e: abs(e.t))
    if not near:
        return "nothing to decode in the record", None
    fit = next((e for e in near if want.fits(e)), None)
    here = f"nearest: {near[0]} at {near[0].t * 1e9:+.0f} ns"
    if fit is None:
        return f"the event is nowhere in the record ({here})", None
    if abs(fit.t) > place(t[1] - t[0], slow):
        return f"the event is {fit.t * 1e9:+.0f} ns from the trigger ({here})", fit.t
    whole = told(events, fit.t)
    if whole and not re.fullmatch(sent(script), whole):
        return f"the record reads {whole}, sent was {script}", fit.t
    return "", fit.t


# --- the conditions -------------------------------------------------------------------------------------------

WRITE = "S50W+ 12+ 34+ 56+P"
RESTART = "S50W+ 10+ S50R+ 21+ 22-P"
SPLIT = "S50W+ 12+P S50W+ 34+P"
SPIKES = "S50W+ ^C12+ ^D34+ ^D56+P"  # on 34's third bit, a 1, SDA's spike looks like a repeated START
W = Want
# name: (what the source sends, the condition, whether it must trigger, in words). ~? is a stretch of four bits
CASES: dict[str, tuple[str, Want, bool, str]] = {
    "start": (WRITE, W("STAR"), True, "a START"),
    "stop": (WRITE, W("STOP"), True, "a STOP"),
    "restart": (RESTART, W("REST"), True, "a repeated START"),
    "address": (WRITE, W("ADDR", 0x50), True, "address 50"),
    "address-any": (WRITE, W("ADDR"), True, "any address"),
    "address-mask": ("S53W+ 12+P", W("ADDR", 0x50, 0x7C), True, "address 50 to 53 by its mask"),
    "address-write": (RESTART, W("ADDR", 0x50, rw="WRIT"), True, "address 50 to write, a read of it beside"),
    "address-read": (RESTART, W("ADDR", 0x50, rw="READ"), True, "address 50 to read, a write to it beside"),
    "address-ack": (WRITE, W("ADDR", 0x50, ack="ACK"), True, "address 50 acknowledged"),
    "address-nack": ("S51W-P", W("ADDR", 0x51, ack="NACK"), True, "address 51 that nobody answers"),
    "data": (WRITE, W("DATA", data=0x34), True, "the byte 34"),
    "data-address": (WRITE, W("DATA", 0x50, rw="WRIT", data=0x34), True, "the byte 34 written to 50"),
    "data-not": (WRITE, W("DATA", data=0x12, qual="NOT"), True, "a byte not 12"),
    "data-greater": (WRITE, W("DATA", data=0x34, qual="GRE"), True, "a byte over 34"),
    "data-less": (WRITE, W("DATA", data=0x34, qual="LESS"), True, "a byte under 34"),
    "data-mask": (WRITE, W("DATA", data=0x30, data_mask=0xF0), True, "a byte 30 to 3F by its mask"),
    "data-nth": (WRITE, W("DATA", nth=3), True, "the third byte, any"),
    "data-two": (WRITE, W("DATA", data=0x34, data2=0x56), True, "the bytes 34 56"),
    "data-refused": (RESTART, W("DATA", ack="NACK"), True, "a byte not acknowledged"),
    "nack": ("S51W-P", W("NACK"), True, "any missing acknowledge"),
    "ten-bit": ("S7AW+ A5+ 5A+P", W("DATA", 0x7A, rw="WRIT", data=0xA5, data2=0x5A, nth=1), True, "5A to the 10-bit address 2A5"),
    "no-less": (WRITE, W("DATA", data=0x12, qual="LESS"), False, "a byte under 12, the least sent"),
    "no-greater": (WRITE, W("DATA", data=0x56, qual="GRE"), False, "a byte over 56, the greatest sent"),
    "count": ("S50W+ #+P", W("DATA", data=0x5A), True, "one value in 256 of a byte that counts"),
    "stretch": ("S50W+ ~? 12+ ~? 34+P", W("DATA", data=0x34), True, "the byte 34 with a stretched clock"),
    "spikes": (SPIKES, W("DATA", data=0x34), True, "the byte 34 among 29 ns spikes"),
    "no-address": (WRITE, W("ADDR", 0x51), False, "address 51, never sent"),
    "no-read": (WRITE, W("ADDR", 0x50, rw="READ"), False, "a read, only writes sent"),
    "no-address-nack": (WRITE, W("ADDR", 0x50, ack="NACK"), False, "address 50 refused, it answers"),
    "no-data": (WRITE, W("DATA", data=0x35), False, "the byte 35, never sent"),
    "no-data-address": (WRITE, W("DATA", 0x51, data=0x34), False, "the byte 34 to 51, sent to 50"),
    "no-data-nth": (WRITE, W("DATA", data=0x34, nth=1), False, "34 as the first byte, it is the second"),
    "no-fourth": (WRITE, W("DATA", nth=4), False, "a fourth byte of three"),
    "no-two": (SPLIT, W("DATA", data=0x12, data2=0x34), False, "12 34 in a row, a STOP between them"),
    "no-restart": (SPLIT, W("REST"), False, "a repeated START, none sent"),
    "no-nack": (WRITE, W("NACK"), False, "a missing acknowledge, none missing"),
    "no-spike": (SPIKES, W("REST"), False, "a repeated START, only 29 ns spikes on SDA"),
}
SWAPPED = ("start", "stop", "address", "data-two", "nack", "no-address")
SLOW_ONES = ("start", "stop", "address", "data-two", "no-address")
GROUPS = {
    "swap": "SDA and SCL the other way round, at 100 kHz and 3.4 MHz: " + ", ".join(SWAPPED),
    "slow-edges": f"open drain at {SLOW // 1000} kHz: " + ", ".join(SLOW_ONES),
    "uart": "the UART trigger still works: the byte 41 at 100 kbaud",
    "edge": "the edge trigger still works: SCL's falls",
}


# --- the source -----------------------------------------------------------------------------------------------


def find_source(ports=None) -> str:
    """The source's serial port, by its USB identity."""
    if ports is None:
        from serial.tools import list_ports

        ports = list_ports.comports()
    ours = [p for p in ports if p.vid == RPI and p.pid == PID_SOURCE and p.product == SOURCE]
    if len(ours) == 1:
        return ours[0].device
    if ours:
        raise ERR(f"{len(ours)} boards run the I2C source: unplug all but the one on the scope's probes")
    load = "load it: bench/i2c-source/README.md (picotool load -x, into RAM)"
    if any(p.vid == RPI and p.pid == PID_PROBE for p in ports):
        raise ERR(f"the board still runs the debug probe's firmware; {load}")
    raise ERR(f"no board with the I2C source on USB; {load}")


class Source:
    """bench/i2c-source over its serial port; closing the port alone already lets its lines go."""

    def __init__(self, port, sleep=time.sleep, clock=time.monotonic):
        self.port, self.sleep, self.clock, self.now = port, sleep, clock, {}
        try:
            port.write(b"\n")  # the end of a line another program left, and its answer let go
            sleep(0.2)
            port.reset_input_buffer()
            self.id = self.ask("id")
            if not self.id.startswith(SOURCE_ID):
                raise ERR(f"the board answers {self.id!r}, not {SOURCE_ID.strip()!r}: load this version's bench/i2c-source")
            self.stop()
        except BaseException:
            port.close()
            raise

    def ask(self, line: str) -> str:
        """The reply's last line without its "ok "."""
        self.port.write(line.encode() + b"\n")
        end, got = self.clock() + 3.0, b""
        while self.clock() < end:
            got += self.port.readline()  # returns early at its own timeout
            if not got.endswith(b"\n"):
                continue
            text, got = got.decode("ascii", "replace").strip(), b""
            if text == "ok" or text.startswith("ok "):
                return text[3:]
            if text.startswith("error"):
                raise ERR(f"the I2C source refused {line!r}: {text[6:]}")
        raise ERR(f"the I2C source doesn't answer {line!r}")

    def status(self) -> dict[str, str]:
        return {k: v.strip('"') for k, v in re.findall(r'(\w+)=("[^"]*"|\S+)', self.ask("status"))}

    def stop(self) -> None:
        self.ask("stop")
        end = self.clock() + 2.0
        while self.status()["state"] != "idle":
            if self.clock() > end:
                raise ERR("the I2C source doesn't stop")
            self.sleep(0.02)

    def play(self, script: str, speed: int, swap: bool = False, slow: bool = False) -> None:
        """Runs a script over and over; nothing is done if it runs already."""
        want = {"script": script, "speed": speed, "swap": swap, "slow": slow}
        if self.now == want:
            return
        self.now = {}
        self.stop()
        for cmd in ("mode pushpull", f"speed {speed}", *(["mode opendrain"] if slow else []), f"swap {'on' if swap else 'off'}",
                    "pause 1000", f"send {script}", "run"):  # fmt: skip
            self.ask(cmd)
        self.now = want

    def count(self) -> int:
        return int(self.status()["count"])

    def close(self) -> None:
        try:
            self.stop()
        finally:
            self.port.close()


def open_source() -> Source:
    import serial

    return Source(serial.Serial(find_source(), 115200, timeout=0.2, write_timeout=2.0, exclusive=True))


# --- the scope ------------------------------------------------------------------------------------------------


def able(s) -> dict[str, str]:
    """The scope this is for, or a refusal in plain words. Only asks."""
    idn = s.query("*IDN?").split(",")
    if idn[0] != "FreeHDS" or len(idn) < 4 or idn[3].startswith("loader"):
        raise ERR(f"refused: this needs FreeHDS, and here answers {' '.join(idn[:2])}")
    image = (s.query(":SYST:GATE:INFO?").split(",") + [""])[1]
    s.write("*CLS")
    status = s.query(f"{STATUS}?")
    if not status.startswith(("OK,", "ONECHAN,")):
        err = s.query("SYST:ERR?")
        if err.startswith("-241"):
            raise ERR(f"refused: the FPGA image has no I2C trigger (-241; image: {image or 'unknown'}). It needs one with FEATURES bit 13")
        if err.startswith("-113"):
            raise ERR(f"refused: firmware {idn[3]} doesn't know the I2C trigger (-113): update it")
        raise ERR(f"refused: {STATUS}? answers {status} ({err})")
    return {"model": idn[1], "firmware": idn[3], "image": image, "trigger": status}


@contextlib.contextmanager
def ends():
    """SIGTERM and SIGHUP end a run as Ctrl-C does, so that everything is given back."""

    def stop(*_):
        raise KeyboardInterrupt

    names = [n for n in ("SIGTERM", "SIGHUP") if hasattr(signal, n)]
    was = {n: signal.signal(getattr(signal, n), stop) for n in names}
    was["SIGINT"] = signal.getsignal(signal.SIGINT)
    try:
        yield
    finally:
        for n, h in was.items():
            signal.signal(getattr(signal, n), h)


def deaf() -> None:
    """A second Ctrl-C can't cut the giving back short; ends() listens again."""
    for n in ("SIGINT", "SIGTERM", "SIGHUP"):
        if hasattr(signal, n):
            signal.signal(getattr(signal, n), signal.SIG_IGN)


class Bench:
    def __init__(self, s, src: Source, sleep=time.sleep, clock=time.monotonic, limit: float = LIMIT_S, say=print):
        self.s, self.src, self.sleep, self.clock, self.say = s, src, sleep, clock, say
        self.end = clock() + limit
        self.results: list[dict] = []
        self.div = 0.0
        self.was: dict[str, str] = {}  # the settings as found
        self.left: list[str] = []  # levels not given back

    def set(self, *cmds: str) -> None:
        for c in cmds:
            self.s.write(c)

    def errors(self) -> str:
        """The first error queued since the last call, "" for none."""
        first = ""
        for _ in range(20):
            e = self.s.query("SYST:ERR?")
            if e.startswith("0"):
                break
            first = first or e
        return first

    def must_set(self, *cmds: str) -> None:
        self.set(*cmds)
        err = self.errors()
        if err:
            raise ERR(f"the scope refused one of {'; '.join(cmds)}: {err}")

    def in_time(self) -> None:
        if self.clock() > self.end:
            raise ERR("the time limit of the whole run is over")

    def note(self, name: str, speed: int, wrong: str, got: str, at: float | None = None) -> bool:
        self.results.append({"name": name, "speed": speed, "ok": not wrong, "got": wrong or got,
                             "place_ns": None if at is None else round(at * 1e9, 1)})  # fmt: skip
        self.say(f"{'FAIL' if wrong else 'ok  '} {speed / 1000:6g} kHz  {name}: {wrong or got}")
        return not wrong

    # settings

    def base(self, div: float = 1, offsets: tuple[float, float] = (0.5, -3.5)) -> None:
        """Both channels on 3.3 V lines at 10X, 1 V/div, one above the other; 8000 samples a record."""
        for ch, offset in enumerate(offsets, 1):
            self.must_set(f"CHAN{ch}:PROB 10", f"CHAN{ch}:SCAL {div:g}", f"CHAN{ch}:OFFS {offset}", f"CHAN{ch}:COUP DC", f"CHAN{ch}:BWL OFF")
        self.must_set("ACQ:MODE RTIM", "ACQ:TYPE NORM", "ACQ:ROLL OFF", "ACQ:MDEP 8000", "TIM:OFFS 0", "TRIG:COUP DC", "TRIG:EDGE:NREJ OFF",
                      "TRIG:HOLD 0", "WAV:POIN 0", "WAV:STAR 1", "WAV:STOP 8000")  # fmt: skip

    def timebase(self, div: float) -> None:
        if div != self.div:
            self.must_set(f"TIM:SCAL {div:.9f}")
            self.div = div

    def levels(self) -> None:
        self.must_set(*(c for ch in (2, 1) for c in (f"TRIG:EDGE:SOUR CHAN{ch}", f"TRIG:EDGE:LEV {LEVEL}")))

    def i2c(self, sda: int) -> None:
        """The I2C trigger; choosing it sets both levels from the signals, so ours come after."""
        self.must_set("TRIG:SWE NORM", "RUN", f"{SDA} CHAN{sda}", "TRIG:MODE I2C")
        self.levels()
        got = self.s.query(f"{STATUS}?")
        if got != f"OK,CHAN{sda}":
            raise ERR(f"the I2C trigger isn't ready: {STATUS}? answers {got}")

    # captures

    def single(self) -> bool:
        self.set("SING")
        end = self.clock() + SINGLE_S
        while self.clock() < end:
            self.in_time()
            self.sleep(0.03)
            if self.s.query("TRIG:STAT?") == "STOP":
                return True
        self.set("STOP")
        self.sleep(0.1)
        if self.s.query("TRIG:STAT?") != "STOP":
            self.set("STOP")  # the first lets a capture under way finish
        self.errors()
        return False

    def record(self) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
        """Seconds from the trigger, and both channels' volts, of the capture that is stopped."""
        for _ in range(5):
            try:
                (t, a), (_, b) = self.s.waveform(1), self.s.waveform(2)
                if len(t) >= 1000 and len(a) == len(b):
                    return t, a, b
            except (IndexError, ValueError, ERR):  # NAN: none yet
                self.s.link.drain()
            self.errors()
            self.sleep(0.2)
        raise ERR("no record to read after a Single")

    def takes(self, name: str, speed: int, want: Want, script: str, sda: int = 1, slow: bool = False) -> bool:
        """The condition's event comes, and a Single has it at the trigger."""
        if not self.single():
            return self.note(name, speed, f"no trigger within {SINGLE_S:g} s", "")
        t, a, b = self.record()
        wrong, at = at_trigger(t, decode(t, *((a, b) if sda == 1 else (b, a))), want, script, slow)
        return self.note(name, speed, wrong, "" if at is None else f"at {at * 1e9:+.0f} ns", at)

    def waits(self, name: str, speed: int) -> bool:
        """The bus goes on and Normal, set by case(), waits."""
        before = self.src.count()
        self.sleep(WAIT_S)
        got = []
        for _ in range(STATES):
            self.in_time()
            got.append(self.s.query("TRIG:STAT?"))
            self.sleep(0.03)
        gone = self.src.count() - before
        if set(got) != {"WAIT"}:
            return self.note(name, speed, f"must wait, and read {', '.join(sorted(set(got)))}", "")
        if gone < 20:
            return self.note(name, speed, f"the source sent only {gone} transactions meanwhile", "")
        return self.note(name, speed, "", f"waits through {gone} transactions")

    # checks

    def at_rest(self) -> None:
        """Before anything is driven: a debug target or a wrong lead would hold a line elsewhere."""
        self.base(div=2, offsets=(0, 0))
        self.timebase(1e-4)
        self.must_set("TRIG:SWE AUTO", "RUN")
        self.sleep(0.8)
        if not at_rest(self.s, self.src, self.say, certain=True):
            raise ERR(f"refused, nothing was driven: the lines don't rest at 3.3 V. {WIRING[0].upper()}{WIRING[1:]}")
        self.base()

    def wiring(self) -> None:
        """Both leads are where they belong, seen by an edge trigger; else what to change."""
        speed = 100000
        self.timebase(SPEEDS[speed])
        self.src.play(WRITE, speed)
        self.must_set("TRIG:MODE EDGE", "TRIG:EDGE:SLOP NEG", "TRIG:SWE AUTO", "RUN")
        self.levels()
        self.sleep(0.5)
        if not self.single():
            self.set("TRIG:SWE AUTO", "RUN")
            self.sleep(0.5)
            self.set("STOP")
            self.sleep(0.2)
        t, a, b = self.record()
        span = [float(np.percentile(v, 99) - np.percentile(v, 1)) for v in (a, b)]
        for ch, v in enumerate(span, 1):
            if not 2.5 < v < 4.5:
                lead = ("SDA (GP13, SWDIO)", "SCL (GP12, SWCLK)")[ch - 1]
                raise ERR(f"CH{ch} sees {v:.2f} V peak to peak, not {lead}'s 3.3 V. {WIRING[0].upper()}{WIRING[1:]}")
        if not self.reads(decode(t, a, b)):
            raise ERR("the leads are the wrong way round: CH1 belongs on SDA (GP13, SWDIO), CH2 on SCL (GP12, SWCLK)"
                      if self.reads(decode(t, b, a))
                      else f"both channels have a signal, but not the source's I2C. {WIRING[0].upper()}{WIRING[1:]}")  # fmt: skip

    @staticmethod
    def reads(events: list[Event]) -> bool:
        return any(re.fullmatch(sent(WRITE), told(events, e.t)) for e in events)

    def case(self, name: str, speed: int, div: float, sda: int = 1, slow: bool = False, prefix: str = "") -> None:
        self.in_time()
        script, want, must, _ = CASES[name]
        script = script.replace("~?", f"~{max(1, round(4e6 / speed))}")
        self.set("TRIG:SWE NORM", "RUN")  # stopped, the timebase would only zoom the last record
        self.timebase(div)
        self.src.play(script, speed, swap=sda == 2, slow=slow)
        self.set(*want.commands())
        err = self.errors()
        if err:
            self.note(prefix + name, speed, f"a setting was refused: {err}", "")
        elif must:
            self.takes(prefix + name, speed, want, script, sda, slow)
        else:
            self.waits(prefix + name, speed)

    def swap(self) -> None:
        self.src.play(WRITE, 100000, swap=True)
        self.i2c(sda=2)
        for speed in (100000, 3400000):
            for name in SWAPPED:
                self.case(name, speed, SPEEDS[speed], sda=2, prefix="swap ")

    def slow_edges(self) -> None:
        self.src.play(WRITE, SLOW, slow=True)
        self.i2c(sda=1)
        for name in SLOW_ONES:
            self.case(name, SLOW, SLOW_DIV, slow=True, prefix="slow-edges ")

    def uart(self) -> None:
        baud, bit = 100000, 1e-5
        self.set("TRIG:SWE NORM", "RUN")
        self.timebase(1e-4)
        self.src.play("U55 U41 U0D", baud)
        self.must_set("TRIG:MODE EDGE", "DEC:PROT UART", f"DEC:UART:BAUD {baud}", "DEC:UART:BITS 8", "DEC:UART:PAR NONE", "DEC:UART:STOP 1",
                      "DEC:UART:POL NORM", "DEC:UART:SOUR CHAN1", f"{UART}:TYPE RDAT", f"{UART}:QUAL EQU", f"{UART}:DATA 65",
                      f"{UART}:BURS OFF", "TRIG:MODE UART")  # fmt: skip
        self.levels()
        if not self.single():
            self.note("uart", baud, f"no trigger within {SINGLE_S:g} s", "")
        else:
            t, a, _ = self.record()
            start = -9.5 * bit  # the trigger is in the middle of the stop bit
            bits = [float(np.interp(start + (k + 0.5) * bit, t, a)) > LEVEL for k in range(10)]
            value = sum(b << k for k, b in enumerate(bits[1:9]))
            _, found = edges(t, a, SPIKE_S)
            off = min((when - start for when, up in found if not up), key=abs, default=1.0)
            right = not bits[0] and bits[9] and value == 0x41 and abs(off) < bit / 8
            self.note("uart", baud, "" if right else f"at the trigger is {value:02X}, its start bit {off * 1e6:+.2f} us off",
                      f"41, at {off * 1e9:+.0f} ns", off)  # fmt: skip

    def edge(self) -> None:
        speed = 400000
        self.set("TRIG:SWE NORM", "RUN")
        self.timebase(SPEEDS[speed])
        self.src.play(WRITE, speed)
        self.must_set("TRIG:MODE EDGE", "TRIG:EDGE:SLOP NEG", "TRIG:EDGE:SOUR CHAN2", f"TRIG:EDGE:LEV {LEVEL}")
        if not self.single():
            self.note("edge", speed, f"no trigger within {SINGLE_S:g} s", "")
            return
        t, _, b = self.record()
        off = min((when for when, up in edges(t, b, SPIKE_S)[1] if not up), key=abs, default=1.0)
        self.note("edge", speed, "" if abs(off) <= place(t[1] - t[0]) else f"SCL's nearest fall is {off * 1e9:+.0f} ns from the trigger",
                  f"at {off * 1e9:+.0f} ns", off)  # fmt: skip

    def run(self, names: list[str]) -> None:
        self.at_rest()
        self.wiring()
        cases = [n for n in names if n in CASES]
        if cases and not any(CASES[n][2] for n in cases):
            cases.insert(0, "start")  # waiting proves nothing of a trigger that never comes
        if cases:
            self.i2c(sda=1)
        for speed, div in SPEEDS.items() if cases else ():
            for name in cases:
                self.case(name, speed, div)
        for name, group in (("swap", self.swap), ("slow-edges", self.slow_edges), ("uart", self.uart), ("edge", self.edge)):
            if name in names:
                group()


def level_pair(b: Bench) -> tuple[float, float]:
    """The first and second trigger level of the source, under the coupling and type set."""
    first, low, high = (float(b.s.query(f"TRIG:{k}?")) for k in ("EDGE:LEV", "LEV:LOW", "LEV:HIGH"))
    return first, high if abs(first - low) < abs(first - high) else low


def read_levels(b: Bench, coupling: str) -> dict[int, tuple[float, float]]:
    """Both channels' levels. The scope keeps two for DC and two for AC and LF reject (src/scope_priv.h); AC's can't be
    reached while a serial trigger is the type."""
    b.set(f"TRIG:COUP {coupling}")
    out = {}
    for ch in (1, 2):
        b.set(f"TRIG:EDGE:SOUR CHAN{ch}")
        out[ch] = level_pair(b)
    return out


def give_levels(b: Bench, coupling: str, was: dict[int, tuple[float, float]]) -> None:
    """Writes only what has changed: a level off the screen, which the scope keeps, would be cut by its own setting."""
    same = lambda x, y: all(hds25s._same(f"{p:g}", f"{q:g}") for p, q in zip(x, y))  # noqa: E731
    for ch, now in read_levels(b, coupling).items():
        if same(now, was[ch]):
            continue
        # With the first level at the screen's top, the one set as the low one is the second (featcheck.py)
        b.set(f"TRIG:EDGE:SOUR CHAN{ch}", "TRIG:EDGE:LEV 40000", f"TRIG:LEV:LOW {was[ch][1]:g}", f"TRIG:EDGE:LEV {was[ch][0]:g}")
        now = level_pair(b)
        if not same(now, was[ch]):
            b.left.append(f"CH{ch}'s {coupling} trigger levels are {now[0]:g} and {now[1]:g} V, were {was[ch][0]:g} and {was[ch][1]:g}")


@contextlib.contextmanager
def borrowed(b: Bench):
    """The scope with both channels on. On every exit the source stops and all settings go back, with every trigger level of
    both channels, which kept() alone would lose."""
    s = b.s
    with s.kept(*KEYS) as was:
        b.was = was
        levels: dict[str, dict[int, tuple[float, float]]] = {}
        try:
            b.set("TRIG:MODE EDGE", "RUN", "CHAN1:DISP ON", "CHAN2:DISP ON")
            for coupling in ("AC", "DC"):
                levels[coupling] = read_levels(b, coupling)
            b.errors()
            yield
        finally:
            deaf()
            try:
                b.src.close()  # first of all: its lines are inputs again
            except (ERR, OSError) as e:
                b.say(f"the I2C source: {e}. Its lines are let go as its port closes; unplug it if in doubt")
            s.link.drain()
            b.set("TRIG:MODE EDGE", "TRIG:EDGE:SLOP POS", "ACQ:TYPE NORM", "RUN", "CHAN1:DISP ON", "CHAN2:DISP ON")
            b.set(*(f"CHAN{ch}:{k} {was[f'CHAN{ch}:{k}']}" for k in ("PROB", "SCAL", "OFFS") for ch in (1, 2)))
            if "AC" in levels:
                give_levels(b, "AC", levels["AC"])
            # The type before DC's levels: choosing I2C sets both to the middle of their signals (scope_pick_i2c)
            b.set(f"TRIG:MODE {was['TRIG:MODE']}")
            if "DC" in levels:
                give_levels(b, "DC", levels["DC"])
            b.set(f"TRIG:COUP {was['TRIG:COUP']}", f"TRIG:EDGE:SOUR {was['TRIG:EDGE:SOUR']}", "*CLS")


# --- the commands ---------------------------------------------------------------------------------------------


def table(results: list[dict]) -> str:
    """Conditions down, speeds across: the event's place in ns, `waits`, or FAIL."""
    speeds = sorted({r["speed"] for r in results})
    names = list(dict.fromkeys(r["name"] for r in results))
    cell = {(r["name"], r["speed"]): "FAIL" if not r["ok"] else "waits" if r["place_ns"] is None else f"{r['place_ns']:+.0f}" for r in results}
    wide = max(map(len, names), default=0)
    head = "Event's place, ns".ljust(wide) + "".join(f"{v / 1000:>9g}k" for v in speeds)
    return "\n".join([head, *(n.ljust(wide) + "".join(f"{cell.get((n, v), ''):>10}" for v in speeds) for n in names)])


def at_rest(s, src: Source, say=print, certain: bool = False) -> bool:
    """Both lines rest high while the source drives nothing. Only asks. CERTAIN: a channel that shows nothing isn't."""
    st = src.status()
    say(f"source  {src.id}; GP12 reads {st['scl']}, GP13 reads {st['sda']} (1: at rest)")
    ok = st["state"] == "idle" and st["scl"] == st["sda"] == "1"
    for ch, lead in ((1, "SDA, GP13"), (2, "SCL, GP12")):
        low, high = (s.measure(ch, k) for k in ("MIN", "MAX"))
        if np.isnan(low) or np.isnan(high):
            ok &= not certain
            say(f"CH{ch}     off, or nothing measured: can't tell")
            continue
        rests = low > REST_V[0] and high < REST_V[1]
        ok &= rests
        say(f"CH{ch}     {low:.2f} to {high:.2f} V: " + (f"{lead} at rest" if rests else
            f"not {lead} at rest, about 3.3 V (a tenth or ten times that: the channel's probe setting)"))  # fmt: skip
    return ok


def check(s, src: Source, say=print) -> int:
    """--check: nothing is set, but for the scope's error queue and the source's stop."""
    a = able(s)
    say(f"scope   {a['model']}, FreeHDS {a['firmware']}, FPGA image {a['image']}: has the I2C trigger ({a['trigger']})")
    ok = at_rest(s, src, say)
    say(f"ready: {WIRING}" if ok else f"not ready. Wiring: {WIRING}")
    return 0 if ok else 1


def measure(s, src: Source, names: list[str], out: dict, limit: float = LIMIT_S, sleep=time.sleep, clock=time.monotonic, say=print) -> int:
    """The whole run; OUT is filled for the file. The exit code."""
    out |= {"tool": "i2cbench", "scope": able(s), "source": src.id, "time": time.strftime("%Y-%m-%d %H:%M:%S"), "ended": "whole"}
    say(f"Connected as: {WIRING}.")
    b, t0 = Bench(s, src, sleep, clock, limit, say), clock()
    out["results"] = b.results
    try:
        with ends(), borrowed(b):
            b.run(names)
    except KeyboardInterrupt:
        out["ended"] = "stopped by hand"
    except (ERR, OSError) as e:
        out["ended"] = str(e)
        if isinstance(e, hds25s.usb.core.USBError) and b.was:
            say("The scope's USB went away. These settings may be left changed; they were:\n    "
                + "\n    ".join(f"{k} {v}" for k, v in b.was.items()))
    if b.left:
        out["ended"] = f"{'' if out['ended'] == 'whole' else out['ended'] + '; '}not given back: {'; '.join(b.left)}"
    out["took_s"] = round(clock() - t0)
    bad = [r for r in b.results if not r["ok"]]
    out["failed"] = len(bad)
    if b.results:
        say("\n" + table(b.results) + "\n")
    for r in bad:
        say(f"FAIL {r['name']} at {r['speed'] / 1000:g} kHz: {r['got']}")
    if out["ended"] != "whole":
        say(f"Ended early: {out['ended']}")
    good = not bad and out["ended"] == "whole"
    say(f"{'all ' if good else ''}{len(b.results) - len(bad)} of {len(b.results)} passed in {out['took_s']} s")
    return 0 if good else 1


def main(argv=None) -> int:
    names = [*CASES, *GROUPS]
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--list", action="store_true", help="the checks' names")
    p.add_argument("--only", nargs="+", choices=names, metavar="NAME", help="these checks alone, at every speed they have")
    p.add_argument("--check", action="store_true", help="only read: identities, the trigger, both lines' levels")
    p.add_argument("--target-off", action="store_true", help="the debug target is off the probe's leads: they may be driven")
    p.add_argument("--out", type=Path, default=HERE.parents[1] / "out/i2cbench" / time.strftime("%Y%m%d-%H%M%S.json"))
    a = p.parse_args(argv)
    if a.list:
        for n in names:
            print(f"{n:<17} {GROUPS[n] if n in GROUPS else CASES[n][3] + ('' if CASES[n][2] else ': must wait')}")
        return 0
    if not a.check and not a.target_off:
        print("refused, nothing was driven: a run drives the probe's SWCLK and SWDIO leads push-pull at 3.3 V, against whatever is on "
              f"them; a debug target there could be damaged. So {WIRING}. Then run it with --target-off.", file=sys.stderr)  # fmt: skip
        return 1
    out: dict = {}
    try:
        with hds25s.HDS25S(clock=False) as s:
            able(s)  # before the source, so that a scope that can't is told first
            src = open_source()
            try:
                if a.check:
                    return check(s, src)
                code = measure(s, src, a.only or names, out)
            finally:
                src.port.close()
    except (ERR, OSError) as e:
        print(e, file=sys.stderr)
        return 1
    a.out.parent.mkdir(parents=True, exist_ok=True)
    a.out.write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8")
    print(f"written: {a.out}")
    return code


if __name__ == "__main__":
    sys.exit(main())
