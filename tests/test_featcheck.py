"""tools/featcheck.py on a modelled scope: its generator's wave sampled and triggered as the gateware does, and the same
with one feature broken at a time, so every check is seen to fail."""

import contextlib
import io
import sys
import types
import unittest
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools/host")]
import featcheck as fc  # noqa: E402
import hds25s  # noqa: E402

DEFAULTS = {
    "CHAN1:PROB": "10",
    "CHAN1:SCAL": "5",
    "CHAN2:SCAL": "1",
    "CHAN1:OFFS": "0",
    "CHAN1:COUP": "DC",
    "CHAN1:BWL": "0",
    "CHAN2:DISP": "1",
    "TIM:SCAL": "0.0002",
    "TIM:OFFS": "0",
    "ACQ:TYPE": "NORM",
    "ACQ:MDEP": "65536",
    "ACQ:ROLL": "1",
    "TRIG:COUP": "DC",
    "TRIG:EDGE:SOUR": "CHAN2",
    "TRIG:EDGE:SLOP": "POS",
    "TRIG:EDGE:NREJ": "1",
    "TRIG:WHEN": "LESS",
    "TRIG:MODE": "RUNT",
    "TRIG:TIME:LOW": "1e-6",
    "TRIG:TIME:UPP": "1e-5",
    "TRIG:NEDG:EDGE": "2",
    "TRIG:HOLD": "0",
    "TRIG:EDGE:LEV": "3",
    "TRIG:SWE": "AUTO",
    "WAV:SOUR": "CHAN1",
    "WAV:POIN": "0",
    "WAV:STAR": "1",
    "WAV:STOP": "8000",
    "SOUR:FUNC": "SIN",
    "SOUR:ARB:SRAT": "1024000",
    "SOUR:ARB:WAVE": "USER",
    "SOUR:FREQ": "1000",
    "SOUR:VOLT": "1",
    "SOUR:VOLT:OFFS": "0",
    "SOUR:PULS:DCYC": "50",
    "SOUR:RAMP:SYMM": "100",
    "OUTP:LOAD": "50",
    "OUTP": "0",
    "SYST:MODE": "SCOP",
    "ACQ:MODE": "RTIM",
    "ACQ:COUN": "8",
    "ACQ:SEGM:COUN": "25",
    "TRIG:OUTP": "OFF",
    "DEC:PROT": "I2C",
    "DEC:UART:BAUD": "9600",
    "DEC:UART:BITS": "7",
    "DEC:UART:PAR": "ODD",
    "DEC:UART:STOP": "2",
    "DEC:UART:POL": "INV",
    "DEC:UART:SOUR": "CHAN2",
    "TRIG:UART:TYPE": "RSTO",
    "TRIG:UART:QUAL": "LESS",
    "TRIG:UART:DATA": "17",
    "TRIG:UART:BURS": "4",
    "TRIG:UART:IDLE": "1.0000000e-03",
    "DEC:I2C:SDA": "CHAN2",
    "TRIG:I2C:TYPE": "DATA",
    "TRIG:I2C:DIR": "READ",
    "TRIG:I2C:QUAL": "NOT",
    "TRIG:I2C:BYTE": "7",
    "TRIG:I2C:ACKN": "NACK",
    "TRIG:I2C:PATT:ADDR": "80",
    "TRIG:I2C:PATT:DATA": "16",
    "TRIG:I2C:PATT:DAT2": "-1",
    "TRIG:I2C:PATT:ADDR:MASK": "112",
    "TRIG:I2C:PATT:DATA:MASK": "255",
    "TRIG:I2C:PATT:DAT2:MASK": "0",
    "CHAN2:PROB": "1",
    "CHAN2:OFFS": "0.5",
    "CHAN2:COUP": "AC",
    "CHAN2:BWL": "1",
}
I2C = "TRIG:I2C:"
RATES = {2e-7: 250e6, 1e-6: 250e6, 1e-5: 62.5e6, 2e-5: 25e6, 5e-5: 12.5e6, 1e-3: 5e5, 1e-2: 5e4, 2e-2: 2.5e4, 2e-4: 2.5e6}
# The whole memory's rates: (s/div, channels, Single), from docs/gateware-firmware.md's table
WHOLE = {
    (1e-6, 1, False): 250e6,
    (1e-6, 1, True): 250e6,
    (5e-6, 1, False): 250e6,
    (2e-5, 1, False): 62.5e6,
    (1e-4, 1, False): 125e6 / 7,
    (1e-5, 1, False): 125e6,
    (1e-5, 1, True): 250e6,
    (5e-5, 1, False): 125e6 / 4,
    (5e-5, 1, True): 125e6 / 2,
    (1e-3, 1, False): 125e6 / 62,
    (2e-3, 1, False): 125e6 / 123,
    (1e-3, 1, True): 125e6 / 31,
    (1e-3, 2, False): 125e6 / 123,
    (1e-3, 2, True): 125e6 / 62,
}
TOLD = (5e-6, 2e-5, 1e-4, 1e-3, 2e-3)  # s/div where the fake's captures follow by themselves


def crossings(t, v, level, hyst):
    """(rising, falling) as the gateware takes them: HYST past the level on one side first, then over the level."""
    out = []
    for x in (v - level, level - v):
        armed = np.maximum.accumulate(np.where(x < -hyst, np.arange(len(x)), -1))
        over = np.flatnonzero((x[1:] >= 0) & (x[:-1] < 0)) + 1
        first = np.unique(armed[over], return_index=True)[1]  # one for each time it was armed
        k = over[first[armed[over[first]] >= 0]]
        out.append(t[k - 1] + x[k - 1] / (x[k - 1] - x[k]) * (t[k] - t[k - 1]))
    return out


class Scope(hds25s.HDS25S):
    """Under our gateware, Gen Out on CH1. BROKEN names what doesn't work."""

    def __init__(self, broken="", noise=0.8, held=0, tee=False):
        self.tee, self.level2 = tee, 0.25  # Gen Out on CH2 too; its own trigger level
        self.forced, self.pauses = 0, 0
        self.k, self.second, self.codes = dict(DEFAULTS), -2.0, np.array([7, 4000])
        self.broken, self.noise, self.rng = broken, noise, np.random.default_rng(1)
        self.running, self.errors, self.sent, self.held, self.shown = True, [], [], held, 0
        self.scratch = 0
        self.refs, self.now, self.count, self.frozen = {}, 0.0, 0.0, None
        self.told, self.cache = 0, {}
        self.persist, self.band = False, None
        self.averaged, self.lag, self.segs, self.burst = 0.0, 22, [], []  # the firmware's TRG_GEN_DELAY; (time, table) a segment
        self.link = types.SimpleNamespace(write=self.block, drain=lambda: None)

    def block(self, data, _timeout):
        head, body = data.split(b" #", 1)
        assert head == b"SOUR:ARB:DATA"
        n = int(body[:1])
        self.codes = np.frombuffer(body[1 + n : -1], "<u2").copy()
        assert len(self.codes) * 2 == int(body[1 : 1 + n]) and self.codes.max() <= 4095 and 2 <= len(self.codes) <= 1024
        self.k["SOUR:ARB:WAVE"] = "USER"
        if self.running and self.k["ACQ:MODE"] == "SEGM" and self.k["TRIG:SWE"] != "SING":
            self.burst = self.fill(self.broken != "ring")

    # --- segments: a trigger each, 16.5 us apart or more ---

    def fill(self, anew=True):
        if not anew and self.burst:
            return self.burst
        per, up = self.period(), np.flatnonzero(np.diff(self.codes.astype(int), prepend=self.codes[-1]) > 0)
        ev, n = up * per / len(self.codes), int(self.k["ACQ:SEGM:COUN"])
        if not len(ev):
            return []
        k = np.arange(n + 1) + self.rng.integers(len(ev))
        k = np.delete(k, 5 if self.broken == "skips" else n) if n > 5 else k[:n]
        return [(i // len(ev) * per + ev[i % len(ev)], self.codes) for i in k]

    def stamp(self, i):
        at = self.segs[i - 1][0] - self.segs[0][0] + self.rng.normal(0, 5e-10) * (i > 1)
        return at + (8e-9 if self.broken == "stamp" and i == 4 else 0)

    def show(self, i):
        """Segment I as the stopped record."""
        at, codes = self.segs[i - 1]
        words = 256 if len(self.segs) > 123 else 2048
        rate = {256: 31.25e6, 2048: 250e6}[words]
        t = (np.arange(2 * words) - words - self.rng.uniform(0, 1)) / rate
        now, self.codes = self.codes, codes
        self.frozen = {"t": t, "c": self.samples(at + t + (3e-6 if self.broken == "place" else 0)), "tb": 1e-6}
        self.codes = now
        self.frozen |= {"joined": None, "last": None, "vdiv": float(self.k["CHAN1:SCAL"])}
        self.index = i

    def together(self):
        each, was = [], self.index
        for i in range(1, len(self.segs) + 1):
            self.show(i)
            each.append(self.columns())
        self.show(was)
        self.frozen["last"] = self.columns()
        each = np.array(each if self.broken != "alone" else each[:1])
        self.frozen["joined"] = np.column_stack([each[:, :, 0].max(0), each[:, :, 1].min(0)])

    # --- time, and the captures that go by in it ---

    def tick(self, seconds):
        self.now += seconds
        if self.running and self.k["ACQ:TYPE"] == "AVER":
            self.averaged += seconds * (2000 if self.broken == "slow" else 7650)
        if self.running and float(self.k["TIM:SCAL"]) in TOLD:
            self.count += seconds / self.cadence()
            for _ in range(3 if seconds > 45e-3 and (self.persist or self.broken == "always") else 0):  # frames
                self.leave(self.joined())

    def leave(self, shown):
        """Persistence's band: the furthest each column has been."""
        hi, lo = (shown if self.band is None else self.band).T
        self.band = np.column_stack([np.maximum(hi, shown[:, 0]), np.minimum(lo, shown[:, 1])])

    def cadence(self):
        """Seconds from one capture's trigger to the next: one a frame, or back to back, to a trigger's own period."""
        if self.broken == "once":
            return 15e-3
        at = self.follow(0.0, 50)
        return (at[-1] - at[0]) / 49 if len(at) else 1e9

    def follow(self, t, n):
        """The triggers of N captures from T on, each the first after the last one's record and a microsecond."""
        ev, per, (len_, rate) = self.events(), self.period(), self.taken()
        ev = ev[(ev >= 5 * per) & (ev < 6 * per)] - 5 * per
        at = []
        while len(ev) and len(at) < n:
            k = np.floor(t / per)
            i = np.searchsorted(ev, t - k * per)
            at.append(k * per + ev[i] if i < len(ev) else (k + 1) * per + ev[0])
            t = at[-1] + len_ / rate + 1e-6
        return np.array(at)

    # --- commands ---

    def write(self, cmd):
        self.sent.append(cmd)
        k, _, a = cmd.partition(" ")
        if k == "RUN":
            self.running, self.frozen = True, None
            if self.k["ACQ:MODE"] == "SEGM":
                self.burst = self.fill()
        elif k == "STOP":
            if self.running and self.k["ACQ:MODE"] == "SEGM":
                self.running, self.segs = False, self.burst
                self.show(len(self.segs))
            elif self.running:
                self.stop()
        elif k == "TRIG:FORC":
            self.forced += 1
        elif k == "ACQ:SEGM:IND":
            self.show(int(a))
        elif k == "ACQ:SEGM:ANAL":
            self.together()
        elif k == ":DEBug:FPGA":
            reg, _, v = a.partition(",")
            if int(reg) != fc.SCRATCH:
                raise AssertionError(f"{cmd}: the firmware writes its own back")
            self.scratch = int(v)
        elif cmd == "DISP:CONT CLEAR":
            self.band = self.band if self.broken == "clear" else None
            self.averaged = 0.0
        elif k == "DISP:CONT":
            self.persist, self.band = a == "PERSISTENCE,1", None
        elif k == "SING":
            self.k["TRIG:SWE"], self.running, self.frozen = "SING", True, None
            if self.k["ACQ:MODE"] == "SEGM":
                self.running, self.segs = False, self.fill()[: 7 if self.broken == "few" else None]
                self.show(len(self.segs))
            elif self.k["ACQ:TYPE"] == "AVER" and self.broken != "endless":
                self.running, self.averaged = False, float(self.k["ACQ:COUN"])
        elif k.startswith(":REF"):
            self.ref(int(k[4]), k[6:], a)
        elif k == "TRIG:POL":
            self.k["TRIG:EDGE:SLOP"] = a
        elif k == "TRIG:LEV:LOW":
            if float(self.k["TRIG:EDGE:LEV"]) >= self.second:
                self.second = float(a)
            else:
                self.k["TRIG:EDGE:LEV"] = a
        elif k == "TRIG:EDGE:LEV" and self.k["TRIG:EDGE:SOUR"] == "CHAN2" and self.k["TRIG:MODE"] == "I2C":
            self.level2 = float(a)
        elif k == "TRIG:MODE" and a == "I2C" and self.k["CHAN2:DISP"] == "0":
            if self.broken != "onechan":
                self.errors.append('-221,"Settings conflict"')
        elif k.startswith(I2C + "PATT") and "MASK" not in k:
            self.k[k], self.k[f"{k}:MASK"] = a, "0" if a == "-1" else "127" if k.endswith("ADDR") else "255"
        elif k == "TRIG:EDGE:LEV":
            top = 4 * float(self.k["CHAN1:SCAL"])
            self.k[k] = f"{min(max(float(a), -top), top):g}"
        elif k == "ACQ:MDEP":
            most = 65536 >> (self.k["CHAN2:DISP"] == "1")
            if int(a) > most:
                self.errors.append('-222,"Data out of range"')
            elif self.broken != "depth" or int(a) in (8000, most):
                self.k[k] = a if int(a) < most // 2 else "65536"  # what a running record holds: the whole memory
        elif (
            k == "TRIG:WHEN"
            and self.k["TRIG:MODE"] == "RUNT"
            and a != "ANY"
            or k == "TRIG:EDGE:SOUR"
            and a == "CHAN2"
            and self.k["CHAN2:DISP"] == "0"
        ):
            self.errors.append('-221,"Settings conflict"')
        elif k in self.k:
            if cmd == "TRIG:MODE I2C" and self.broken != "levels":
                self.k["TRIG:EDGE:LEV"], self.level2 = "0.02", -0.02
            self.k[k] = a if k in ("TRIG:OUTP", "TRIG:UART:BURS") else {"OFF": "0", "ON": "1", "FORC": "1"}.get(a, a)
            if k in ("TIM:SCAL", "TIM:OFFS", "CHAN1:SCAL", "CHAN1:OFFS"):
                self.band = None
                if self.frozen and self.broken != "stays":
                    self.frozen["joined"] = None
            if k == "TRIG:SWE" and self.broken == "sweep":
                self.running = True
            if k == "ACQ:ROLL":
                self.rolls = a == "FORC" and self.broken != "roll"
        else:
            self.errors.append('-113,"Undefined header"')

    def ref(self, n, what, a):
        if what == "SAVE":
            self.refs[n] = self.columns()
            self.held |= 1 << n - 1
            self.shown |= 1 << n - 1
        elif what == "CLE":
            self.held &= ~(1 << n - 1)
            self.shown &= ~(1 << n - 1)
        elif what == "DISP":
            self.shown = self.shown | 1 << n - 1 if a == "ON" else self.shown & ~(1 << n - 1)

    def query(self, cmd):
        k = cmd.split("?")[0]
        if cmd == "SYST:ERR?":
            return self.errors.pop(0) if self.errors else '0,"No error"'
        if cmd == ":SYST:GATE:INFO?":
            return f"C84015,{'stock' if self.broken == 'stock' else 'freehds'},0,851968,786432,160"
        self.tick(2e-3)
        if cmd == "DISP:CONT? PERSISTENCE":
            return '1,"Infinite"' if self.persist else '0,"Off"'
        if cmd == ":DEBug:FPGA? 25":
            return str(int(self.count) & 0xFFFF)
        if cmd == ":DEBug:FPGA? 15":
            return "31" if self.broken == "oldest" else "63" if self.broken == "older" else "2047" if self.broken == "noi2c" else "12287" if self.broken == "nocic" else "28671"
        if cmd == ":DEBug:FPGA? 24":
            return "264" if self.k["ACQ:TYPE"] == "HRES" and self.cic() else "8"
        if cmd == ":DEBug:FPGA? 41":
            return str(min(int(self.averaged), 65535))
        if cmd == ":DEBug:FPGA? 62":
            return str(self.lag)
        if cmd == ":WAV:SEGM:COUN?":
            return str(len(self.burst if self.running else self.segs))
        if cmd == ":WAV:SEGM:TTAG?":
            return f"{self.stamp(self.index):.12f}"
        if cmd == "ACQ:SEGM:IND?":
            return str(self.index)
        if k.startswith(":MEASure:CHANnel1:"):
            return self.measured(k[18:])
        if cmd == "TRIG:STAT?":
            one_shot = self.k["TRIG:SWE"] == "SING" and len(self.events()) and self.broken != "endless"
            return "STOP" if not self.running or one_shot else "TD" if len(self.events()) else "WAIT"
        if cmd == "TRIG:LEV:LOW?":
            return f"{min(float(self.k['TRIG:EDGE:LEV']), self.second):g}"
        if cmd == "TRIG:LEV:HIGH?":
            return f"{max(float(self.k['TRIG:EDGE:LEV']), self.second):g}"
        if cmd == "SOUR:ARB:POIN?":
            return str(len(self.codes))
        if cmd == ":REF:STAT?":
            return f"7,{self.held},{self.shown},2"
        if cmd == "WAV:PRE?":
            return self.capture()
        if cmd == "ACQ:MDEP?":
            return str(self.length())
        if cmd == I2C + "STAT?":
            return ("OK" if self.k["CHAN2:DISP"] == "1" else "ONECHAN") + "," + self.k["DEC:I2C:SDA"]
        if cmd == "TRIG:EDGE:LEV?" and self.k["TRIG:EDGE:SOUR"] == "CHAN2" and self.k["TRIG:MODE"] == "I2C":
            return f"{self.level2:g}"
        if cmd == "TRIG:UART:STAT?":
            old = 0 < self.forced <= self.pauses  # those records fell in the pause
            return "NOBAUD,0" if self.broken == "noauto" else f"OK,{self.baud() * (2 if old else 1):.0f}"
        return self.k[k]

    def baud(self):
        """The rate set, or with Auto the table's."""
        b = self.k["DEC:UART:BAUD"]
        return float(self.k["SOUR:ARB:SRAT"]) / 2 if b == "AUTO" else float(b)

    def frames(self, t, v, up, down):
        """The UART trigger's moments: a receiver on the wave (docs/gateware-registers.md "Serial triggers")."""
        get = {x: self.k[f"TRIG:UART:{x}"] for x in ("TYPE", "QUAL", "DATA", "BURS", "IDLE")}
        bit, par, odd = 1 / self.baud(), self.k["DEC:UART:PAR"] != "NONE", self.k["DEC:UART:PAR"] == "ODD"
        n, want, idle, late = 9 + par, int(get["DATA"]), float(get["IDLE"]), 0.0
        late += 0.3 * bit if self.broken == "late" else 0
        ev, now, end, good, count = [], 0.0, 0.0, 0, 0
        while True:
            i = np.searchsorted(down, now)
            if i == len(down) or down[i] + 13 * bit > t[-1]:
                return ev
            mid = down[i] + (np.arange(n + 1) + 0.5) * bit
            d = v[np.searchsorted(t, mid)] > 0
            quiet, value, stop = down[i] - end, int(np.sum(d[1:9] << np.arange(8))), bool(d[n])
            count = 1 if quiet > idle else count + 1
            good = 16 if quiet > 12 * bit or good >= 16 else good + 1 if stop else 0
            fits = {"EQU": value == want, "NOT": value != want, "GRE": value > want, "LESS": value < want}[get["QUAL"]]
            wrong = par and bool(np.sum(d[1:10]) % 2) != odd
            hit = {"RSTA": True, "RSTO": stop, "RDAT": stop and fits, "PAR": wrong, "FRAM": not stop}[get["TYPE"]]
            hit = hit or self.broken == "any"
            if get["BURS"] != "OFF" and self.broken != "burst":
                hit = hit and count == int(get["BURS"])
            if hit and good >= 16:
                ev.append(mid[0 if get["TYPE"] == "RSTA" else n] + late)
            now = end = mid[n]
            if not stop:  # the line must rise first
                k = np.searchsorted(up, end)
                now = end = up[k] if k < len(up) else t[-1]

    def bus(self, t, v):
        """The I2C trigger's moments, SDA on CH1 (docs/gateware-registers.md "Serial triggers"); an open CH2 is 0 V."""
        get = {x: self.k[I2C + x] for x in ("TYPE", "DIR", "QUAL", "BYTE", "ACKN", "PATT:ADDR", "PATT:DATA", "PATT:DAT2")}
        sda, scl = v > float(self.k["TRIG:EDGE:LEV"]), (v if self.tee else 0 * v) > self.level2
        if self.broken == "swapped":
            sda, scl = scl, sda
        d, c = np.diff(sda.astype(int)), np.diff(scl.astype(int))
        ev, bits, got = [], None, []  # got: the transaction's bytes

        def fits(x):
            want = int(get["PATT:DATA"])
            return want < 0 or {"EQU": x == want, "NOT": x != want, "GRE": x > want, "LESS": x < want}[get["QUAL"]]

        for i in np.flatnonzero((c > 0) | ((d != 0) & (c == 0) & scl[1:])):
            now = t[i + 1] + (0.4e-6 if self.broken == "early" else 0)
            if c[i] <= 0:  # SDA moves while SCL is high
                if self.broken == "any" or get["TYPE"] == ("STOP" if d[i] > 0 else "REST" if bits is not None else "STAR"):
                    ev.append(now)
                bits, got = None if d[i] > 0 else [], []
            elif bits is not None:
                bits.append(int(sda[i + 1]))
                if len(bits) < 9:
                    continue
                x, nack, bits = int("".join(map(str, bits[:8])), 2), bool(bits[8]), []
                got.append(x)
                ack = get["ACKN"] in ("ANY", "NACK" if nack else "ACK")
                n, second = len(got) - 1, int(get["PATT:DAT2"])
                if get["TYPE"] == "ADDR":
                    hit = n == 0 and int(get["PATT:ADDR"]) in (-1, x >> 1) and get["DIR"] in ("EITH", "READ" if x & 1 else "WRIT")
                elif get["TYPE"] == "DATA":
                    two = second >= 0
                    hit = n > two and fits(got[-1 - two]) and (not two or x == second)
                    hit = hit and get["BYTE"] in ("ANY", str(n - two)) or self.broken == "nth" and n > 0
                else:
                    hit, ack = get["TYPE"] == "NACK" and nack, True
                if hit and ack or self.broken == "any":
                    ev.append(now)
        return ev

    def measured(self, item):
        """Of the picture's captures; Amplitude of one, from the two levels it is at most."""
        c = self.joined() if self.broken != "last" else self.columns()
        v = np.concatenate([c[:, 0].max(keepdims=True), c[:, 1].min(keepdims=True)]) / 25 * float(self.k["CHAN1:SCAL"])
        got = {"MAXimum": v[0], "MINimum": v[1], "PKPK": v[0] - v[1], "VAMP": v[0] - v[1]}[item]
        if item == "VAMP" and self.broken != "amp":
            y = np.sort(self.wave(np.linspace(0, self.period(), 5000, endpoint=False)))
            flat = np.sum(np.abs(y - np.median(y[-600:])) < 1e-3) > 300  # else a sine or triangle: its peaks
            got = np.median(y[-600:] if flat else y[-10:]) - np.median(y[:600] if flat else y[:10])
        return f"{got:.4e}"

    # --- the generator, in volts ---

    def wave(self, t):
        f, func = float(self.k["SOUR:FREQ"]), self.k["SOUR:FUNC"]
        if func == "ARB":
            f = float(self.k["SOUR:ARB:SRAT"]) / len(self.codes)
        p = (t * f) % 1.0
        if func == "SIN":
            y = np.sin(2 * np.pi * p)
        elif func == "PULS":
            y = np.where(p < float(self.k["SOUR:PULS:DCYC"]) / 100, 1.0, -1.0)
        elif func == "RAMP":
            s = float(self.k["SOUR:RAMP:SYMM"]) / 100
            y = np.where(p < s, 2 * p / s - 1, 1 - 2 * (p - s) / (1 - s))
        else:
            y = self.codes[(p * len(self.codes)).astype(int)] / 2047.5 - 1
        return y * float(self.k["SOUR:VOLT"]) / 2 + float(self.k["SOUR:VOLT:OFFS"]) if self.k["OUTP"] == "1" else 0 * y

    def period(self):
        return (
            len(self.codes) / float(self.k["SOUR:ARB:SRAT"])
            if self.k["SOUR:FUNC"] == "ARB"
            else 1 / float(self.k["SOUR:FREQ"])
        )

    def events(self):
        """The trigger moments of 12 periods, by the kind set (docs/gateware-registers.md "Trigger kinds")."""
        now = (*self.k.values(), self.second, self.level2, self.lag, self.codes.tobytes())
        if self.cache.get("at") != now:
            self.cache = {"at": now, "events": self.find()}
        return self.cache["events"]

    def find(self):
        if self.broken == "never" or self.k["OUTP"] != "1":
            return np.array([])
        per = self.period()
        if self.k["TRIG:EDGE:SOUR"] == "WGEN":  # the cycle's rise: 171 ns before CH1 shows it, and the line's clocks
            return np.arange(1, 12) * per - 171e-9 + self.lag * 8e-9 * (self.broken != "line")
        n = 120000 if self.k["TRIG:COUP"] == "LFR" else 24000
        t = np.arange(n) * 12 * per / n
        v = self.wave(t)
        coup = self.k["TRIG:COUP"] if self.broken != "coupling" else "DC"
        if coup != "DC":  # the level is relative to the mean over n: the whole, or 4.1 us
            w = np.exp(-np.arange(0, 40e-6, t[1]) / 4.1e-6)
            v = v - (np.mean(v) if coup == "AC" else np.convolve(v, w / w.sum())[:n])
        lev, pos = float(self.k["TRIG:EDGE:LEV"]), self.k["TRIG:EDGE:SLOP"] == "POS"
        low, high = float(self.k["TRIG:TIME:LOW"]), float(self.k["TRIG:TIME:UPP"])
        reject = self.k["TRIG:EDGE:NREJ"] == "1" and self.broken != "nrej"
        hyst = (24 if reject else 12) * float(self.k["CHAN1:SCAL"]) / 25
        up, down = crossings(t, v, lev, hyst)
        kind = "EDGE" if self.broken == "kinds" else self.k["TRIG:MODE"]

        def fits(w):
            return {"GRE": w > low, "LESS": w < high, "INS": low < w < high, "OUTS": not low < w < high, "ANY": True}[
                self.k["TRIG:WHEN"]
            ]

        first, last = (up, down) if pos else (down, up)
        ev = []
        if kind == "I2C":
            ev = [per * 5] if self.broken == "open" else [] if self.broken == "dead" else self.bus(t, v)
        elif kind == "UART":
            low = self.k["DEC:UART:POL"] == "INV" and self.broken != "polarity"
            ev = self.frames(t, -(v - lev) if low else v - lev, *((down, up) if low else (up, down)))
        elif kind == "EDGE":
            ev = sorted([*up, *down]) if self.k["TRIG:EDGE:SLOP"] == "EITH" and self.broken != "either" else list(first)
        elif kind == "PULS":
            ev = [e for e in last if np.any(first < e) and fits(e - first[first < e][-1])]
        elif kind == "TIM":
            ev = [a + low for a in first if not np.any((last > a) & (last <= a + low)) and a + low < t[-1]]
        elif kind == "NEDG":
            c, prev = 0, None
            for e in first:
                c = 1 if prev is None or e - prev > low else c + 1
                prev = e
                if c == int(self.k["TRIG:NEDG:EDGE"]):
                    ev.append(e)
        else:
            lo, hi = sorted((lev, self.second))
            x, (a, b) = (v, (lo, hi)) if pos or kind == "WIND" else (-v, (-hi, -lo))
            aup, adown = crossings(t, x, a, hyst)
            bup, bdown = crossings(t, x, b, hyst)
            if kind == "RUNT":
                for e in adown:
                    if np.any(aup < e) and not np.any((bup > aup[aup < e][-1]) & (bup < e)):
                        ev.append(e)
            elif kind == "SLOP":
                ev = [e for e in bup if np.any(aup < e) and fits(e - aup[aup < e][-1])]
            else:
                ev = sorted([*aup, *bdown] if pos else [*adown, *bup])
        hold, kept = float(self.k["TRIG:HOLD"]) if self.broken != "holdoff" else 0, []
        for e in ev:
            if not kept or e - kept[-1] >= hold:
                kept.append(e)
        return np.array(kept)

    # --- records ---

    def fire(self):
        ev, per = self.events(), self.period()
        if not len(ev):
            return None
        ev = ev[(ev > 2 * per)]
        arm = self.rng.uniform(2 * per, 10 * per)
        at = ev[ev >= arm][0] if np.any(ev >= arm) else ev[-1]
        return at + (self.rng.integers(4) * 8e-9 if self.broken == "jitter" else 0)

    def cic(self):
        return self.scratch != fc.HRES_MEAN and self.broken not in ("meanonly", "nocic")

    def summed(self, t):
        """High resolution: the wave through CIC2, centred on a value's first sample, or its window's mean."""
        step, n = t[1] - t[0], 50
        cic = self.cic() and self.broken != "weak"
        j = np.arange(1 - n, n) if cic else np.arange(n) + 0.5
        w = (n - np.abs(j)) / n**2 if cic else np.full(n, 1 / n)
        late = 0.5 if self.broken == "late" else 0
        return sum(b * self.wave(t + (a / n + late) * step) for a, b in zip(j, w))

    def samples(self, t, ch=1):
        vdiv = float(self.k["CHAN1:SCAL"])
        n = self.noise * (0.3 if self.k["ACQ:TYPE"] == "HRES" and self.broken != "hires" else 1)
        v = 0 * t if ch != 1 and not self.tee else self.wave(t) if self.k["ACQ:TYPE"] != "HRES" else self.summed(t)
        if self.k["ACQ:TYPE"] == "AVER":
            n /= {"2": 2**0.5, "32": 5.4}[self.k["ACQ:COUN"]] if self.broken != "noisy" else 1
            if self.broken == "smear":  # laid on its trigger three samples out, either way
                v = np.mean([self.wave(t + x) for x in (-24e-9, -12e-9, 0, 12e-9, 24e-9)], axis=0)
        return np.clip(np.round(v / vdiv * 25 + self.rng.normal(0, n, len(t))), -110, 110)

    def length(self):
        n = int(self.k["ACQ:MDEP"])
        if self.k["ACQ:TYPE"] in ("HRES", "AVER"):
            return min(n, 8000)
        return n >> ((self.k["CHAN2:DISP"] == "1") + (self.k["TRIG:SWE"] != "SING")) if n == 65536 else n

    def taken(self):
        """(samples, rate) of a running record, one channel."""
        n, tb = int(self.k["ACQ:MDEP"]), float(self.k["TIM:SCAL"])
        return (32768, WHOLE[tb, 1, False]) if n == 65536 else (n, RATES[tb])

    def stop(self):
        """The last capture's record, and the picture with every capture of its frame."""
        self.running = False
        n, tb = int(self.k["ACQ:MDEP"]), float(self.k["TIM:SCAL"])
        if self.k["CHAN2:DISP"] == "1" or self.k["ACQ:TYPE"] != "NORM" or not len(self.events()):
            return
        joined = self.joined()
        n, rate = self.taken()
        at, x0 = self.fire(), -(n / 2 + self.rng.uniform(0, 1)) / rate
        t = x0 + np.arange(n) / rate
        last = self.drawn(np.array([at]), tb)
        self.frozen = {"t": t, "c": self.samples(at + t), "tb": tb, "joined": joined, "last": last}
        self.frozen["vdiv"] = float(self.k["CHAN1:SCAL"])
        if self.broken == "kept":
            self.frozen["joined"] = None

    def capture(self):
        if self.frozen:
            f = self.frozen
            self.raw, rate = f["c"][: int(self.k["WAV:STOP"])], (len(f["t"]) - 1) / np.ptp(f["t"])
            return f"0,0,{len(f['t'])},1,{1 / rate:.9e},{f['t'][0]:.9e},0,{f['vdiv'] * 3 / 80:.9e},0,128"
        n, two, tb = int(self.k["ACQ:MDEP"]), self.k["CHAN2:DISP"] == "1", float(self.k["TIM:SCAL"])
        rate = RATES.get(tb, 0) / (2 if two and tb < 5e-6 else 1)
        if n == 65536:
            single = self.k["TRIG:SWE"] == "SING"
            n = 65536 >> (two + (not single))
            if self.broken != "whole":
                rate = WHOLE[tb, two + 1, single]
        if self.k["ACQ:TYPE"] == "HRES" and self.broken != "short":
            n = self.length()
            rate = 125e6 / -(-16 * tb * 125e6 // n)
        at = self.fire()
        if at is None:
            self.errors.append('-230,"Data corrupt or stale"')
            return "NAN"
        if getattr(self, "rolls", False):
            at, x0 = self.rng.uniform(0, 1), 0.0
            t = at + np.arange(n) / rate
        else:
            x0 = -(n / 2 + self.rng.uniform(0, 1)) / rate
            self.told = round(-x0 * rate)
            t = at + x0 + np.arange(n) / rate
        if self.broken == "gap":
            t[n // 3 :] += 1 / rate
        ch = int(self.k["WAV:SOUR"][-1])
        if self.k["ACQ:TYPE"] == "PEAK" and self.broken != "peak":
            fine = self.samples((t[::2, None] + np.arange(80) / 40 / rate).ravel()).reshape(-1, 80)
            c = np.column_stack([fine.max(1), fine.min(1)]).ravel()
        else:
            c = self.samples(t, ch)
        self.raw = c[: int(self.k["WAV:STOP"])]
        yinc = float(self.k["CHAN1:SCAL"]) * 3 / 80
        return f"0,0,{n},1,{1 / rate:.9e},{x0:.9e},0,{yinc:.9e},0,128"

    def place(self, c):
        """Counts from the screen's centre at the V/div and position set."""
        return c + round(float(self.k["CHAN1:OFFS"]) / float(self.k["CHAN1:SCAL"]) * 25)

    def columns(self):
        """The last capture's 300 columns, (high, low) counts; a stopped record's as it was taken."""
        tb = float(self.k["TIM:SCAL"])
        if self.frozen:
            f = self.frozen
            tb = f["tb"] if self.broken == "view" else tb
            x = (np.arange(301) - 150) * tb / 25 + float(self.k["TIM:OFFS"])
            i = np.clip(np.searchsorted(f["t"], x), 0, len(f["t"]) - 1)
            return np.array([(f["c"][a : b + 1].max(), f["c"][a : b + 1].min()) for a, b in zip(i, i[1:])])
        at = self.rng.uniform(0, 1) if getattr(self, "rolls", False) else self.fire()
        if at is None:
            return np.zeros((300, 2))
        return self.drawn(np.array([at]), tb)

    def drawn(self, at, tb):
        """The captures at AT joined, (high, low) a column."""
        m = min(4, int(np.ceil(tb / 25 / 0.2e-6)))  # looked at M times a column
        t = (np.arange(301)[:, None] - 150 + np.arange(m) / m) * tb / 25
        c = self.place(self.samples((at[:, None, None] + t).ravel()).reshape(len(at), 301, m))
        c = np.stack([c.max(axis=(0, 2)), c.min(axis=(0, 2))], axis=1)
        return np.column_stack([np.maximum(c[1:, 0], c[:-1, 0]), np.minimum(c[1:, 1], c[:-1, 1])])

    def joined(self):
        """What the screen shows: the captures of a frame, 15 ms, or a stopped picture."""
        tb, f = float(self.k["TIM:SCAL"]), self.frozen
        if f:
            if f["joined"] is not None:
                return f["joined"]
            scale = 1 if self.broken == "vdiv" else f["vdiv"] / float(self.k["CHAN1:SCAL"])
            return self.place(self.columns() * scale)
        if self.broken == "once" or tb not in TOLD or getattr(self, "rolls", False) or not len(self.events()):
            return self.columns()
        at = self.follow(self.rng.uniform(0, self.period()), max(1, int(15e-3 / self.cadence())))
        return self.drawn(at, tb)

    def view(self, buckets):
        """WAV:VIEW?: the columns, or STAR..STOP in buckets where the window lies on the screen."""
        cols = self.columns()[:, ::-1]
        col, off, vdiv = float(self.k["TIM:SCAL"]) / 25, float(self.k["TIM:OFFS"]), float(self.k["CHAN1:SCAL"])
        (n, rate), vdiv = (self.taken() if not self.frozen else (0, 0)), self.frozen["vdiv"] if self.frozen else vdiv
        x0 = -self.told / rate if n else self.frozen["t"][0]
        n, rate = (n, rate) if n else (len(self.frozen["t"]), (len(self.frozen["t"]) - 1) / np.ptp(self.frozen["t"]))
        first, end = int(self.k["WAV:STAR"]) - 1, min(int(self.k["WAV:STOP"]), n)
        stride = -(-(end - first) // buckets)
        x = x0 + np.arange(first, end, stride) / rate
        if x[0] < off - 150 * col or x0 + (end - 1) / rate >= off + 150 * col or self.broken == "window":
            xinc, xorig = col, off - 150 * col
        else:
            a = np.floor((x - off) / col + 150).astype(int)
            b = np.minimum(np.floor((x + (stride - 1) / rate - off) / col + 150).astype(int), 299)
            cols = np.array([(cols[i : j + 1, 0].min(), cols[i : j + 1, 1].max()) for i, j in zip(a, b)])
            xinc, xorig = stride / rate, x[0]
        head = f"3,1\nCHAN1,0,1,{len(cols)},1,{xinc:.9e},{xorig:.9e},0,{vdiv * 3 / 80:.9e},0,128\n"
        return head.encode() + (np.round(cols * 16 / 15) + 128).astype(np.uint8).tobytes()

    def query_ieee(self, cmd, timeout_ms=None):
        self.tick(5e-3)
        if cmd == "WAV:DATA?":
            return (np.round(self.raw * 16 / 15) + 128).astype(np.uint8).tobytes()
        if cmd == "SOUR:ARB:DATA?":
            return self.codes.astype("<u2").tobytes()
        if cmd.startswith(":REF"):
            return self.refs[int(cmd[4])].astype(np.int8).tobytes()
        if cmd.startswith("WAV:VIEW? "):
            if self.broken == "reads" and float(self.k["TIM:SCAL"]) > 5e-4:
                self.now += 0.1  # none is taken meanwhile
            return self.view(int(cmd[10:]))
        assert cmd == "DISP:DATA?"
        px = np.zeros((240, 320), np.uint8)
        shown = self.joined()
        f = self.frozen
        last = self.columns() if not f else shown if f["joined"] is None else f["last"]
        lines = [(shown, fc.INK if self.broken in ("oldest", "bright") else 9), (last, fc.INK)]
        if self.persist or self.broken == "always":
            self.leave(shown)
            if self.broken != "persist":
                lines.insert(0, (self.band, 9))
        if self.broken != "ref":
            lines += [(self.refs[n], 5) for n in self.refs if self.shown >> n - 1 & 1]
        for cols, colour in lines:
            for x, (hi, lo) in enumerate(cols.astype(int)):
                px[max(119 - hi, 0) : max(120 - lo, 0), 12 + x] = colour
        return b"BM" + bytes(8) + (118).to_bytes(4, "little") + bytes(104) + (px[:, ::2] << 4 | px[:, 1::2]).tobytes()


def run(scope, *names, probe=1):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        v = fc.run(scope, names or list(fc.CHECKS), sleep=scope.tick, clock=lambda: scope.now, probe=probe)
    return v, out.getvalue()


class FeatCheck(unittest.TestCase):
    def test_all_pass_and_settings_return(self):
        s = Scope(held=0b0101)
        s.shown = 0b0100
        v, out = run(s)
        self.assertEqual(v, fc.SAME, out)
        self.assertEqual({k: s.k[k] for k in DEFAULTS if not hds25s._same(s.k[k], DEFAULTS[k])}, {})
        self.assertEqual((s.second, s.held, s.shown), (-2.0, 0b0101, 0b0100))
        self.assertEqual(list(s.codes), [7, 4000])
        self.assertEqual(s.errors, [])
        outp = [c for c in s.sent if c.startswith("OUTP ")]
        self.assertEqual((outp[-1], s.scratch), ("OUTP OFF", 0))

    def test_whole_memory_returns(self):
        """From high resolution or two channels, where a running record of it is as long as a shorter length set."""
        cases = (("HRES", "0", "65536"), ("HRES", "1", "65536"), ("NORM", "1", "65536"), ("NORM", "0", "16384"))
        for kind, two, depth in cases:
            for running in (True, False):
                with self.subTest(kind=kind, two=two, depth=depth, running=running):
                    s = Scope()
                    s.k |= {"ACQ:TYPE": kind, "CHAN2:DISP": two, "ACQ:MDEP": depth, "TRIG:EDGE:SOUR": "CHAN1"}
                    s.running = running
                    v, out = run(s, "hires")
                    self.assertEqual((v, s.running), (fc.SAME, running), out)
                    self.assertEqual([s.k[k] for k in ("ACQ:TYPE", "CHAN2:DISP", "ACQ:MDEP")], [kind, two, depth])
                    self.assertEqual(s.errors, [])

    def test_one_brightness(self):
        """An image without the two levels draws every capture bright: nothing asks for a dim one."""
        v, out = run(Scope("oldest"), "live", "keep", "persist")
        self.assertEqual(v, fc.SAME, out)
        self.assertNotIn("bright", out)

    def test_stock_is_refused(self):
        s = Scope("stock")
        self.assertEqual(run(s)[0], fc.STOP)
        self.assertEqual(s.sent, [])

    def test_each_check_fails(self):
        kinds = ("pulse", "runt", "window", "slope", "timeout", "nth")
        for broken, names in (
            ("depth", ("record",)),
            ("whole", ("record",)),
            ("gap", ("record",)),
            ("kinds", kinds),
            ("never", (*kinds, "holdoff", "record")),
            ("holdoff", ("holdoff",)),
            *((x, ("hires",)) for x in ("hires", "meanonly", "weak", "late")),
            ("peak", ("peak",)),
            ("roll", ("roll",)),
            ("ref", ("ref",)),
            ("once", ("live", "extremes", "keep")),
            ("last", ("extremes",)),
            ("bright", ("dim",)),
            ("kept", ("keep",)),
            ("stays", ("keep", "zoom")),
            ("persist", ("persist",)),
            ("clear", ("persist",)),
            ("always", ("persist",)),
            ("view", ("zoom",)),
            ("vdiv", ("zoom",)),
            ("sweep", ("zoom",)),
            ("amp", ("amplitude",)),
            ("either", ("trigger",)),
            ("nrej", ("trigger",)),
            ("coupling", ("trigger",)),
            ("window", ("view",)),
            ("reads", ("view",)),
            ("once", ("dim",)),
            ("noisy", ("average",)),
            ("smear", ("average",)),
            ("slow", ("average",)),
            ("endless", ("average",)),
            *((x, ("segments",)) for x in ("stamp", "skips", "few", "place", "alone", "ring")),
            *((x, ("wgen",)) for x in ("jitter", "line", "never")),
            *((x, ("serial",)) for x in ("any", "burst", "late", "polarity", "noauto", "kinds", "never")),
            *((x, ("i2c",)) for x in ("any", "swapped", "early", "nth", "levels", "onechan", "kinds", "never")),
        ):
            for name in names:
                with self.subTest(broken=broken, check=name):
                    v, out = run(Scope(broken, tee=name == "i2c"), name)
                    self.assertEqual(v, fc.STOP, out)
                    self.assertIn("FAIL", out)

    def test_an_image_without(self):
        v, out = run(Scope("older"), "average", "wgen", "serial", "i2c")
        self.assertEqual(v, fc.ASK, out)
        self.assertEqual(out.count("has none"), 4)
        v, out = run(Scope("noi2c"), "serial", "i2c")
        self.assertEqual((v, out.count("has none")), (fc.ASK, 1), out)
        self.assertEqual(run(Scope("oldest"), "segments", "dim")[0], fc.ASK)
        v, out = run(Scope("nocic"), "hires")
        self.assertEqual((v, out.count("has none")), (fc.ASK, 1), out)

    def test_generator_delay(self):
        """The firmware's delay is judged, never written: 171 ns of way in clocks of 8."""
        for lag, right in ((22, True), (21, True), (0, False), (18, False), (24, False), (63, False)):
            with self.subTest(lag=lag):
                s = Scope()
                s.lag = lag
                v, out = run(s, "wgen")
                self.assertEqual(v, fc.SAME if right else fc.STOP, out)
                self.assertEqual("TRG_GEN_DELAY = 21" in out, not right, out)
                self.assertIn(f"the firmware's {lag} clocks", out)
                self.assertEqual(s.k["TRIG:EDGE:SOUR"], DEFAULTS["TRIG:EDGE:SOUR"])

        s = Scope()
        s.lag = 19
        v, out = run(s, "wgen", probe=10)
        self.assertEqual((v, "1X probe only" in out, "CHAN1:PROB 10" in s.sent), (fc.ASK, True, True), out)

    def test_forced_records_in_the_pause(self):
        for pauses, want in ((2, fc.SAME), (9, fc.STOP)):
            s = Scope()
            s.pauses = pauses
            v, out = run(s, "serial")
            self.assertEqual((v, s.forced), (want, min(pauses + 1, 6)), out)

    def test_i2c_without_the_second_cable(self):
        """Refusals and what must not trigger, with CH2 open; the settings as they were either way."""
        for tee, broken, want in ((True, "", fc.SAME), (False, "", fc.SAME), (False, "open", fc.STOP), (False, "dead", fc.STOP), (False, "onechan", fc.STOP)):
            with self.subTest(tee=tee, broken=broken):
                s = Scope(broken, tee=tee)
                v, out = run(s, "i2c")
                self.assertEqual((v, "only a START tried" in out), (want, not tee), out)
                self.assertEqual({k: s.k[k] for k in DEFAULTS if not hds25s._same(s.k[k], DEFAULTS[k])}, {})

    def test_segments_return(self):
        """Segments and trigger out that were on are out of the way meanwhile, and on again."""
        s = Scope()
        s.k |= {"ACQ:MODE": "SEGM", "TRIG:OUTP": "COMP"}
        v, out = run(s, "pulse")
        self.assertEqual((v, s.k["ACQ:MODE"], s.k["TRIG:OUTP"]), (fc.SAME, "SEGM", "COMP"), out)

    def test_cannot_judge(self):
        self.assertEqual(run(Scope(noise=0.1), "average")[0], fc.ASK)
        self.assertEqual(run(Scope(noise=0.1), "hires")[0], fc.ASK)
        self.assertEqual(run(Scope(held=0b1111), "ref")[0], fc.ASK)

    def test_hold_leaves_the_pulses(self):
        s, scene = Scope(), []
        tick = lambda t: (scene.append((s.k["OUTP"], list(s.codes) == list(fc.RARE))) if t == 60 else None, s.tick(t))  # noqa: E731
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(fc.run(s, ["live"], sleep=tick, clock=lambda: s.now, hold=60), fc.SAME)
        self.assertEqual((scene, s.k["OUTP"]), ([("1", True)], "0"))

    def test_persistence_returns(self):
        """One that was on is asked about, out of the way meanwhile, and on again after, whatever happens."""
        s = Scope()
        s.persist = True
        v, out = run(s, "extremes", "persist")
        self.assertEqual((v, s.persist), (fc.ASK, True), out)
        self.assertNotIn("FAIL", out)
        s.record = lambda *_: (_ for _ in ()).throw(hds25s.HDS25SError("gone"))
        with self.assertRaises(hds25s.HDS25SError):
            run(s, "keep")
        self.assertTrue(s.persist)

    def test_output_off_when_the_link_fails(self):
        s = Scope()
        s.record = lambda *_: (_ for _ in ()).throw(hds25s.HDS25SError("gone"))
        with self.assertRaises(hds25s.HDS25SError):
            run(s, "pulse")
        self.assertEqual(s.k["OUTP"], "0")
        self.assertEqual(s.k["TRIG:MODE"], "RUNT")

    def test_judges(self):
        """Each wrong picture at t = 0 is refused."""
        t = np.arange(-4000, 4000) * 4e-8
        sq = np.where((t * 1e4) % 1 < 0.2, 1.0, -1.0)
        at = lambda shift: np.where(((t + shift) * 1e4) % 1 < 0.2, 1.0, -1.0)  # noqa: E731
        self.assertEqual(fc.pulse_at_0(True, 20e-6)(t, at(20e-6)), "")
        self.assertIn("no falling", fc.pulse_at_0(True, 20e-6)(t, sq))
        self.assertIn("wide", fc.pulse_at_0(True, 30e-6)(t, at(20e-6)))
        self.assertIn("no runt", fc.runt_at_0(True)(t, at(20e-6)))
        self.assertIn("not at a level", fc.band_at_0(True, set())(t, np.sin(2 * np.pi * 1e4 * t)))
        self.assertIn("low for", fc.quiet_at_0(30e-6)(t, at(60e-6)))
        self.assertEqual(fc.quiet_at_0(30e-6)(t, at(50e-6)), "")


if __name__ == "__main__":
    unittest.main()
