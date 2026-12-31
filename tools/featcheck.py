#!/usr/bin/env python3
"""What our gateware adds to stock's, checked on the scope with its own generator: record lengths and rates, the
trigger kinds, holdoff, high resolution, peak detect, roll, the reference traces, the captures a second with what the
screen and its extremes show of them, a picture after Stop, persistence, zooming a stopped record, Amplitude, the edge
trigger's either slope, noise reject and coupling, WAV:VIEW? as a panel asks for it, a rare pulse dim beside the last
capture, averaging, segments, the generator's cycle as the trigger's source, the UART trigger and the I2C trigger.

    featcheck.py [--only NAME ...] [--hold SECONDS] [--probe 1|10]

    NAME: record pulse runt window slope timeout nth holdoff hires peak roll ref
          live extremes keep persist zoom amplitude trigger view dim average segments wgen serial i2c

--hold leaves each group's last signal and settings on the screen that long, for a look: live ends on a running square
with rare pulses.

One connection for all: a 1X probe from Gen Out to CH1 (at 10X with --probe 10, which
serial's 10 Mbaud needs; wgen's delay is judged at 1X only). Hands-off, about seven minutes, over USB (the generator's tables
can't be loaded over BLE). i2c's events need Gen Out on CH2 too (a T piece, a second probe like the first; with
--only i2c, as record wants CH2 open), else only a START and what must not trigger. Every trigger is on CH1 at mid-signal, with the whole signal on the screen. Each trigger kind
has cases it must trigger on, where several records must show what the kind promises at t = 0, and cases it must not.
The settings, the host's generator table and the references shown are put back, the output is off at the end.

The last line and the exit status: SAME (0) all as it should be, STOP (1) something is wrong, ASK (2) a check couldn't
judge.
Run in this repo's .venv with the scope on FreeHDS's own gateware; under stock's it refuses.
"""

import argparse
import math
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE / "host")]
from gw_bench import ASK, SAME, STOP, say, worst  # noqa: E402
from viewcheck import parse_frame  # noqa: E402

# kept()'s order within a rank is this one: what limits a setting comes before it
KEYS = (
    "CHAN1:PROB",
    "CHAN1:SCAL",
    "CHAN1:OFFS",
    "CHAN1:COUP",
    "CHAN1:BWL",
    "CHAN2:DISP",
    "TIM:SCAL",
    "TIM:OFFS",
    "ACQ:TYPE",
    "ACQ:MDEP",
    "ACQ:ROLL",
    "TRIG:COUP",
    "TRIG:EDGE:SOUR",
    "TRIG:EDGE:SLOP",
    "TRIG:EDGE:NREJ",
    "TRIG:WHEN",
    "TRIG:MODE",
    "TRIG:TIME:LOW",
    "TRIG:TIME:UPP",
    "TRIG:NEDG:EDGE",
    "TRIG:HOLD",
    "TRIG:EDGE:LEV",
    "TRIG:SWE",
    "WAV:SOUR",
    "WAV:POIN",
    "WAV:STAR",
    "WAV:STOP",
    "SOUR:FUNC",
    "SOUR:ARB:SRAT",
    "SOUR:ARB:WAVE",
    "SOUR:FREQ",
    "SOUR:VOLT",
    "SOUR:VOLT:OFFS",
    "SOUR:PULS:DCYC",
    "SOUR:RAMP:SYMM",
    "OUTP:LOAD",
)  # not OUTP: it ends off
VDIV, AMP = 0.5, 2.0  # +-1 V, two divisions either side of the centre; the hysteresis is 12 counts, 0.24 V here
LO, HI = -0.5, 0.5  # the band of runt, window and slope
PERIOD, POINTS = 100e-6, 1000  # of the tables below: 0.1 us a point
US = 1e-6


class Bad(Exception):
    """A check that can't go on."""


# --- the generator's tables, codes 0-4095 (-1 to +1 V) ---


def table(*spans, rest=0):
    """PERIOD of code REST with (from us, to us, code) spans."""
    c = np.full(POINTS, rest)
    for a, b, code in spans:
        c[round(a * 10) : round(b * 10)] = code
    return c


PULSES, GAP_US, WIDE_US = 8, 6, 3  # a burst of 8 pulses, 3 us wide, 6 us apart, then low for 55 us
BURST = table(*((k * GAP_US, k * GAP_US + WIDE_US, 4095) for k in range(PULSES)))
RUNT = table((20, 30, 4095), (60, 70, 2048))  # a whole pulse and one to half the height
FULL = table((20, 30, 4095), (60, 70, 4095))
NEEDLE = np.where(np.arange(POINTS) == 0, 4095, 0)  # one point high in each period
SPIKY = table((0, 50, 3071), (10, 10.3, 4095), (60, 60.3, 0), rest=1024)  # +-0.5 V, a spike to +-1 V in each half

# +-0.5 V, 40 us a cycle at 10 us a point, and twice in the 10 ms a pulse up to +1 V and one down to -1 V. At 5 us/div
# a capture starts every fourth cycle; with 254 cycles those 126 apart fall to different captures, so a frame of 15 ms
# holds a pulse nearly always, a single capture one time in 60 (both reckoned)
PLAIN = np.tile([3071, 3071, 1024, 1024], 254)
RARE, RARE_S = PLAIN.copy(), len(PLAIN) * 10e-6
for _k in (50, 176):
    RARE[4 * _k : 4 * _k + 2] = 4095
    RARE[4 * _k + 42 : 4 * _k + 44] = 0
# Down slowly from +1 to -1 V and back fast; on the way, at -0.36 V, 5 us at +0.16 V. That is between the 12 counts
# (0.24 V) under the level an edge needs and the 24 with noise reject
BUMP = np.round(np.interp(np.arange(POINTS), [0, 50, 950, POINTS], [0, 4095, 0, 0])).astype(int)
BUMP[662:712] = 2375
# 50 kHz of +-0.35 V on a 100 Hz sine of +-0.6 V, 10 us a point
SWING = 0.6 * np.sin(2 * np.pi * np.arange(POINTS) / POINTS) + np.tile([0.35, -0.35], POINTS // 2)
SWING = np.round(2047.5 * (1 + SWING))
SWING_S = POINTS * 10e-6
# Seven pulses, each of another width, at seven uneven distances. A point of 512 ns holds eight of the generator's 8192
# entries of 8 clocks each, so every edge falls on a clock of the gateware's: any error in a time is the stamp's. The
# shortest distance, 23 us, leaves room for a segment's 16.4 us and the half before the next trigger
SEG_POINT, SEG_POINTS = 512e-9, 1024
SEG_GAPS = (45, 70, 101, 138, 171, 224, 275)
SEG_AT = 10 + np.cumsum((0, *SEG_GAPS[:-1]))
SEG_FIRST, SEG_OTHER = 2, 9  # the shortest pulse's points in the first table, and in the one a ring must end with


def pulses(shortest):
    c = np.zeros(SEG_POINTS, int)
    for k, at in enumerate(SEG_AT):
        c[at : at + shortest + k] = 4095
    return c


UART_TEXT = b"UART-ok!"  # eight different bytes, o the highest and ! the lowest


def uart(gap=200, parity=False, bad=None, low=False):
    """UART_TEXT as 8N1 (PARITY: 8E1) and GAP bits of silence, two points a bit. BAD: {byte's place: "parity" or "stop"}."""
    out, bad = [], bad or {}
    for i, c in enumerate(UART_TEXT):
        d = [c >> k & 1 for k in range(8)]
        out += [0, *d, *([sum(d) % 2 ^ (bad.get(i) == "parity")] if parity else []), bad.get(i) != "stop"]
        out += [1, 1] if bad.get(i) == "stop" else []  # the next start bit needs an edge
    c = np.repeat(np.array(out + [1] * gap, int), 2) * 4095
    return 4095 - c if low else c


I2C_Q, I2C_BYTES = 0.625e-6, 4  # a quarter of a bit (400 kHz); the address byte 00 and three data bytes, all zeros


def i2c():
    """A bus from one output: SDA's level is above SCL's, so of the lines' states low, middle and high are both low, SCL alone
    high, both high. That does STARTs, STOPs and zeros, which nobody has to acknowledge: it is one. 2 points a quarter."""
    q = [2] * 16 + [1, 0] + [0, 1, 1, 0] * 9 * I2C_BYTES + [0, 1] + [2] * 30
    return np.repeat(np.array(q), 2) * 4095 // 2


# FEATURES (0F) bits, and registers no command reads (docs/gateware-registers.md)
F_SEGMENTS, F_BRIGHT, F_AVERAGE, F_TRGOUT, F_SERIAL, F_I2C, F_CIC2 = 32, 64, 128, 256, 1024, 8192, 16384
SCRATCH, ACQ_SHIFT, AVG_COUNT, TRG_GEN_DELAY = 9, 24, 41, 62
HRES_MEAN = 0x4D4E  # in SCRATCH: high resolution stays the mean (scope_hw_fh.c)


# --- reading records ---


def level_edges(t, v, level, hyst=0.1):
    """The crossings of LEVEL that go HYST past it either side: (rising times, falling times), interpolated."""
    state = np.where(v > level + hyst, 1, np.where(v < level - hyst, -1, 0))
    at = np.flatnonzero(state)
    if not len(at):
        return np.array([]), np.array([])
    turn = np.flatnonzero(np.diff(state[at]))
    out = {1: [], -1: []}
    for a, b in zip(at[turn], at[turn + 1]):
        seg = v[a : b + 1] - level  # noise on a slow edge crosses more than once: their middle
        k = a + np.flatnonzero((seg[:-1] < 0) != (seg[1:] < 0))
        out[state[b]].append(np.mean(t[k] + (level - v[k]) / (v[k + 1] - v[k]) * (t[k + 1] - t[k])))
    return np.array(out[1]), np.array(out[-1])


def sine(t, v, freq, block=500):
    """A sine of FREQ fitted to each BLOCK of samples: amplitude, offset, the worst step of its phase off a line
    in samples, the relative error of the frequency, and the residual's RMS over the amplitude. A sample lost,
    doubled or out of place shows as a phase step or as residual."""
    n = len(v) // block
    w = 2 * np.pi * freq * t[: n * block].reshape(n, block)
    v = v[: n * block].reshape(n, block)
    phase, amp, off, res = [], [], [], []
    for a, b in zip(w, v):
        m = np.column_stack([np.sin(a), np.cos(a), np.ones(block)])
        (p, q, c), *_ = np.linalg.lstsq(m, b, rcond=None)
        phase.append(np.arctan2(q, p))
        amp.append(np.hypot(p, q))
        off.append(c)
        res.append(np.sqrt(np.mean((b - m @ (p, q, c)) ** 2)))
    phase, mid = np.unwrap(phase) / (2 * np.pi), np.median(t[: n * block].reshape(n, block), axis=1)
    slope, at = np.polyfit(mid, phase, 1) if n > 1 else (0.0, phase[0])
    step = np.max(np.abs(phase - (slope * mid + at))) / freq / (t[1] - t[0])
    return float(np.median(amp)), float(np.median(off)), float(step), 1 + slope / freq, float(max(res) / np.median(amp))


class Run:
    def __init__(self, s, sleep=time.sleep, clock=time.monotonic, probe=1):
        self.s, self.sleep, self.clock, self.verdicts, self.probe = s, sleep, clock, [], probe

    def check(self, name, ok, got, bad=STOP):
        self.verdicts.append(SAME if ok else bad)
        print(f"{'ok  ' if ok else 'FAIL' if bad == STOP else '?   '} {name}: {got}")
        return ok

    def set(self, *cmds):
        for c in cmds:
            self.s.write(c)

    def error(self):
        """The first error queued since the last call, "" for none."""
        first = ""
        for _ in range(20):
            e = self.s.query("SYST:ERR?")
            if e.startswith("0"):
                break
            first = first or e
        return first

    def upload(self, codes, period=PERIOD):
        data = np.asarray(codes).astype("<u2").tobytes()
        n = str(len(data))
        self.set(f"SOUR:ARB:SRAT {len(codes) / period:.0f}")
        self.s.link.write(f"SOUR:ARB:DATA #{len(n)}{n}".encode() + data + b"\n", 2000)
        self.set("SOUR:FUNC ARB", "SOUR:ARB:WAVE USER")

    def band(self, first, second):
        """The two levels. With the first at the screen's top TRIG:LEV:LOW is always the second (s_tband)."""
        self.set("TRIG:EDGE:LEV 40000", f"TRIG:LEV:LOW {second:g}", f"TRIG:EDGE:LEV {first:g}")

    def base(self):
        """The state every check starts from: CH1 alone, +-1 V, an edge trigger at 0 V, 8000 samples, 20 us/div."""
        self.set(
            "RUN",
            "ACQ:MODE RTIM",
            "ACQ:TYPE NORM",
            "ACQ:ROLL OFF",
            "CHAN2:DISP OFF",
            "ACQ:MDEP 8000",
            f"CHAN1:PROB {self.probe}",
            "CHAN1:COUP DC",
            "CHAN1:BWL OFF",
            f"CHAN1:SCAL {VDIV:g}",
            "CHAN1:OFFS 0",
            "TIM:SCAL 2e-5",
            "TIM:OFFS 0",
            "TRIG:MODE EDGE",
            "TRIG:COUP DC",
            "TRIG:EDGE:SOUR CHAN1",
            "TRIG:EDGE:SLOP POS",
            "TRIG:EDGE:NREJ OFF",
            "TRIG:EDGE:LEV 0",
            "TRIG:WHEN GRE",
            "TRIG:HOLD 0",
            "TRIG:SWE NORM",
            "WAV:SOUR CHAN1",
            "WAV:POIN 0",
            "WAV:STAR 1",
            "WAV:STOP 8000",
            "OUTP:LOAD INF",
            f"SOUR:VOLT {AMP:g}",
            "SOUR:VOLT:OFFS 0",
            "OUTP ON",
        )

    def record(self, ch=1):
        """A new record as (preamble, seconds from the trigger, volts)."""
        for _ in range(5):
            try:
                pre, raw = self.s.record(ch)
                break
            except (IndexError, ValueError):  # NAN: none yet
                self.error()
                self.sleep(0.2)
        else:
            raise Bad("no record to read")
        return (
            pre,
            pre["xorig"] + np.arange(len(raw)) * pre["xinc"],
            (raw.astype(float) - pre["yorg"] - pre["yref"]) * pre["yinc"],
        )

    def view(self):
        """WAV:VIEW? of CH1 alone: the 300 columns' (low, high) in counts from the screen's centre."""
        b = self.s.query_ieee("WAV:VIEW? 300", 3000)
        at = b.index(b"\n", b.index(b"\n") + 1) + 1
        return (np.frombuffer(b[at : at + 600], np.uint8).astype(float).reshape(300, 2) - 128) * 15 / 16

    def window(self, n=300):
        """WAV:VIEW? of CH1 alone: (its values' seconds, the time of one, (low, high) in volts)."""
        ((_, _, xinc, xorig, v),) = parse_frame(self.s.query_ieee(f"WAV:VIEW? {n}", 3000))
        return xorig + np.arange(len(v)) * xinc, xinc, v

    def picture(self):
        """The trace area of the screen as shown: 240 rows of 300 palette indexes."""
        return bmp(self.s.query_ieee("DISP:DATA?", 5000))[:, 12:312]

    def captures(self):
        """ACQ_RECORDS (19): every record completed, 16 bits that wrap."""
        return int(self.s.query(":DEBug:FPGA? 25"))

    def rate(self, seconds=1.0):
        """Captures a second over SECONDS of the host's clock."""
        n, t = self.captures(), self.clock()
        self.sleep(seconds)
        n = self.captures() - n & 0xFFFF
        return n / (self.clock() - t)

    def states(self, n=10):
        """TRIG:STAT? N times, once the last capture that began before the settings is long over."""
        self.sleep(0.6)
        out = []
        for _ in range(n):
            out.append(self.s.query("TRIG:STAT?"))
            self.sleep(0.03)
        return out

    def has(self, bit, what):
        """Whether the image has a FEATURE; one without can't be judged."""
        have = int(self.s.query(":DEBug:FPGA? 15")) & bit
        return bool(have) or self.check(what, False, "this gateware image has none", bad=ASK)

    def single(self, limit=3.0):
        """SING, until it has stopped by itself."""
        self.set("SING")
        end = self.clock() + limit
        while self.clock() < end:
            self.sleep(0.05)
            if self.s.query("TRIG:STAT?") == "STOP":
                return True
        return False

    def must(self, name, judge, reads=3):
        """It triggers, and READS new records show at t = 0 what JUDGE wants ("" for right)."""
        st = self.states()
        if st.count("TD") < 8:
            return self.check(name, False, f"doesn't trigger ({', '.join(sorted(set(st)))})")
        for _ in range(reads):
            _, t, v = self.record()
            why = judge(t, v)
            if why:
                return self.check(name, False, f"triggers, but {why}")
        return self.check(name, True, "triggers, the record as it should be")

    def must_not(self, name):
        st = self.states()
        return self.check(
            name, set(st) == {"WAIT"}, "waits" if set(st) == {"WAIT"} else f"read {', '.join(sorted(set(st)))}"
        )


# --- what a record must show at t = 0 ---


def pulse_at_0(high, width):
    def judge(t, v):
        up, down = level_edges(t, v, 0)
        begin, end = (up, down) if high else (down, up)
        if not len(end) or np.min(np.abs(end)) > 0.2 * US:
            return f"no {'falling' if high else 'rising'} edge at the trigger"
        e = end[np.argmin(np.abs(end))]
        w = e - begin[begin < e][-1] if np.any(begin < e) else np.nan
        return (
            "" if abs(w - width) < 0.03 * width else f"the pulse before it is {w / US:.2f} us wide, not {width / US:g}"
        )

    return judge


def runt_at_0(up):
    def judge(t, v):
        x = v if up else -v  # downwards: the same, mirrored
        rise, fall = level_edges(t, x, LO)
        if not len(fall) or np.min(np.abs(fall)) > 0.2 * US:
            return "the signal doesn't come back through the first level at the trigger"
        e = fall[np.argmin(np.abs(fall))]
        if not np.any(rise < e):
            return "no pulse before the trigger"
        top = x[(t > rise[rise < e][-1]) & (t < e)].max()
        return "" if -0.2 < top < HI - 0.1 else f"the pulse before it reaches {top if up else -top:+.2f} V: no runt"

    return judge


def band_at_0(enters, sides):
    """SIDES collects the way the signal went (+1 up, -1 down): a window triggers on both, an edge on one."""

    def judge(t, v):
        before, after = (np.mean(v[(t > a * US) & (t < b * US)]) for a, b in ((-4, -1), (1, 4)))
        at = np.interp(0, t, v)
        if abs(abs(at) - HI) > 0.08:
            return f"the signal is at {at:+.2f} V at the trigger, not at a level"
        inside = abs(before) < HI, abs(after) < HI
        sides.add(int(np.sign(after - before)))
        return "" if inside == (not enters, enters) else f"it goes from {before:+.2f} V to {after:+.2f} V"

    return judge


def slope_at_0(up, took):
    def judge(t, v):
        x = v if up else -v
        first, last = level_edges(t, x, LO)[0], level_edges(t, x, HI)[0]
        if not len(last) or np.min(np.abs(last)) > 0.06 * took + 0.3 * US:
            return "the second level isn't crossed at the trigger"
        e = last[np.argmin(np.abs(last))]
        w = e - first[first < e][-1] if np.any(first < e) else np.nan
        return "" if abs(w - took) < 0.1 * took else f"the slope before it took {w / US:.1f} us, not {took / US:g}"

    return judge


def quiet_at_0(after):
    def judge(t, v):
        up, down = level_edges(t, v, 0)
        if not np.any(down < 0):
            return "no falling edge before the trigger"
        last = down[down < 0][-1]
        if np.any((up > last) & (up < 0.1 * US)):
            return "the signal rises between its last falling edge and the trigger"
        return "" if abs(-last - after) < 0.5 * US else f"the level was low for {-last / US:.2f} us, not {after / US:g}"

    return judge


def nth_at_0(n, idle):
    def judge(t, v):
        up, _ = level_edges(t, v, 0)
        up = up[up < 0.2 * US][::-1]  # the trigger's edge first
        if len(up) < n or abs(up[0]) > 0.2 * US:
            return "no rising edge at the trigger"
        run = 1 + int(np.argmax(np.append(-np.diff(up) > idle, True)))
        return "" if run == n else f"it is edge {run} after the gap, not {n}"

    return judge


# --- the checks ---


def frame_at_0(bit, want, bad="", parity=False, start=False, low=False, off=None):
    """The frame whose stop bit (START: start bit) has its middle at t = 0, read from the record: its byte is in
    WANT, and BAD ("parity", "stop") is what is wrong with it. OFF collects how far from there the middle is."""
    n = 9 + parity  # the stop bit's place after the start bit's

    def judge(t, v):
        mid = 0.0
        first = mid if start else mid - n * bit
        level = np.interp(first + np.arange(n + 1) * bit, t, -v if low else v) > 0
        near = np.concatenate(level_edges(t, v, 0))
        near = near[np.abs(near - first - n * bit / 2) < (n / 2 + 1) * bit]
        if not len(near):
            return "no frame at the trigger"
        e = float(np.mean(((near - mid) / bit) % 1 - 0.5)) * bit
        if off is not None:
            off.append(e)
        if abs(e) > 0.1 * bit + 2 * (t[1] - t[0]) + 16e-9:
            return f"{1e9 * e:+.0f} ns off the middle of a bit of {1e9 * bit:.0f} ns"
        value = int(np.sum(level[1:9] << np.arange(8)))
        wrong = "stop" if not level[n] else "parity" if parity and np.sum(level[1:10]) % 2 else ""
        if level[0] or value not in want or wrong != bad:
            return f"on {value:02X}{f' with a wrong {wrong} bit' if wrong else ''}{', no start bit' if level[0] else ''}"
        return ""

    return judge


def bus_at_0(what, byte=0):
    """i2c()'s START, STOP, or ACK: SCL's rise at byte BYTE's ninth clock (1: the address), at t = 0, by CH1's record."""

    def judge(t, v):
        (up, down), (clocks, _) = level_edges(t, v, HI), level_edges(t, v, LO)
        near = {"START": down, "STOP": up, "ACK": clocks}[what]
        if not len(near):
            return "no such edge in the record"
        off = near[np.argmin(np.abs(near))]
        if abs(off) > 0.1 * I2C_Q + 2 * (t[1] - t[0]):
            return f"{1e9 * off:+.0f} ns off the edge"
        if what != "ACK":
            return ""
        starts = down[down < 0]
        n = int(np.sum((clocks > starts[-1]) & (clocks < off + I2C_Q / 2))) if len(starts) else 0
        return "" if n == 9 * byte else f"at clock {n} after the START, not {9 * byte}"

    return judge


def whole(tb, chans, single):
    """The whole record memory's (values a channel, rate): half of it while running, 16 divisions at least
    (docs/gateware-firmware.md "Record length")."""
    n = 65536 // chans // (1 if single else 2)
    if chans == 1 and 16 * tb * 250e6 <= n * 1.000001:
        return n, 250e6
    return n, 125e6 / max(1, math.ceil(16 * tb * 125e6 / n - 1e-6))


def record(r):
    r.set("SOUR:FUNC SIN")

    def one(tb, freq, chans, depth=0, rate=0.0, single=False):
        """A set length at the timebase's own rate, or (no DEPTH) the whole memory, running or a Single's."""
        told = depth or 65536 // chans
        how = f"{depth}" if depth else "a Single's whole memory" if single else "the whole memory, running"
        if not depth:
            depth, rate = whole(tb, chans, single)
        r.set(
            f"TIM:SCAL {tb:g}",
            f"SOUR:FREQ {freq:g}",
            f"CHAN2:DISP {chans - 1}",
            f"ACQ:MDEP {told}",
            f"WAV:STOP {depth}",
            *(["SING"] if single else []),
        )
        r.sleep(0.5)
        err, asked, name = (
            r.error(),
            int(r.s.query("ACQ:MDEP?")),
            f"record, {chans} channel{'s'[: chans - 1]}, {how} at {tb / US:g} us/div",
        )
        if err or asked != depth:  # ? gives the record's own length
            return r.check(name, False, f"length not taken: {err or asked}")
        if single and r.s.query("TRIG:STAT?") != "STOP":
            return r.check(name, False, "the Single didn't end")
        pre, t, v = r.record()
        amp, off, step, df, res = sine(t, v, freq)
        srate, cycles = 1 / pre["xinc"], len(level_edges(t, v, off)[0])
        want = len(v) / rate * freq
        early = pre["xorig"] / pre["xinc"] + depth / 2  # the trigger's place off the middle, in samples
        wrong = [
            w
            for w, bad in (
                (f"{len(v)} samples, {pre['points']} told", len(v) != depth or pre["points"] != depth),
                (f"{srate / 1e6:g} MS/s, not {rate / 1e6:g}", abs(srate / rate - 1) > 1e-4),
                (f"{cycles} periods, not {want:.1f}", abs(cycles - want) > 1.01),
                (f"a step of {step:.2f} samples in the phase", step > 0.3),
                (f"the frequency {100 * df - 100:+.3f} % off", abs(df - 1) > 2e-4),
                (f"{100 * res:.0f} % is not the sine", res > 0.1),
                (f"{2 * amp:.2f} Vpp", abs(2 * amp / AMP - 1) > 0.3),  # a 1X probe at 5 MHz
                (f"the trigger {early:+.0f} samples off the middle", abs(early) > 4),
            )
            if bad
        ]
        r.check(
            name,
            not wrong,
            "; ".join(wrong) or f"{cycles} periods, phase steady to {step:.2f} samples, {srate / 1e6:g} MS/s",
        )
        if chans == 2:
            pre2, _, v2 = r.record(2)
            div = np.ptp(v2) / float(r.s.query("CHAN2:SCAL?"))  # at the V/div and probe it stands at
            # CH2 open, or on the terminal's 1 kHz (session 3): either way not CH1's sine
            c2 = int(np.count_nonzero(np.diff(np.signbit(np.asarray(v2) - np.mean(v2))))) / 2
            r.check(
                "  CH2's, not CH1's",
                len(v2) == depth == pre2["points"] and (div < 2 or abs(c2 - cycles) > 0.2 * cycles),
                f"{len(v2)} samples, {div:.2f} divisions pk-pk, {c2:g} periods",
            )

    # 5.3 MHz: a sample is 0.02 of a period, so one lost shows
    for depth in (4000, 8000, 16384):
        one(1e-6, 5.3e6, 1, depth, 250e6)
    one(5e-5, 212e3, 1, 16384, 12.5e6)
    one(1e-6, 2.65e6, 2, 8000, 125e6)
    for tb, freq in ((1e-6, 5.3e6), (1e-5, 2.65e6), (5e-5, 530e3), (1e-3, 42.3e3)):
        for single in (False, True):
            one(tb, freq, 1, single=single)
            r.set("TRIG:SWE NORM", "RUN")
    for single in (False, True):
        one(1e-3, 21.1e3, 2, single=single)
        r.set("TRIG:SWE NORM", "RUN")
    r.set("ACQ:MDEP 65536")
    err = r.error()
    r.check("record, 2 channels, 65536 refused", err.startswith("-222"), err or "taken")


def timed(r, name, when, low=None, high=None):
    r.set(
        f"TRIG:WHEN {when}",
        *([f"TRIG:TIME:LOW {low * US:g}"] if low else []),
        *([f"TRIG:TIME:UPP {high * US:g}"] if high else []),
    )
    return f"{name}, " + " to ".join(f"{x:g}" for x in (low, high) if x) + f" us {when}"


def pulse(r):
    r.set("SOUR:FUNC PULS", "SOUR:FREQ 10000", "SOUR:PULS:DCYC 20", "TRIG:MODE PULS")
    high, low = pulse_at_0(True, 20 * US), pulse_at_0(False, 80 * US)
    r.must(timed(r, "pulse, 20 us high", "GRE", 10), high)
    r.must_not(timed(r, "pulse, 20 us high", "GRE", 40))
    r.must(timed(r, "pulse, 20 us high", "LESS", None, 40), high)
    r.must_not(timed(r, "pulse, 20 us high", "LESS", None, 10))
    r.must(timed(r, "pulse, 20 us high", "INS", 10, 40), high)
    r.must_not(timed(r, "pulse, 20 us high", "OUTS", 10, 40))
    r.set("TRIG:POL NEG")
    r.must(timed(r, "pulse, 80 us low", "GRE", 40), low)
    r.must_not(timed(r, "pulse, 80 us low", "LESS", None, 40))


def runt(r):
    r.set("TRIG:WHEN ANY", "TRIG:MODE RUNT")
    r.band(LO, HI)
    for up in (True, False):
        way = "upwards" if up else "downwards"
        r.set(f"TRIG:POL {'POS' if up else 'NEG'}")
        r.upload(RUNT if up else 4095 - RUNT)
        r.must(f"runt {way}, among whole pulses", runt_at_0(up))
        r.upload(FULL if up else 4095 - FULL)
        r.must_not(f"runt {way}, whole pulses only")


def window(r):
    r.set("SOUR:FUNC SIN", "SOUR:FREQ 10000", "TRIG:MODE WIND")
    for enters in (True, False):
        way = "entering" if enters else "leaving"
        r.set(f"TRIG:POL {'POS' if enters else 'NEG'}")
        r.band(LO, HI)
        sides = set()
        if r.must(f"window, {way} -0.5 to 0.5 V", band_at_0(enters, sides), reads=12):
            r.check("  from below and from above", sides == {-1, 1}, f"{len(sides)} of 2 in 12 records")
        r.band(1.4, 1.8)
        r.must_not(f"window, {way} 1.4 to 1.8 V, above the signal")


def slope(r):
    # a ramp that rises for 400 us and falls for 100: 200 and 50 us between the levels
    r.set("SOUR:FUNC RAMP", "SOUR:FREQ 2000", "SOUR:RAMP:SYMM 80", "TIM:SCAL 5e-5", "TRIG:MODE SLOP")
    r.band(LO, HI)
    r.must(timed(r, "slope, rising in 200 us", "GRE", 100), slope_at_0(True, 200 * US))
    r.must_not(timed(r, "slope, rising in 200 us", "LESS", None, 100))
    r.set("TRIG:POL NEG")
    r.must(timed(r, "slope, falling in 50 us", "LESS", None, 100), slope_at_0(False, 50 * US))
    r.must_not(timed(r, "slope, falling in 50 us", "GRE", 100))


def timeout(r):
    r.upload(BURST)
    r.set("TRIG:MODE TIM", "TRIG:POL NEG", "TRIG:TIME:LOW 3e-5")
    r.must("timeout, 30 us low in a gap of 55", quiet_at_0(30 * US))
    r.set("TRIG:TIME:LOW 7e-5")
    r.must_not("timeout, 70 us low in a gap of 55")
    r.set("TRIG:TIME:LOW 3e-5", "TRIG:POL POS")
    r.must_not("timeout, 30 us high with pulses of 3")


def nth(r):
    r.upload(BURST)
    r.set("TRIG:MODE NEDG", "TRIG:TIME:LOW 3e-5")
    for n in (1, 3, PULSES):
        r.set(f"TRIG:NEDG:EDGE {n}")
        r.must(f"Nth edge, number {n} of {PULSES} after 30 us without", nth_at_0(n, 30 * US))
    r.set(f"TRIG:NEDG:EDGE {PULSES + 1}")
    r.must_not(f"Nth edge, number {PULSES + 1} of {PULSES}")


def holdoff(r):
    r.upload(BURST)
    first = nth_at_0(1, 30 * US)
    r.set("TRIG:HOLD 5e-5")
    r.must("holdoff, 50 us: always a burst's first edge", first, reads=12)
    r.set("TRIG:HOLD 0")
    r.sleep(0.6)
    other = sum(bool(first(*r.record()[1:])) for _ in range(12))
    # with none, 58 % of the captures arm in the gap: all twelve would be one run in 700
    r.check("holdoff off: other edges trigger too", other > 0, f"{other} of 12 records", bad=ASK)


def noise(v, n=25):
    """The RMS of a slow signal's samples about their moving mean over N."""
    return float(np.std(v[n // 2 : -(n // 2)] - np.convolve(v, np.ones(n) / n, "valid")))


def hires(r):
    vdiv, vpp = 0.01, 0.05
    r.set(
        f"SOUR:VOLT {vpp:g}",
        f"CHAN1:SCAL {vdiv:g}",
        "TRIG:EDGE:LEV 0",
        "SOUR:FUNC SIN",
        "SOUR:FREQ 500",
        "TIM:SCAL 1e-3",
    )
    got = {}
    for kind in ("NORM", "HRES"):
        r.set(f"ACQ:TYPE {kind}")
        r.sleep(0.6)
        if r.s.query("ACQ:TYPE?") != kind:
            return r.check("high resolution", False, f"{kind} not taken: {r.error()}")
        _, t, v = r.record()
        got[kind] = (noise(v) / vdiv * 25, *sine(t, v, 500, block=len(v))[:2])
    (n0, a0, m0), (n1, a1, m1) = got["NORM"], got["HRES"]
    same = abs(a1 / a0 - 1) < 0.03 and abs(m1 - m0) < vdiv / 25
    r.check(
        "high resolution, amplitude and mean as in sample mode",
        same,
        f"{2e3 * a1:.1f} against {2e3 * a0:.1f} mVpp, mean {1e3 * m1:+.2f} against {1e3 * m0:+.2f} mV",
    )
    # a record's samples are whole counts: their rounding alone is 0.29, which no mode gets below
    quiet = n0 < 0.45
    r.check(
        "high resolution, less noise",
        not quiet and n1 < 0.8 * n0,
        f"{n1:.2f} against {n0:.2f} counts RMS" + (": too little noise to tell" if quiet else ""),
        bad=ASK if quiet else STOP,
    )
    # its record is 8000 values whatever the memory holds, each the mean of as many samples as 16 divisions leave
    r.set("TIM:SCAL 1e-5", "SOUR:FREQ 50000")
    r.sleep(0.3)
    pre, _, v = r.record()
    srate = 1 / pre["xinc"]
    r.check(
        "high resolution, 8000 values of 3 samples at 10 us/div",
        len(v) == pre["points"] == 8000 and abs(srate / (125e6 / 3) - 1) < 1e-4,
        f"{len(v)} values at {srate / 1e6:.4g} MS/s",
    )
    filters(r)


def passes(cycles, n, order):
    """How much of a tone of CYCLES a value the filter over N samples a value lets through: 1 the mean, 2 CIC2."""
    return abs(np.sin(np.pi * cycles) / (n * np.sin(np.pi * cycles / n))) ** order


def filters(r):
    """CIC2 against the mean, which HRES_MEAN brings back: tones too fast for the record, and an edge's place."""
    if not r.has(F_CIC2, "high resolution's filter against false signals"):
        return
    n, value = 250, 2e-6  # a value at 1 ms/div: samples and seconds
    kinds = (("NORM", 0, "sample mode"), ("HRES", HRES_MEAN, "the mean"), ("HRES", 0, "CIC2"))
    amp, edge = {}, {}
    try:
        r.set(f"CHAN1:SCAL {VDIV:g}", "SOUR:FUNC SIN", "SOUR:VOLT 3", "TIM:SCAL 1e-3")  # the range first: 3 V is far past the one before
        for order, (kind, word, name) in enumerate(kinds):
            r.set("ACQ:TYPE NORM", f":DEBug:FPGA {SCRATCH},{word}", f"ACQ:TYPE {kind}")  # read at a change of setup
            r.set("SOUR:FUNC SIN")
            for cycles in (0.77, 1.23):
                freq = cycles / value
                r.set(f"SOUR:FREQ {freq:.0f}")
                r.sleep(0.4)
                _, t, v = r.record()
                # in whole counts: the bytes are 16/15 of them, rounded, which leaves a small tone's 6 % short
                amp[order, cycles] = sine(t, np.round(v / VDIV * 25), freq, block=1000)[0]
            r.set("SOUR:FUNC PULS", "SOUR:FREQ 5300", "SOUR:PULS:DCYC 50")
            r.sleep(0.4)
            at = []
            for _ in range(4):
                _, t, v = r.record()
                rise = level_edges(t, v, 0)[0]
                at.append(rise[np.argmin(np.abs(rise))] if len(rise) else np.inf)
            edge[order] = np.array(at) / value
            used = int(r.s.query(f":DEBug:FPGA? {ACQ_SHIFT}")) >> 8 & 3
            if order and used != order - 1:
                return r.check(f"high resolution as {name}", False, f"the image is set to filter {used}")
    finally:
        r.set(f":DEBug:FPGA {SCRATCH},0", "ACQ:TYPE NORM")
    for cycles in (0.77, 1.23):
        got = [amp[k, cycles] / amp[0, cycles] for k in (1, 2)]
        want = [passes(cycles, n, k) for k in (1, 2)]
        db = [f"{-20 * np.log10(max(g, 1e-4)):.1f} dB ({-20 * np.log10(w):.1f})" for g, w in zip(got, want)]
        r.check(
            f"high resolution, a false signal of {cycles / value / 1e3:.0f} kHz at 500 kS/s",
            all(abs(g - w) < 0.1 * w + 0.002 for g, w in zip(got, want)),
            f"{db[1]} weaker, by the mean {db[0]}",
        )
    r.check(
        "high resolution, an edge where sample mode has it",
        np.max(np.abs(edge[2])) < 0.15 and np.max(np.abs(edge[0])) < 1.1,
        f"{np.mean(edge[2]) * value / US:+.2f} us from the trigger, by the mean {np.mean(edge[1]) * value / US:+.2f}, "
        f"in sample mode {np.min(edge[0]) * value / US:+.2f} to {np.max(edge[0]) * value / US:+.2f}",
    )


def peak(r):
    # pulses of 1 us, 964 us apart, at a sample each 20 us: sample mode meets one in twenty
    period = 964e-6
    r.upload(NEEDLE, period)
    r.set("TIM:SCAL 1e-2")
    seen = {}
    for kind in ("PEAK", "NORM"):
        r.set(f"ACQ:TYPE {kind}")
        r.sleep(0.8)
        _, t, v = r.record()
        high = v[: len(v) // 2 * 2].reshape(-1, 2).max(axis=1) > 0
        seen[kind], want = int(high[0]) + int(np.sum(high[1:] & ~high[:-1])), np.ptp(t) / period
    r.check(
        "peak detect, every 1 us pulse at 10 ms/div", abs(seen["PEAK"] - want) <= 2, f"{seen['PEAK']} of {want:.0f}"
    )
    r.check("  sample mode misses most", seen["NORM"] < want / 2, f"{seen['NORM']} of {want:.0f}", bad=ASK)


def roll(r):
    freq, tb = 10.0, 0.02
    r.set("SOUR:FUNC SIN", f"SOUR:FREQ {freq:g}", f"TIM:SCAL {tb:g}", "TRIG:SWE AUTO")
    t = np.arange(300) * tb / 25
    m = np.column_stack([np.sin(2 * np.pi * freq * t), np.cos(2 * np.pi * freq * t), np.ones(300)])
    spread = {}
    for mode in ("OFF", "FORC"):
        r.set(f"ACQ:ROLL {mode}")
        r.sleep(1.5)
        turn = []
        for k in range(6):
            (p, q, _), *_ = np.linalg.lstsq(m, r.view().mean(axis=1), rcond=None)
            turn.append((p + 1j * q) / max(np.hypot(p, q), 1e-9))
            r.sleep(0.11 + 0.013 * k)
        spread[mode] = 1 - abs(np.mean(turn))
    pre, t, v = r.record()
    _, _, step, df, res = sine(t, v, freq, block=1000)
    r.check(
        "roll off at 20 ms/div: the trace stands", spread["OFF"] < 0.05, f"its phase spreads {spread['OFF']:.2f} of 1"
    )
    r.check("roll on: the trace moves on", spread["FORC"] > 0.1, f"its phase spreads {spread['FORC']:.2f} of 1")
    r.check(
        "roll's record",
        pre["xorig"] == 0 and len(v) == 8000 and step < 20 and abs(df - 1) < 2e-3 and res < 0.1,
        f"{len(v)} samples, phase steady to {step:.0f}, the sine {100 * df - 100:+.2f} % off in frequency, "
        f"{100 * res:.0f} % residual"
        + ("" if pre["xorig"] == 0 else "; it has a trigger: not rolling"),
    )


def bmp(b):
    """DISP:DATA?'s 4-bit BMP, its rows from the top, as palette indexes of 240 x 320."""
    d = np.frombuffer(b[int.from_bytes(b[10:14], "little") :], np.uint8)[: 160 * 240].reshape(240, 160)
    return np.stack([d >> 4, d & 15], axis=2).reshape(240, 320)


def ref(r):
    _, held, shown, follow = (int(x) for x in r.s.query(":REF:STAT?").split(","))
    free = [n for n in range(4) if not held >> n & 1]
    if not free:
        return r.check("reference", False, "all four hold a trace: clear one to check it", bad=ASK)
    n, others = free[0] + 1, [k + 1 for k in range(4) if shown >> k & 1]
    r.set("SOUR:FUNC SIN", "SOUR:FREQ 10000", f"SOUR:VOLT {AMP / 2:g}", "STOP")
    r.sleep(0.5)
    try:
        r.set(
            *(f":REF{k}:DISP OFF" for k in others), f":REF{n}:SAVE CHAN1", f":REF{n}:FOLL OFF"
        )  # the gateware draws the first two shown
        r.sleep(0.5)
        err = r.error()
        if err:
            return r.check("reference, saved", False, err)
        kept = np.frombuffer(r.s.query_ieee(f":REF{n}:DATA?"), np.int8).astype(float).reshape(300, 2)
        off = np.abs(np.sort(kept, axis=1) - r.view()).max()
        r.check(
            "reference, its points are the trace's",
            off <= 1.01 and np.ptp(kept) > 40,
            f"within {off:.1f} counts, {np.ptp(kept):.0f} high",
        )
        # the live trace out of the way, then the screen with and without the reference
        r.set("RUN", f"CHAN1:OFFS {2.5 * VDIV:g}")
        r.sleep(0.6)
        r.set("STOP")
        r.sleep(0.5)
        with_it = bmp(r.s.query_ieee("DISP:DATA?", 5000))
        r.set(f":REF{n}:DISP OFF")
        r.sleep(0.5)
        new = with_it != bmp(r.s.query_ieee("DISP:DATA?", 5000))
        rows = np.arange(240)[:, None]
        near = (rows >= 119 - kept.max(axis=1) - 2) & (rows <= 119 - kept.min(axis=1) + 2)
        there = np.mean(np.any(new[:, 12:312] & near, axis=0))
        r.check("reference, drawn where it was saved", there > 0.9, f"in {100 * there:.0f} % of the columns")
    finally:
        r.set("RUN", f":REF{n}:CLE", f":REF{n}:FOLL {follow >> (n - 1) & 1}", *(f":REF{k}:DISP ON" for k in others))
        r.sleep(0.5)


# --- the captures the screen joins, and what stays of them ---

INK = 4  # CH1's trace in a screenshot (src/scrpng.c: 2 + its palette register C2). What is drawn dim, persistence's band and
# a frame's captures but the last, has the index of the border's ticks: found against a picture without it (lit)
GAP = slice(119 - 45, 119 - 32)  # rows only the rare pulses reach: 33 to 45 counts up, the square 25, they 50


def tall(px):
    """Columns in which the bright trace reaches where only a rare pulse does; one is 100 wide at 5 us/div."""
    return int(np.sum(np.any(px[GAP] == INK, axis=0)))


def lit(px, plain):
    """The same, bright or dim: where the picture isn't PLAIN, the one without them."""
    return int(np.sum(np.any(px[GAP] != plain[GAP], axis=0)))


def rare(r):
    """The whole memory at 5 us/div on the square with rare pulses; returns the picture of the square without them."""
    r.set("ACQ:MDEP 65536", "TIM:SCAL 5e-6", "WAV:STOP 32768")
    r.upload(PLAIN, RARE_S)
    r.sleep(0.6)
    plain = r.picture()
    if tall(plain):
        raise Bad("the square reaches where only its rare pulses should")
    if np.sum(np.any(plain == INK, axis=0)) < 290:
        raise Bad("no trace found on the screenshot")
    r.upload(RARE, RARE_S)
    r.sleep(0.6)
    return plain


def live(r):
    r.set("SOUR:FUNC SIN", "SOUR:FREQ 1e6", "ACQ:MDEP 65536")
    # The model's figure (docs/gateware-firmware.md), a tenth less for what pauses captures (a decoder, Span Record).
    # More than back to back is impossible: that is the record's own time
    for tb, told in ((5e-6, 7525), (2e-5, 1900), (1e-4, 550)):
        n, rate = whole(tb, 1, False)
        r.set(f"TIM:SCAL {tb:g}")
        r.sleep(0.5)
        got = r.rate()
        r.check(
            f"captures a second at {tb / US:g} us/div",
            0.9 * told <= got <= 1.01 * rate / n,
            f"{got:.0f}, {told} in the model, back to back {rate / n:.0f}",
        )
    r.set("TIM:SCAL 5e-6", "SOUR:FREQ 1000")
    r.sleep(0.5)
    got = r.rate()
    r.check("  of a 1 kHz sine, every period", abs(got - 1000) <= 20, f"{got:.0f}")
    plain = rare(r)
    n = 12
    pics = [r.picture() for _ in range(n)]
    seen = [px for px in pics if lit(px, plain) >= 5]
    # with one capture a frame four of twelve would be one run in 100,000
    r.check(
        "rare pulses on the screen",
        len(seen) >= 4,
        f"on {len(seen)} of {n} screenshots, 1 in 60 with one capture a frame",
    )


def extremes(r):
    rare(r)
    got, last = [], 0
    for k in range(20):
        got.append([r.s.measure(1, x) for x in ("MAXimum", "MINimum", "PKPK")])
        last += np.abs(r.view()).max() > 40
        r.sleep(0.02 + 0.003 * k)
    high, low, both = (np.array(got) * (1, -1, 0.5) > 0.8).sum(axis=0)
    r.check(
        "maximum, minimum and Vpp hold the rare pulses",
        min(high, low, both) >= 10,
        f"{high}, {low} and {both} of 20 readings",
    )
    r.check("  the last capture seldom has one", last <= 7, f"{last} of 20", bad=ASK)
    r.upload(PLAIN, RARE_S)
    r.sleep(0.6)
    top = r.s.measure(1, "MAXimum")
    r.check("  and let go of them", 0.4 < top < 0.7, f"{top:+.2f} V without them")


def keep(r):
    plain = rare(r)
    for _ in range(8):
        r.set("RUN")
        r.sleep(0.3)
        r.set("STOP")
        r.sleep(0.4)
        was = lit(r.picture(), plain)
        if was >= 5 and r.view()[:, 1].max() < 40:
            break
    else:
        return r.check("a picture after Stop", False, "none of 8 held a pulse that the last capture hasn't")
    r.sleep(0.5)
    r.record()
    r.sleep(0.3)
    now = lit(r.picture(), plain)
    r.check("the picture stays after Stop, through a record read", now == was, f"a pulse in {was} columns, then {now}")
    r.set("TIM:OFFS 1e-6")
    r.sleep(0.4)
    px = r.picture()
    trace = int(np.sum(np.any(px == INK, axis=0)))
    r.check(
        "a move leaves the last capture alone",
        lit(px, plain) == 0 and trace > 290,
        f"the pulse in {lit(px, plain)} columns, a trace in {trace}",
    )


def persist(r):
    r.check("persistence is off until asked for", r.persist.startswith("0"), f"it was {r.persist}", bad=ASK)
    plain = rare(r)

    def left(pulses):
        """Columns still lit where the pulses were, and the trace there, once the plain square plays again."""
        if pulses:
            r.upload(RARE, RARE_S)
            r.sleep(0.8)
        r.upload(PLAIN, RARE_S)
        r.sleep(0.6)
        px = r.picture()
        return lit(px, plain), tall(px)

    try:
        stay, _ = left(False)
        r.check("without persistence the pulses leave nothing", stay == 0, f"{stay} columns lit")
        r.set("DISP:CONT PERSISTENCE,1")
        stay, ink = left(True)
        r.check(
            "persistence keeps the pulses",
            stay >= 50 and not ink,
            f"{stay} columns lit after them, {ink} in the trace's colour",
        )
        r.set("DISP:CONT CLEAR")
        r.sleep(0.5)
        stay = lit(r.picture(), plain)
        r.check("Clear display removes them", stay == 0, f"{stay} columns lit")
        r.set("DISP:CONT PERSISTENCE,0")
        stay, _ = left(True)
        r.check("off again they leave nothing", stay == 0, f"{stay} columns lit")
    finally:
        r.set("DISP:CONT PERSISTENCE,0")


# --- a stopped record ---


def off_record(t, c, x, xinc, col, v):
    """Of the view's values that lie inside the record: (how many, how many don't fit its samples C at T). Value k
    holds time X[k] and reaches no further than a column past its own span, whichever way the view was asked."""
    inside = np.flatnonzero((x - col >= t[0]) & (x + xinc + col <= t[-1]))
    a, b = np.searchsorted(t, x[inside] - col) - 1, np.searchsorted(t, x[inside] + xinc + col) + 1
    wrong = 0
    for k, i, j, here in zip(inside, np.maximum(a, 0), b, np.interp(x[inside], t, c)):
        lo, hi = v[k]
        wrong += lo < c[i:j].min() - 3 or hi > c[i:j].max() + 3 or not lo - 3 <= here <= hi + 3
    return len(inside), int(wrong)


def zoom(r):
    r.set("SOUR:FUNC SIN", "SOUR:FREQ 50000")
    r.sleep(0.5)
    r.set("STOP")
    # 3 columns in 100 may be off by the noise between two samples; another place or timebase puts most of them off
    r.sleep(0.4)
    _, t, v = r.record()
    c = v / VDIV * 25
    for tb, at in ((5e-6, 0), (1e-6, 3e-5), (5e-5, 0), (2e-5, -3e-5)):
        r.set(f"TIM:SCAL {tb:g}", f"TIM:OFFS {at:g}")
        r.sleep(0.4)
        x, xinc, w = r.window()
        col, mid = tb / 25, (x[0] + x[-1] + xinc) / 2
        n, wrong = off_record(t, c, x, xinc, col, w / VDIV * 25)
        r.check(
            f"stopped at 20 us/div, seen at {tb / US:g} us/div and {at / US:g} us",
            n >= 150 and wrong <= 0.03 * n and abs(mid - at) <= 5 * max(col, xinc),
            f"{wrong} of {n} columns off the record, the middle at {mid / US:+.2f} us",
        )
    r.set("TIM:SCAL 2e-5", "TIM:OFFS 0")
    for vdiv, pos in ((1.0, 0.0), (1.0, 1.0)):
        r.set(f"CHAN1:SCAL {vdiv:g}", f"CHAN1:OFFS {pos:g}")
        r.sleep(0.5)
        rows = 40 + np.flatnonzero(np.sum(r.picture()[40:186] == INK, axis=1) >= 3)
        got = (119 - rows[0], 119 - rows[-1]) if len(rows) else (0, 0)
        want = [(y + pos) / vdiv * 25 for y in (v.max(), v.min())]
        r.check(
            f"stopped, then {vdiv:g} V/div and {pos:g} V up",
            max(abs(g - w) for g, w in zip(got, want)) <= 3,
            f"the trace from {got[1]} to {got[0]} counts, {want[1]:.0f} to {want[0]:.0f} by the record",
        )
    r.set("CHAN1:OFFS 0", f"CHAN1:SCAL {VDIV:g}")
    n = r.captures()
    r.set("TRIG:SWE AUTO")
    r.sleep(0.6)
    st, new = r.s.query("TRIG:STAT?"), r.captures() - n & 0xFFFF
    same = np.array_equal(r.record()[2], v)
    r.check(
        "a sweep chosen while stopped keeps the record",
        st == "STOP" and not new and same,
        f"{st}, {new} new captures, the record {'the same' if same else 'another'}",
    )
    r.set("RUN")
    r.sleep(0.5)
    st, new = r.s.query("TRIG:STAT?"), r.captures() - n & 0xFFFF
    r.check("  and Run goes on", st != "STOP" and new > 0, f"{st}, {new} captures")


def amplitude(r):
    def one(name, want, vpp):
        """VPP: the limits of Pk-pk, the picture's, so with the noise and overshoot of thousands of captures."""
        r.sleep(0.6)
        amp, pk = (np.median([r.s.measure(1, k) for _ in range(3)]) for k in ("VAMP", "PKPK"))
        r.check(
            f"Amplitude, {name}",
            abs(amp - want) <= 0.06 * want and vpp[0] <= pk <= vpp[1],
            f"{amp:.3f} V of {want:g}, Pk-pk {pk:.3f}",
        )

    r.set("SOUR:FREQ 10000")
    for duty in (10, 50, 90):
        r.set("SOUR:FUNC PULS", f"SOUR:PULS:DCYC {duty}")
        one(f"a square of {duty} % duty", AMP, (0.97 * AMP, 1.4 * AMP))
    r.set("SOUR:FUNC SIN")
    one("a sine", AMP, (0.95 * AMP, 1.12 * AMP))
    r.set("SOUR:FUNC RAMP", "SOUR:RAMP:SYMM 50")
    one("a triangle", AMP, (0.95 * AMP, 1.12 * AMP))
    r.upload(SPIKY)
    one("a square between spikes of twice its height", AMP / 2, (0.9 * AMP, 1.12 * AMP))


# --- the edge trigger's choices ---


def edge_at_0(level, sides):
    """SIDES collects the way the signal goes through LEVEL."""

    def judge(t, v):
        before, at, after = np.interp((-2 * US, 0, 2 * US), t, v)
        sides.append(int(np.sign(after - before)))
        return "" if abs(at - level) < 0.15 else f"the signal is at {at:+.2f} V at the trigger, not {level:g}"

    return judge


def trigger(r):
    sides = []
    r.set("SOUR:FUNC SIN", "SOUR:FREQ 10000", "TRIG:EDGE:SLOP EITH")
    if r.must("either edge of a sine", edge_at_0(0, sides), reads=12):
        r.check("  rising and falling", set(sides) == {-1, 1}, f"{sides.count(1)} and {sides.count(-1)} of 12 records")

    r.set("TRIG:EDGE:SLOP POS")
    r.upload(BUMP)
    for on in (False, True):
        r.set(f"TRIG:EDGE:NREJ {'ON' if on else 'OFF'}")
        after = []  # the signal 8 us past the trigger: above the level, or back under it after the bump
        name = f"noise reject {'on' if on else 'off'}, a bump on a falling slope"
        if r.must(name, lambda t, v: after.append(np.interp(8 * US, t, v)) or "", reads=12):
            n = sum(a < 0 for a in after)
            r.check(
                "  the bump doesn't trigger" if on else "  the bump triggers too",
                (n == 0) == on,
                f"{n} of 12 records",
                bad=STOP if on else ASK,
            )
    r.set("TRIG:EDGE:NREJ OFF")

    r.upload(SWING, SWING_S)
    for coup in ("DC", "LFR"):
        r.set(f"TRIG:COUP {coup}")
        mean = []
        near = lambda t, v: mean.append(np.mean(v[np.abs(t) < 20 * US])) or ""  # noqa: E731
        if r.must(f"50 kHz on a 100 Hz swing, coupling {coup}", near, reads=16):
            far = np.abs(mean).max()
            if coup == "DC":
                r.check("  only where it crosses the level", far < 0.45, f"within {far:.2f} V of it", bad=ASK)
            else:
                r.check("  all along the swing", far > 0.45, f"to {far:.2f} V of +-0.6")

    r.set("SOUR:FUNC SIN", "SOUR:FREQ 10000", "SOUR:VOLT 1", "SOUR:VOLT:OFFS 0.8", "TRIG:COUP DC")
    r.must_not("a sine from 0.3 to 1.3 V, level 0, coupling DC")
    r.set("TRIG:COUP AC")
    r.must("  coupling AC", edge_at_0(0.8, []))


def view(r):
    """As the panel's live loop: a window of ten divisions cut by WAV:PRE?, then WAV:VIEW? again and again, each
    dropped unless its sample interval and origin are those told."""
    r.set("SOUR:FUNC SIN")
    for tb, freq, depth in ((5e-6, 1e5, 65536), (2e-5, 2e4, 8000)):
        r.set(f"ACQ:MDEP {depth}", f"TIM:SCAL {tb:g}", f"SOUR:FREQ {freq:g}")
        r.set("WAV:STAR 1", f"WAV:STOP {min(depth, 32768)}")
        r.sleep(0.6)
        pre = r.s.preamble()
        trig, span = round(-pre["xorig"] / pre["xinc"]), round(10 * tb / pre["xinc"])
        first, stride, n = trig - span // 2, -(-span // 320), 40
        r.set(f"WAV:STAR {first + 1}", f"WAV:STOP {first + span}")
        bad, t0 = [], r.clock()
        for _ in range(n):
            x, xinc, v = r.window(320)
            lo, hi = v[min(max(int(-x[0] / xinc), 0), len(v) - 1)]
            if len(v) != -(-span // stride) or abs(xinc / (stride * pre["xinc"]) - 1) > 1e-5:
                bad.append(f"{len(v)} values {xinc / pre['xinc']:g} samples apart, not {stride}")
            elif abs(x[0] / pre["xinc"] - (first - trig)) > 0.6:
                bad.append(f"the origin at sample {x[0] / pre['xinc']:.1f}, not {first - trig}")
            elif not lo - 0.15 <= 0 <= hi + 0.15:
                bad.append(f"{lo:+.2f} to {hi:+.2f} V at the trigger")
        per_s = n / (r.clock() - t0)
        name = f"WAV:VIEW? at {tb / US:g} us/div"
        r.check(f"{name}, as asked", not bad, f"{len(bad)} of {n}: {bad[0]}" if bad else f"all {n}")
        # the panel drew 5 to 10 a second when it read whole records
        r.check(f"{name}, how often", per_s >= 20, f"{per_s:.0f} a second", bad=ASK)
    # Each read the whole record at 1 ms/div and slower once, 108 ms on an HDS242S, and the captures waited for it
    r.set("ACQ:MDEP 65536", "SOUR:FUNC PULS", "SOUR:PULS:DCYC 50", "SOUR:FREQ 200")
    for tb, told in ((1e-3, 50), (2e-3, 28)):  # the model's, for this signal
        n, rate = whole(tb, 1, False)
        r.set(f"TIM:SCAL {tb:g}")
        r.sleep(0.8)
        took, was, t0 = [], r.captures(), r.clock()
        while r.clock() - t0 < 3:
            t = r.clock()
            r.s.query_ieee("WAV:VIEW? 300", 3000)
            took.append(r.clock() - t)
        got = (r.captures() - was & 0xFFFF) / (r.clock() - t0)
        ms, name = 1e3 * np.median(took), f"WAV:VIEW? at {tb / US / 1000:g} ms/div"
        r.check(f"{name}, as fast as elsewhere", ms <= 20, f"median {ms:.1f} ms, longest {1e3 * max(took):.1f}")
        r.check(
            "  captures a second meanwhile",
            0.85 * told <= got <= 1.02 * rate / n,
            f"{got:.0f}, {told} in the model, back to back {rate / n:.0f}",
        )


# --- two levels of brightness, averaging, segments, the generator as source ---


def dim(r):
    if not r.has(F_BRIGHT, "a rare pulse dim"):
        return
    plain = rare(r)
    try:
        for on in (False, True):
            r.set(f"DISP:CONT PERSISTENCE,{int(on)}")
            r.sleep(0.8)
            pics = [r.picture() for _ in range(12)]
            seen = [px for px in pics if lit(px, plain) >= 5]
            faint = sum(tall(px) == 0 for px in seen)
            trace = min(int(np.sum(np.any(px == INK, axis=0))) for px in pics)
            r.check(
                f"a rare pulse dim, the last capture bright, persistence {'on' if on else 'off'}",
                len(seen) >= (12 if on else 4) and 2 * faint > len(seen) and trace > 290,
                f"on {len(seen)} of 12 screenshots, dim on {faint}, a bright trace in {trace} columns at least",
            )
    finally:
        r.set("DISP:CONT PERSISTENCE,0")


def counted(v, vdiv):
    """Volts back as the record's whole counts."""
    return np.round(v / vdiv * 25)


def rise(t, v, at=0.8):
    """Seconds from -AT to AT volts about the trigger, and when the middle is crossed."""
    a, m, b = (level_edges(t, v, x, 0.05)[0] for x in (-at, 0, at))
    if not (len(a) and len(m) and len(b)):
        raise Bad("no rising edge in the record")
    a, m, b = (e[np.argmin(np.abs(e))] for e in (a, m, b))
    return b - a, m


def average(r):
    if not r.has(F_AVERAGE, "averaging"):
        return
    was = r.s.query("ACQ:COUN?")
    try:
        vdiv = 0.01
        r.set("SOUR:FUNC SIN", "SOUR:FREQ 10000", "SOUR:VOLT 0.05", f"CHAN1:SCAL {vdiv:g}")
        r.sleep(0.6)
        one = []
        for _ in range(4):
            _, t, v = r.record()
            one.append((noise(counted(v, vdiv)) ** 2, sine(t, v, 1e4, block=len(v))[0]))
            r.sleep(0.05)
        n0, a0 = math.sqrt(np.mean([x[0] for x in one])), np.mean([x[1] for x in one])
        # A record holds whole counts: their rounding, 1/12, is in both figures and isn't averaged. A Single is a plain
        # mean of 2; of 32 it takes noise down 5.4 times (docs/gateware-design.md "Averaging"). 25 % either way: what
        # repeats with the sampling doesn't go, and the records are few
        quiet, loud = n0 < 0.45, n0 > 1.5  # an HDS242S: 0.47; 3 to 10 with a bad probe connection, which triggers on the wrong slope
        unsure = ": too little noise to tell" if quiet else ": too much noise to tell, check the probe's connection and ground" if loud else ""
        for n, root in ((2, math.sqrt(2)), (32, 5.4)):
            r.set(f"ACQ:COUN {n}", "ACQ:TYPE AVER")
            ended = r.single()
            kept = int(r.s.query(f":DEBug:FPGA? {AVG_COUNT}"))
            how = "ended" if ended else "still runs"
            r.check(f"averaging, a Single of {n}", ended and kept == n, f"{how}, {kept} in it")
            _, t, v = r.record()
            got, want = noise(counted(v, vdiv)), math.sqrt(max(n0**2 - 1 / 12, 0) / root**2 + 1 / 12)
            r.check(
                f"  noise down by the root of {n}",
                not unsure and 0.75 * want <= got <= 1.25 * want,
                f"{got:.2f} counts RMS of {n0:.2f}, {want:.2f} reckoned with the rounding"
                + unsure,
                bad=ASK if unsure else STOP,
            )
            amp = sine(t, v, 1e4, block=len(v))[0]
            r.check("  the sine as high", abs(amp / a0 - 1) < 0.03, f"{2e3 * amp:.1f} of {2e3 * a0:.1f} mVpp", bad=ASK if loud else STOP)

        r.set("ACQ:TYPE NORM", f"CHAN1:SCAL {VDIV:g}", f"SOUR:VOLT {AMP:g}", "SOUR:FUNC PULS", "SOUR:PULS:DCYC 50")
        r.set("SOUR:FREQ 100000", "TIM:SCAL 1e-6", "TRIG:SWE NORM", "RUN")
        r.sleep(0.5)
        edges = []
        for _ in range(5):
            pre, t, v = r.record()
            edges.append(rise(t, v)[0])
            r.sleep(0.05)
        r.set("ACQ:TYPE AVER")
        r.single()
        _, t, v = r.record()
        took, mid = rise(t, v)
        # each capture is laid on its trigger to the nearest sample, so half of one either way
        r.check(
            "  an edge not smeared, at the trigger",
            took - np.median(edges) <= 2 * pre["xinc"] and abs(mid) <= 2 * pre["xinc"],
            f"10 to 90 % in {1e9 * took:.1f} ns, {1e9 * np.median(edges):.1f} in one capture, at {1e9 * mid:+.1f} ns",
        )

        told = 7700  # docs/gateware-design.md: 8000 values and their adding, one channel at 1 us/div
        r.set("SOUR:FUNC SIN", "SOUR:FREQ 1e6", "TRIG:SWE NORM", "RUN", "DISP:CONT CLEAR")  # the count starts again
        r.sleep(0.2)
        n, t0 = int(r.s.query(f":DEBug:FPGA? {AVG_COUNT}")), r.clock()
        r.sleep(1.0)
        n = int(r.s.query(f":DEBug:FPGA? {AVG_COUNT}")) - n
        got = n / (r.clock() - t0)
        r.check("  captures a second at 1 us/div", 0.9 * told <= got <= 1.05 * told, f"{got:.0f}, {told} reckoned")
    finally:
        r.set("ACQ:TYPE NORM", f"ACQ:COUN {was}")


def walk(r, shortest):
    """Every segment held, from the oldest: (which of the table's pulses, its time) or what is wrong with it."""
    got = []
    for i in range(1, int(r.s.query(":WAV:SEGM:COUN?")) + 1):
        r.set(f"ACQ:SEGM:IND {i}")
        at = float(r.s.query(":WAV:SEGM:TTAG?"))
        _, t, v = r.record()
        up, down = level_edges(t, v, 0)
        if not len(up) or np.min(np.abs(up)) > 0.1 * US:
            raise Bad(f"segment {i}: no rising edge at its trigger")
        up = up[np.argmin(np.abs(up))]
        wide = (down[down > up][0] - up) / SEG_POINT if np.any(down > up) else np.nan
        which = round(wide) - shortest if wide == wide else -1
        if not 0 <= which < len(SEG_GAPS) or abs(wide - round(wide)) > 0.2:
            raise Bad(f"segment {i}: its pulse is {wide * SEG_POINT / US:.2f} us wide, none of the table's")
        got.append((which, at))
    return got


def stamps(r, name, got, n):
    """GOT is N segments of successive pulses, each as long after the last as the table has it."""
    turn, place = SEG_POINTS * SEG_POINT, SEG_AT * SEG_POINT
    r.check(name, len(got) == n, f"{len(got)} held of {n}")
    off, missed = [0.0], 0
    for (a, ta), (b, tb) in zip(got, got[1:]):
        gap = place[b] - place[a]
        turns = round((tb - ta - gap) / turn)
        off.append(tb - ta - gap - turns * turn)
        missed += abs(turns * len(SEG_GAPS) + b - a - 1)
    worst_ns = 1e9 * max(off, key=abs)
    # half a clock: a stamp one clock out shows as 8 ns, noise on an edge is about one
    text = f"{worst_ns:+.2f} ns at most, over {1e3 * got[-1][1]:.3f} ms"
    r.check("  their times against the table", abs(worst_ns) <= 4, text)
    r.check("  in order, no pulse missed", missed == 0, f"{missed} missed")


def spans(px):
    """The bright trace's highest and lowest row in each column."""
    ink = px[40:200] == INK
    none = ~ink.any(axis=0)
    return np.where(none, 999, 40 + ink.argmax(axis=0)), np.where(none, -1, 199 - ink[::-1].argmax(axis=0))


def segments(r):
    if not r.has(F_SEGMENTS, "segments"):
        return
    was = r.s.query("ACQ:SEGM:COUN?")
    try:
        r.upload(pulses(SEG_FIRST), SEG_POINTS * SEG_POINT)
        r.set("TIM:SCAL 1e-6", "ACQ:SEGM:COUN 200", "ACQ:MODE SEGM")
        for n in (200, 10):
            r.set(f"ACQ:SEGM:COUN {n}", "RUN")
            ended = r.single()
            r.check(f"segments, a Single of {n}", ended, "ended by itself" if ended else "still runs")
            stamps(r, "  as many held", walk(r, SEG_FIRST), n)
        # Show All: in each column from the highest to the lowest of all the single ones
        tops, ends, pics = [], [], []
        for i in range(1, int(r.s.query(":WAV:SEGM:COUN?")) + 1):
            r.set(f"ACQ:SEGM:IND {i}")
            r.sleep(0.15)
            pics.append(r.picture())
            top, end = spans(pics[-1])
            tops.append(top)
            ends.append(end)
        r.set("ACQ:SEGM:ANAL")
        r.sleep(0.4)
        both = r.picture()
        want = (np.min(tops, axis=0) <= GAP.start) & (np.max(ends, axis=0) >= GAP.stop - 1)
        # whatever the picture has there without a trace: in most of the single ones
        ground = np.median([px[GAP] for px in pics], axis=0)
        have = np.any(both[GAP] != ground, axis=0)
        r.check(
            "  Show All is the single ones together",
            # an edge's column goes either way with the noise, two edges a pulse
            want.sum() >= 50 and np.sum(want != have) <= 0.2 * want.sum(),
            f"{want.sum()} columns between the levels by the single ones, {np.sum(have)} lit, "
            f"{np.sum(want != have)} differ",
        )
        # Run goes round: pulses of another table played meanwhile push the first one's out
        r.upload(pulses(SEG_FIRST), SEG_POINTS * SEG_POINT)
        r.set("TRIG:SWE NORM", "RUN")
        r.sleep(0.3)
        full = int(r.s.query(":WAV:SEGM:COUN?"))
        r.upload(pulses(SEG_OTHER), SEG_POINTS * SEG_POINT)
        r.sleep(0.3)
        r.set("STOP")
        r.sleep(0.2)
        r.check("segments, Run: a full ring while it runs", full == 10, f"{full} held of 10")
        shown = r.s.query("ACQ:SEGM:IND?")
        stamps(r, "  Stop keeps the newest 10", walk(r, SEG_OTHER), 10)
        r.check("  the newest one shown", shown == "10", f"number {shown}")
    finally:
        r.set("ACQ:MODE RTIM", f"ACQ:SEGM:COUN {was}", "TRIG:SWE NORM", "RUN")
    r.sleep(0.5)
    r.set("SOUR:FUNC SIN", "SOUR:FREQ 100000")
    r.sleep(0.3)
    mode, n = r.s.query("ACQ:MODE?"), len(r.record()[2])
    r.check("segments off: whole records again", mode == "RTIM" and n == 8000, f"{mode}, {n} samples")


def wgen(r):
    if not r.has(F_TRGOUT, "the generator as source"):
        return
    clock = 8e-9

    def edge():
        """Where CH1 shows the generator's rising edge, from the trigger: median and spread of twelve records."""
        r.sleep(0.4)
        at = []
        for _ in range(12):
            _, t, v = r.record()
            up = level_edges(t, v, 0)[0]
            if not len(up):
                raise Bad("no edge of the generator's on CH1")
            at.append(up[np.argmin(np.abs(up))])
            r.sleep(0.02)
        return float(np.median(at)), float(np.ptp(at))

    try:
        # the level is above the signal, so nothing here can be CH1's trigger
        r.set("SOUR:FUNC PULS", "SOUR:PULS:DCYC 50", "TIM:SCAL 2e-7", "TRIG:EDGE:LEV 1.8", "TRIG:EDGE:SOUR WGEN")
        err = r.error()
        st = r.states()
        if err or st.count("TD") < 8:
            return r.check("the generator as source", False, err or f"doesn't trigger ({', '.join(sorted(set(st)))})")
        # the firmware's own delay, which it writes with every setting: only read here
        delay = int(r.s.query(f":DEBug:FPGA? {TRG_GEN_DELAY}"))
        late = []
        for freq in (1e6, 312500):  # 125 and 400 clocks a period: no jitter of the generator's own
            r.set(f"SOUR:FREQ {freq:g}")
            at, spread = edge()  # the way through DAC and ADC, some 170 ns without a delay, is under half of 1 us
            late.append(at)
            r.check(
                f"the generator as source at {freq / 1e3:g} kHz, its edge stands",
                spread <= clock + 1e-9,
                f"{1e9 * at:+.1f} ns from the trigger, {1e9 * spread:.1f} ns apart",
            )
        apart, at = abs(late[0] - late[1]), np.mean(late)
        r.check("  the same at both", apart <= clock, f"{1e9 * apart:.1f} ns apart")
        if r.probe != 1:  # a 1X one delays the edge some 17 ns more (HDS242S, 2026-12-23): the firmware's delay allows for that
            return r.check("  and at the trigger", False, f"{1e9 * at:+.1f} ns: judged with a 1X probe only", bad=ASK)
        # whole clocks leave up to half a one, and one more for the unit and the probe (-5.4 ns on an HDS242S)
        ok = max(np.abs(late)) <= 1.5 * clock
        want = "" if ok else f"; this one wants TRG_GEN_DELAY = {round(delay + at / clock)}"
        r.check(f"  and at the trigger, with the firmware's {delay} clocks", ok, f"{1e9 * at:+.1f} ns{want}")
    finally:
        r.set("TRIG:EDGE:SOUR CHAN1")


def serial(r):
    if not r.has(F_SERIAL, "the UART trigger"):
        return
    trig = "TRIG:UART"
    keys = [f"{trig}:{k}" for k in ("TYPE", "QUAL", "DATA", "BURS", "IDLE")]
    keys += ["DEC:PROT", *(f"DEC:UART:{k}" for k in ("BAUD", "BITS", "PAR", "STOP", "POL", "SOUR"))]
    was = [(k, r.s.query(f"{k}?")) for k in keys]
    bit, every = 1e-6, {*UART_TEXT}

    def send(bit=bit, **kw):
        c = uart(**kw)
        r.upload(c, len(c) * bit / 2)

    try:
        r.set("DEC:PROT UART", "DEC:UART:SOUR CHAN1", "DEC:UART:BITS 8", "DEC:UART:PAR NONE", "DEC:UART:STOP 1")
        r.set("DEC:UART:POL NORM", "DEC:UART:BAUD 1000000", f"{trig}:BURS OFF", f"{trig}:IDLE 5e-5", f"{trig}:TYPE RDAT")
        r.set(f"{trig}:QUAL EQU", f"{trig}:DATA 82", "TRIG:MODE UART")
        send()
        # the byte, its comparisons and the bits
        for qual, value, hits in (("EQU", "R", "R"), ("EQU", "Z", ""), ("GRE", "n", "o"), ("LESS", '"', "!"), ("NOT", "U", "ART-ok!")):
            r.set(f"{trig}:QUAL {qual}", f"{trig}:DATA {ord(value)}")
            name = f"UART, a byte {qual} {ord(value):02X}"
            if hits:
                r.must(name, frame_at_0(bit, {*hits.encode()}), reads=6)
            else:
                r.must_not(name)
        r.set("TRIG:EDGE:LEV 1.8")
        r.must_not("UART, the level above the signal")
        r.set("TRIG:EDGE:LEV 0", f"{trig}:TYPE RSTO")
        r.must("UART, stop bits", frame_at_0(bit, every))
        # the Nth after the silence of 200 us
        r.set(f"{trig}:TYPE RSTA")
        for n in (1, 3, 8):
            r.set(f"{trig}:BURS {n}")
            r.must(f"UART, start of byte {n} of 8 after 50 us", frame_at_0(bit, {UART_TEXT[n - 1]}, start=True))
        r.set(f"{trig}:BURS 9")
        r.must_not("UART, byte 9 of 8")
        r.set(f"{trig}:BURS 1", f"{trig}:IDLE 3e-4")
        r.must_not("UART, after 300 us in a pause of 200")
        # errors
        r.set(f"{trig}:BURS OFF", f"{trig}:TYPE FRAM")
        r.must_not("UART, framing errors where there are none")
        send(bad={3: "stop"})
        r.must("UART, a framing error", frame_at_0(bit, {UART_TEXT[3]}, "stop"))
        r.set("DEC:UART:PAR EVEN", f"{trig}:TYPE PAR")
        send(parity=True)
        r.must_not("UART, parity errors where there are none")
        send(parity=True, bad={5: "parity"})
        r.must("UART, a parity error", frame_at_0(bit, {UART_TEXT[5]}, "parity", parity=True))
        # a line that idles low, and one that never pauses
        r.set("DEC:UART:PAR NONE", "DEC:UART:POL INV", f"{trig}:TYPE RDAT", f"{trig}:QUAL EQU", f"{trig}:DATA 107")
        send(low=True)
        r.must("UART, idle low", frame_at_0(bit, {ord("k")}, low=True))
        r.set("DEC:UART:POL NORM")
        send(gap=0)
        for c in "kA":
            r.set(f"{trig}:DATA {ord(c)}")
            r.must(f"UART without a pause, {ord(c):02X}", frame_at_0(bit, {ord(c)}))
        # speeds
        for baud, tb in ((115200, 2e-4), (10000000, 1e-6)):
            off = []
            r.set(f"DEC:UART:BAUD {baud}", f"TIM:SCAL {tb:g}")
            send(1 / baud)
            r.must(f"UART at {baud} baud", frame_at_0(1 / baud, {ord("A")}, off=off), reads=6)
            if off:
                print(f"       the place: {1e9 * np.median(off):+.1f} ns from the bit's middle")
        # the decoder's own rate, chosen anew; then another, which only a forced record can show in Normal:
        # one that falls in the pause holds too few bytes (3 of 12 on an HDS242S, 2026-12-23), so up to six
        r.set("TIM:SCAL 2e-5")
        for bit_now in (1e-6, 2e-6):
            send(bit_now)
            r.sleep(0.5)
            for _ in range(1 if bit_now == 1e-6 else 6):
                r.set("DEC:UART:BAUD AUTO" if bit_now == 1e-6 else "TRIG:FORC")
                r.sleep(1.5)
                st = r.s.query(f"{trig}:STAT?")
                word, baud = (st.split(",") + ["0"])[:2]
                found = word == "OK" and abs(float(baud) * bit_now - 1) < 0.03
                if found:
                    break
            if r.check("UART, Auto finds the rate", found, f"{st} of {1 / bit_now:.0f}"):
                r.must("  and triggers with it", frame_at_0(bit_now, {ord("A")}))
        r.set("DEC:UART:BAUD 1000000")
        send()
    finally:
        r.set("TRIG:MODE EDGE", *(f"{k} {v}" for k, v in was))
    left = [k for k, v in was if r.s.query(f"{k}?") != v]
    r.check("UART, the settings given back", not left, ", ".join(left) or "all")


def i2c_trigger(r):
    if not r.has(F_I2C, "the I2C trigger"):
        return
    trig, two = "TRIG:I2C", ("PROB", "SCAL", "OFFS", "COUP", "BWL")
    keys = ["DEC:I2C:SDA", *(f"{trig}:{k}" for k in ("TYPE", "DIR", "QUAL", "BYTE", "ACKN"))]
    keys += [f"{trig}:PATT:{k}{m}" for m in ("", ":MASK") for k in ("ADDR", "DATA", "DAT2")]  # a value sets its mask
    was = [(k, r.s.query(f"{k}?")) for k in keys]
    r.set("CHAN2:DISP ON", "TRIG:EDGE:SOUR CHAN2")
    was2 = [(f"CHAN2:{k}", r.s.query(f"CHAN2:{k}?")) for k in two] + [("TRIG:EDGE:LEV", r.s.query("TRIG:EDGE:LEV?"))]
    off = [f"{trig}:TYPE STAR", f"{trig}:PATT:ADDR -1", f"{trig}:PATT:DATA -1", f"{trig}:PATT:DAT2 -1", f"{trig}:QUAL EQU"]
    off += [f"{trig}:DIR EITH", f"{trig}:BYTE ANY", f"{trig}:ACKN ANY"]
    data = f"{trig}:TYPE DATA"
    try:
        r.set("CHAN2:DISP OFF", *off, "DEC:I2C:SDA CHAN1")
        st = r.s.query(f"{trig}:STAT?")
        r.set("TRIG:MODE I2C")
        e = r.error()
        r.check("I2C, refused with a channel off", st == "ONECHAN,CHAN1" and e.startswith("-221"), f"{st}; {e or 'no error'}")
        r.set("CHAN2:DISP ON", f"CHAN2:PROB {r.probe}", "CHAN2:COUP DC", "CHAN2:BWL OFF", f"CHAN2:SCAL {VDIV:g}", "CHAN2:OFFS 0")
        r.upload(i2c(), 2 * len(i2c()) * I2C_Q / 4)
        r.sleep(0.6)  # shown, so the levels it sets by itself are of this signal
        _, _, v = r.record(2)
        both = np.ptp(v) > 0.8 * AMP
        r.set("TRIG:MODE I2C", "TRIG:EDGE:SOUR CHAN1")
        mid = [float(r.s.query("TRIG:EDGE:LEV?"))]
        r.set(f"TRIG:EDGE:LEV {HI:g}", "TRIG:EDGE:SOUR CHAN2")
        mid.append(float(r.s.query("TRIG:EDGE:LEV?")))
        r.set(f"TRIG:EDGE:LEV {LO:g}")
        st = r.s.query(f"{trig}:STAT?")
        r.check("I2C, two channels", st == "OK,CHAN1", st)
        if both:
            r.check("  each level in its line's middle", max(map(abs, mid)) < 0.1, f"{mid[0]:+.2f} V, {mid[1]:+.2f} V")
            for what, kind in (("START", "STAR"), ("STOP", "STOP")):
                r.set(f"{trig}:TYPE {kind}")
                r.must(f"I2C, {what}", bus_at_0(what))
            r.set(f"{trig}:TYPE ADDR")
            r.must("I2C, any address", bus_at_0("ACK", 1))
            r.set(f"{trig}:PATT:ADDR 0", f"{trig}:DIR WRIT", f"{trig}:ACKN ACK")
            r.must("I2C, address 00 to write, acknowledged", bus_at_0("ACK", 1))
            r.set(data, f"{trig}:PATT:DATA 0")
            for n in range(1, I2C_BYTES):
                r.set(f"{trig}:BYTE {n}")
                r.must(f"I2C, data byte {n} of {I2C_BYTES - 1}", bus_at_0("ACK", n + 1))
            r.set(f"{trig}:PATT:DAT2 0", f"{trig}:BYTE 2")
            r.must("I2C, a byte and the next", bus_at_0("ACK", 4))
        else:
            print("     I2C's events need Gen Out on CH2 too, by a T piece: only a START tried")
            # CH2 open is 0 V: a level below makes SCL high, where SDA's fall is a START, one above makes it low
            r.must("I2C, a START with SCL high", bus_at_0("START"))
            r.set(f"TRIG:EDGE:LEV {HI:g}")
        # what isn't on this bus, and with SCL low nothing is
        never = (("a repeated START", f"{trig}:TYPE REST"), ("address 50", f"{trig}:TYPE ADDR", f"{trig}:PATT:ADDR 80"))
        never += (("a read", f"{trig}:TYPE ADDR", f"{trig}:DIR READ"), ("no acknowledge", f"{trig}:TYPE NACK"))
        never += (("byte 4 of 3", data, f"{trig}:BYTE 4"), ("a byte over 00", data, f"{trig}:PATT:DATA 0", f"{trig}:QUAL GRE"))
        for name, *cmds in never if both else (("a START with SCL low", off[0]), ("an address without SCL", f"{trig}:TYPE ADDR")):
            r.set(*off, *cmds)
            r.must_not(f"I2C, {name}")
    finally:
        r.set("TRIG:MODE EDGE", "TRIG:EDGE:SOUR CHAN2", *(f"{k} {v}" for k, v in was2), "TRIG:EDGE:SOUR CHAN1", "CHAN2:DISP OFF")
        r.set(*(f"{k} {v}" for k, v in was))
    left = [k for k, v in was if r.s.query(f"{k}?") != v]
    r.check("I2C, the settings given back", not left, ", ".join(left) or "all")


CHECKS = {
    f.__name__: f
    for f in (record, pulse, runt, window, slope, timeout, nth, holdoff, hires, peak, roll, ref)
    + (live, extremes, keep, persist, zoom, amplitude, trigger, view)
    + (dim, average, segments, wgen, serial)
} | {"i2c": i2c_trigger}


def run(s, names, sleep=time.sleep, clock=time.monotonic, hold=0.0, probe=1) -> int:
    if (s.query(":SYST:GATE:INFO?").split(",") + [""])[1] != "freehds":
        return say(STOP, "the scope runs stock's gateware, which has none of this: load ours first")
    r = Run(s, sleep, clock, probe)
    r.persist = s.query("DISP:CONT? PERSISTENCE")  # NAN where the image hasn't it
    if r.persist.startswith("1"):
        r.set("DISP:CONT PERSISTENCE,0")
    mode, out = s.query("ACQ:MODE?"), s.query("TRIG:OUTP?")
    r.set("ACQ:MODE RTIM", "TRIG:OUTP OFF")  # a segment's length isn't a record's, and the pulse takes Gen Out
    r.error()
    # what kept() can't: the host's table, and the two levels, whose commands swap with their order
    codes = s.query_ieee("SOUR:ARB:DATA?") if int(s.query("SOUR:ARB:POIN?")) else b""
    level = [float(s.query(f"TRIG:{k}?")) for k in ("EDGE:LEV", "LEV:LOW", "LEV:HIGH")]
    try:
        with s.kept(*KEYS) as was:
            try:
                for name in names:
                    r.base()
                    err = r.error()
                    if err:
                        r.check(name, False, f"a setting was refused: {err}")
                        continue
                    try:
                        CHECKS[name](r)
                    except Bad as e:
                        r.check(name, False, str(e))
                    if hold:
                        print(f"     {name}: left on the screen for {hold:g} s", flush=True)
                        sleep(hold)
                    err = r.error()
                    if err:
                        r.check(name, False, f"the scope reported {err}")
            finally:
                # kept() gives back TRIG:WHEN, which a runt refuses, and the trigger's source, which must be on
                r.set("OUTP OFF", "TRIG:MODE EDGE", "TRIG:EDGE:SLOP POS", "ACQ:TYPE NORM", "RUN")
                r.set(f"CHAN2:DISP {was['CHAN2:DISP']}")
                if codes:
                    s.link.drain()
                    s.link.write(f"SOUR:ARB:DATA #{len(str(len(codes)))}{len(codes)}".encode() + codes + b"\n", 2000)
    finally:
        first, low, high = level
        r.band(first, high if abs(first - low) < abs(first - high) else low)
        if r.persist.startswith("1"):
            r.set("DISP:CONT PERSISTENCE,1")
        r.set(f"TRIG:OUTP {out}", f"ACQ:MODE {mode}")
    n = len(r.verdicts)
    v = worst(*r.verdicts)
    return say(
        v,
        f"all {n} checks passed" if v == SAME else f"{sum(x != SAME for x in r.verdicts)} of {n} checks, marked above",
    )


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--only", nargs="+", choices=CHECKS, metavar="NAME", help="these checks alone")
    ap.add_argument("--hold", type=float, default=0.0, metavar="SECONDS", help="leave each group's last scene to look at")
    ap.add_argument("--probe", type=int, choices=(1, 10), default=1, help="the probe's switch (1)")
    a = ap.parse_args()
    import hds25s

    s = hds25s.HDS25S()
    try:
        return run(s, a.only or list(CHECKS), hold=a.hold, probe=a.probe)
    finally:
        s.close()


if __name__ == "__main__":
    sys.exit(main())
