"""tools/host/adctiming.py against a modelled scope: the library's own link and give-back, an ADC whose bits change at a
place of its own, seen through the firmware's offset and gain."""
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "host"))
import adctiming as at  # noqa: E402
import hds25s  # noqa: E402

usb = hds25s.usb
START = {"SYST:MODE": "SCOP", "TRIG:STAT": "AUTO", "CHAN1:SCAL": "0.05", "CHAN1:COUP": "AC", "CHAN1:BWL": "1", "CHAN1:PROB": "1",
         "CHAN2:SCAL": "20", "CHAN2:COUP": "GND", "CHAN2:BWL": "0", "CHAN2:PROB": "10", "CHAN2:DISP": "1", "TIM:SCAL": "0.0002",
         "TIM:OFFS": "0.0001", "ACQ:MODE": "SEGM", "ACQ:TYPE": "HRES", "TRIG:EDGE:SOUR": "CHAN2", "TRIG:HOLD": "0.001",
         "TRIG:EDGE:LEV": "1.5", "TRIG:SWE": "NORM", "WAV:SOUR": "CHAN2", "WAV:POIN": "500", "WAV:STAR": "10", "WAV:STOP": "7000"}
A, B, IA, IB = "A", "B", "IA", "IB"     # the halves: with two channels, and interleaved


def change(middle, width, bits=0xFF, only=None):
    """A half's data changes about phase middle: at the phases within width / 2, a sample may still have the last one's
    bits. only: just for this step of codes."""
    return middle, width, bits, only


class Scope:
    """A link to a scope with FreeHDS's image."""
    binary = True

    def __init__(self, adc=None, die=None, how=None, model="HDS242S", gateware="freehds", noise=0.5, hum=0.0, features=0x0FFF,
                 ours=3, trim=(944, 961, 944, 950), dnl=0.0, drift=0.0, tau=0.0, wander=0.0, flips=0.0, **over):
        self.v = START | over
        self.ours = self.phase = ours
        self.adc = {k: [change(35 + (k == B), 6)] for k in (A, B, IA, IB)} | (adc or {})
        self.die, self.how, self.model, self.gateware, self.noise, self.hum = die, how, model, gateware, noise, hum
        self.features, self.held, self.own, self.pos = features, set(), {1: 15000, 2: 15900}, {1: 15000, 2: 15900}
        self.lines, self.out, self.dead, self.seq, self.fresh, self.last = [], [], False, 7, False, None
        self.none, self.reads = None, 0     # none: the reads of a record answered NAN, by their number
        self.trim, self.drift, self.tau, self.flips = dict(zip((A, B, IA, IB), trim)), drift, tau, flips
        self.tail = {}      # by half: (part of the samples, how far off) at every phase, near a step of code 0 or 64
        self.wander, self.off = wander, {1: 0.0, 2: 0.0}
        self.now, self.at, self.seen, self.records = 0.0, 0.0, dict(self.pos), 65530
        width = np.clip(np.random.default_rng(9).normal(1, dnl, 256), 0.05, 2)      # each code's, -128 first
        self.edges = np.cumsum(width / width.mean()) - 128.5     # where each code ends
        self.rng, self.scales, self.stuck_early = np.random.default_rng(4), [], 0

    def ilv(self):
        return self.v["CHAN2:DISP"] in ("0", "OFF") and float(self.v["TIM:SCAL"]) <= 2e-6

    def half(self, name, x):
        """Codes of the input x (in codes), some bits of the sample before in them."""
        if name in self.tail and min(abs(np.median(x) + 0.5), abs(np.median(x) - 63.5)) < 1.5:
            part, far = self.tail[name]
            x = x + np.where(self.rng.random(len(x)) < part, self.rng.choice([-far, far], len(x)), 0)
        code = np.clip(np.searchsorted(self.edges, x) - 128, -128, 127).astype(int)
        for middle, width, bits, only in self.adc[name]:
            off = abs((self.phase - middle + 32) % 64 - 32)
            if off > width / 2:
                continue
            late = self.rng.random(len(code)) < 0.03 + 0.4 * (1 - 2 * off / (width + 1))
            late[0] = False
            if only is not None:
                late[1:] &= (code[1:] == only) & (code[:-1] == only - 1)
            was, mask = np.roll(code, 1) & 0xFF, self.rng.integers(0, 256, len(code)) & bits
            mix = (code & 0xFF & ~mask) | (was & mask)
            code = np.where(late, (mix ^ 0x80) - 0x80, code)
        return code

    def input(self, ch, n):
        """n samples of the input, in codes: the position follows its DAC with the time constant tau, and the level wanders
        with time and from one setting to the next. With flips, the step at code 0 is as measured on an HDS242S: above it
        every sample 0, just below about half of them -1, but all 0 in one record of so many."""
        for c in (1, 2):
            gap = self.seen[c] - self.pos[c]
            self.seen[c] = self.pos[c] + (gap * np.exp((self.at - self.now) / self.tau) if self.tau else 0.0)
        self.at = self.now
        level = -(self.seen[ch] - 15000 - 37 * ch) / 37 + self.hum * self.rng.uniform(-1, 1) + self.drift * self.now + self.off[ch]
        edge = self.edges[127]
        if self.flips and abs(level - edge) < 0.35:
            if level > edge or self.rng.random() < self.flips:
                return np.full(n, edge + 0.4)
            level = edge
        return level + self.rng.normal(0, self.noise, n)

    def live(self):
        """ADC_LIVE: half B's code of the moment, half A's below it."""
        if self.ilv():
            x = self.input(1, 2)
            a, b = self.half(IA, x)[1], self.half(IB, x + 2.3)[1]
        else:
            a, b = self.half(A, self.input(1, 2))[1], self.half(B, self.input(2, 2))[1]
        return int(b & 0xFF) << 8 | int(a & 0xFF)

    def record(self, ch):
        n = int(float(self.v["WAV:STOP"]))
        x = self.input(ch, n)
        show = lambda c, off, trim: np.clip((c + off) * trim >> 10, -128, 127)  # noqa: E731
        if self.ilv():
            y = np.empty(n, int)
            y[0::2], y[1::2] = show(self.half(IA, x[0::2]), 0, self.trim[IA]), show(self.half(IB, x[1::2] + 2.3), -3, self.trim[IB])
        else:
            y = show(self.half(A if ch == 1 else B, x), 0, self.trim[A if ch == 1 else B])
        return (np.round(y * 16 / 15) + 128).astype(np.uint8).tobytes()

    def ask(self, k, a):
        if k == "*IDN?":
            return f"FreeHDS,{self.model},SECRET123,0.25.0"
        if k == ":SYST:GATE:INFO?":
            return f"C84015,{self.gateware},0,1,2,3"
        if k == ":SYST:ERR?":
            return '0,"No error"'
        if k == ":DEBug:FPGA?" and int(a) == 0x52:
            return str(self.live())
        if k == ":DEBug:FPGA?":
            return str({0: 0x4648, 4: 0x4453, 5: 1, 0x49: 1, 0x0F: self.features, 7: 0xAB, 6: 0xCD, 0x50: 0x23 if self.ilv() else 9,
                        0x64: self.trim[IA if self.ilv() else A], 0x65: self.trim[IB if self.ilv() else B], 0x19: self.records,
                        0x66: 0xFD00 if self.ilv() else 0}[int(a)])
        if k == ":DEBug:ADC:PHAS?":
            return f"{self.phase},0,{int('phase' in self.held)}"
        if k == ":DEBug:ADC:POS?":
            return f"{self.pos[int(a)]},{self.own[int(a)]},{int(int(a) in self.held)}"
        if k == "WAV:SEQ?":
            self.seq += 1
            if self.fresh or not self.last:
                self.last, self.fresh = {ch: self.record(ch) for ch in (1, 2)}, False
            return str(self.seq)
        if k == "WAV:DATA?":
            self.reads += 1
            if self.none and self.none(self.reads):
                return "NAN"
            d = self.last[int(self.v["WAV:SOUR"][-1])]
            return b"#" + f"{len(str(len(d)))}{len(d)}".encode() + d + b"\n"
        return "32768" if k == "ACQ:MDEP?" else self.v[k[:-1]]

    def put(self, k, a):
        if k in ("RUN", "STOP"):
            self.v["TRIG:STAT"] = "AUTO" if k == "RUN" else "STOP"
        elif k == ":DEBug:ADC:END":
            self.phase, self.pos, self.held = self.ours, dict(self.own), set()
        elif k == ":DEBug:ADC:PHAS":
            self.phase = int(a)
            self.held.add("phase")
        elif k == ":DEBug:ADC:POS":
            ch, v = map(int, a.split(","))
            self.pos[ch] = v
            self.off[ch] = self.rng.normal(0, self.wander)
            self.held.add(ch)
        elif k == "TFOR":
            self.stuck_early += 1
            self.fresh = self.stuck_early % 50 != 0     # now and then it comes too early: the old record again
            self.records = (self.records + self.fresh) & 0xFFFF
        elif k == "TRIG:EDGE:SOUR" and a == "CHAN2" and self.v["CHAN2:DISP"] in ("0", "OFF"):
            pass
        elif k.endswith("SCAL") and k != "TIM:SCAL" and self.v["TRIG:STAT"] == "STOP":
            pass
        elif k in self.v:
            self.v[k] = {"ON": "1", "OFF": "0"}.get(a, a)
            if k == "CHAN2:DISP" and self.v[k] == "0":
                self.v["TRIG:EDGE:SOUR"] = "CHAN1"
            if k.endswith("SCAL"):
                self.scales.append((k, float(a)))
        elif k != "*CLS":
            raise AssertionError(f"not expected: {k} {a}")

    def write(self, data, timeout_ms, response=True):
        line = data.decode().strip()
        self.lines.append(line)
        self.now += 0.003
        if self.die and len(self.lines) >= self.die[0] and line.startswith(self.die[1]):
            self.die = None
            if self.how is KeyboardInterrupt:
                raise KeyboardInterrupt
            self.dead = True
        if self.dead:
            raise usb.core.USBError("No such device")
        k, _, a = line.partition(" ")
        if k.endswith("?"):
            r = self.ask(k, a)
            self.out.append(r if isinstance(r, bytes) else r.encode() + b"\n")
        else:
            self.put(k, a)

    def reply(self, timeout_ms):
        if self.dead:
            raise usb.core.USBError("No such device")
        if not self.out:
            raise TimeoutError
        return self.out.pop(0)

    more = reply

    def sleep(self, seconds):
        self.now += seconds

    def drain(self):
        if self.dead:
            raise usb.core.USBError("No such device")
        self.out.clear()

    def close(self):
        pass


def scan(scope):
    """(exit code, the file, what was printed)"""
    real = hds25s.HDS25S
    with tempfile.TemporaryDirectory() as d, mock.patch.object(hds25s, "HDS25S", lambda **k: real(link=scope, lock=False)), \
            mock.patch("time.sleep", scope.sleep), contextlib.redirect_stdout(io.StringIO()) as said, contextlib.redirect_stderr(said):
        out = Path(d) / "r.json"
        code = at.main(["--out", str(out)])
        text = out.read_text() if out.exists() else ""
        return code, json.loads(text) if text else None, said.getvalue() + text


def halves(rec):
    return [r for m in rec["modes"].values() for r in m["halves"].values()]


class AdcTiming(unittest.TestCase):
    def given_back(self, s, over=None):
        self.assertEqual(s.v, START | (over or {}))
        self.assertEqual((s.phase, s.pos, s.held), (s.ours, s.own, set()))

    def test_centred(self):
        s = Scope()
        code, rec, said = scan(s)
        self.assertEqual(code, at.GOOD, said)
        self.assertEqual([r["verdict"] for r in halves(rec)], ["GOOD"] * 4)
        for r, middle in zip(halves(rec), (35, 36, 35, 35)):
            self.assertEqual(r["later_ps"], (middle - 3 - 1 - 3) * 125)     # its bad phases are the middle +- 3
            self.assertEqual(r["earlier_ps"], (3 + 64 - middle - 3 - 1) * 125)
            self.assertTrue(all(len(c) == 5 for c in r["codes"]))
        self.assertNotIn("SECRET", said)
        self.given_back(s)
        # the relay's side is kept and V/div never lowered, which could cut a trigger level
        self.assertEqual({v for k, v in s.scales if k == "CHAN1:SCAL"}, {0.2, 0.05})
        self.assertEqual({v for k, v in s.scales if k == "CHAN2:SCAL"}, {100.0, 20.0})
        self.assertFalse([c for c in s.lines if c.startswith((":DEBug:FPGA ", "SOUR", "OUTP", "CONF", ":SYST:CLOC"))])

    def test_shifted(self):
        """One half's window elsewhere: thin, then bad at the fixed phase; the others stay good."""
        for name, k in ((A, 0), (IB, 3)):
            for middle, verdict, exit_code in ((12, "THIN", at.ASK), (3, "BAD", at.BAD)):
                with self.subTest(name, middle=middle):
                    code, rec, said = scan(Scope({name: [change(middle, 6)]}))
                    self.assertEqual(code, exit_code, said)
                    self.assertEqual([r["verdict"] for r in halves(rec)], ["GOOD"] * k + [verdict] + ["GOOD"] * (3 - k))
                    r = halves(rec)[k]
                    self.assertEqual(r["later_ps"], 5 * 125 if verdict == "THIN" else None)
                    self.assertEqual(r["window"], [middle + 4, 57])

    def test_narrow(self):
        code, rec, said = scan(Scope({B: [change(35, 54)]}))    # clean from 63 to 7
        self.assertEqual(code, at.ASK, said)
        r = halves(rec)[1]
        self.assertEqual((r["verdict"], r["earlier_ps"], r["later_ps"]), ("THIN", 500, 500))

    def test_one_bit_at_one_code(self):
        """Bit 4 late on one step only, near the fixed phase: a look at one code would call it good."""
        for name, k in ((A, 0), (IA, 2)):
            code, rec, said = scan(Scope({name: [change(35, 6), change(7, 2, bits=0x10, only=32)]}))
            self.assertEqual(code, at.ASK, said)
            r = halves(rec)[k]
            self.assertEqual((r["verdict"], r["later_ps"]), ("THIN", 250))
        with mock.patch.object(at, "LEVELS", ((0,), (-32,), (64,))):
            self.assertEqual(scan(Scope({A: [change(35, 6), change(7, 2, bits=0x10, only=32)]}))[0], at.GOOD)

    def test_nothing_seen(self):
        code, rec, said = scan(Scope({A: []}))
        self.assertEqual((code, halves(rec)[0]["verdict"]), (at.ASK, "UNSURE"), said)

    def test_margins(self):
        ok = [True] * 64
        bad = lambda *p: [int(k in p) for k in range(64)]  # noqa: E731
        self.assertEqual(at.margins(bad(33, 36), ok, 3)["earlier_ps"], 30 * 125)   # stage 4's half A
        self.assertEqual(at.margins(bad(33, 36), ok, 3)["later_ps"], 29 * 125)
        for p, verdict in ((11, "THIN"), (12, "GOOD"), (59, "THIN"), (58, "GOOD"), (3, "BAD")):
            self.assertEqual(at.margins(bad(p, 35), ok, 3)["verdict"], verdict, p)
        for p, verdict in ((3, "UNSURE"), (8, "UNSURE"), (20, "GOOD")):
            self.assertEqual(at.margins(bad(35), [k != p for k in range(64)], 3)["verdict"], verdict, p)

    def test_connected(self):
        for kw in ({"hum": 20.0}, {"noise": 6.0}):
            s = Scope(**kw)
            code, rec, said = scan(s)
            self.assertEqual(code, at.CUT)
            self.assertIn("Unplug everything", said)
            self.assertNotIn("verdict", rec)
            self.given_back(s)

    def test_noise(self):
        """An input's own noise makes no stray sample, nor does too little of it hide the change."""
        for noise in (0.1, 0.25, 0.6):
            code, rec, said = scan(Scope(noise=noise))
            self.assertEqual(code, at.GOOD, said)
            self.assertEqual([r["levels"] for r in halves(rec)], [[0, 32, -32, 64, -64]] * 4, noise)

    def test_front_end(self):
        """Uneven codes, a level that drifts, wanders and settles slowly, a step at code 0 that flips between two states, gains
        that hide a step or stretch the codes: every window comes out as it is."""
        for noise in (0.1, 0.15, 0.3, 0.6):
            for trim, drift in (((961, 948, 961, 950), 0.004), ((1060, 1024, 990, 1100), -0.004)):
                kw = dict(noise=noise, trim=trim, drift=drift, dnl=0.15, tau=0.15, wander=0.1, flips=0.2 if noise < 0.5 else 0.0)
                with self.subTest(**kw):
                    s = Scope(**kw)
                    code, rec, said = scan(s)
                    self.assertEqual(code, at.GOOD, said)
                    for r, middle in zip(halves(rec), (35, 36, 35, 35)):
                        self.assertEqual((r["later_ps"], r["earlier_ps"]), ((middle - 7) * 125, (63 - middle) * 125), said)
                        self.assertIsNotNone(r["levels"][0])
                    self.given_back(s)
        kw = dict(noise=0.15, trim=(961, 948, 961, 950), drift=0.004, dnl=0.15, tau=0.15, wander=0.1, flips=0.2)
        code, rec, said = scan(Scope({A: [change(12, 6)]}, **kw))
        self.assertEqual((code, [r["verdict"] for r in halves(rec)]), (at.ASK, ["THIN", "GOOD", "GOOD", "GOOD"]), said)
        self.assertEqual(halves(rec)[0]["later_ps"], 625)

    def test_noise_hides(self):
        """Noise that would hide a wrong bit 3 leaves no verdict."""
        code, rec, said = scan(Scope(noise=1.3))
        self.assertEqual((code, {r["verdict"] for r in halves(rec)}), (at.ASK, {"UNSURE"}), said)
        self.assertIn("doesn't count: its noise", said)

    def test_spread(self):
        """Half A spreading wider at some codes whatever the phase: a finding, no error, and it hides nothing elsewhere."""
        for part, far in ((0.04, 7), (0.0003, 7), (0.1, 3)):
            with self.subTest(part=part, far=far):
                s = Scope(noise=0.2)
                s.tail = {IA: (part, far)}
                code, rec, said = scan(s)
                r = halves(rec)[2]
                self.assertEqual((code, r["verdict"], r["hides_codes"]), (at.GOOD, "GOOD", 4), said)
                self.assertLess(r["at_code"]["32"]["limit"], 5)
                self.assertTrue(r["spread"], said)
                self.assertIn("wider spread, not the clock's", said)
                refs = [x for x in rec["modes"]["CH1 alone, interleaved at 250 MS/s"]["references"] if x["half"] == "CH1 half A"]
                self.assertEqual({"below" in x for x in refs}, {True, False})

    def test_bit_3(self):
        """Bit 3 alone late beside the fixed phase, and half A's wide spread at two codes: the other levels show it. At the
        fixed phase itself, in so many samples that the plain deviation would cover it, it is BAD."""
        s = Scope({IA: [change(35, 6), change(8, 2, bits=0x08)]}, noise=0.2)
        s.tail = {IA: (0.04, 7)}
        code, rec, said = scan(s)
        self.assertEqual((halves(rec)[2]["verdict"], halves(rec)[2]["later_ps"]), ("THIN", 375), said)
        code, rec, said = scan(Scope({A: [change(35, 6), change(3, 2, bits=0x08)]}, noise=0.2))
        self.assertEqual((code, halves(rec)[0]["verdict"]), (at.BAD, "BAD"), said)

    def test_flat_records(self):
        """The same bytes twice are a new record when the FPGA counted one, and the old one when it didn't."""
        s = Scope(noise=0.0)
        s.v |= {"WAV:STOP": "4000", "WAV:SOUR": "CHAN1"}
        m = at.Mode(hds25s.HDS25S(link=s, lock=False, clock=False), False, 3)
        with mock.patch("time.sleep", s.sleep):
            for _ in range(60):     # one force in 50 brings no record
                self.assertEqual(float(m.capture(3)[0].std()), 0.0)
        self.assertEqual(s.lines.count("TFOR"), 61)

    def test_no_record_to_read(self):
        """WAV:DATA? answers NAN after WAV:SEQ? gave a number, as on an HDS242S: the record is taken anew. Always NAN: the
        run ends, saying so, with everything given back."""
        s = Scope()
        s.none = lambda k: k % 41 == 0 or k % 500 < 3   # either channel's read, three in a row now and then
        code, rec, said = scan(s)
        self.assertEqual((code, [r["verdict"] for r in halves(rec)]), (at.GOOD, ["GOOD"] * 4), said)
        self.assertEqual(sum(m["reads_without_record"] for m in rec["modes"].values()), sum(map(s.none, range(1, s.reads + 1))))
        self.given_back(s)
        for first in (1, 700):
            s = Scope()
            s.none = lambda k, first=first: k >= first
            code, rec, said = scan(s)
            self.assertEqual((code, s.reads), (at.CUT, first + 9), said)
            self.assertIn("no new record comes (the last answer: NAN)", rec["ended"])
            self.assertNotIn("verdict", rec)
            self.given_back(s)

    def test_hidden_step(self):
        """The gain shows codes -33 and -32 as one (961, as on that HDS242S): the step is read from the ADC itself."""
        code, rec, said = scan(Scope(trim=(961, 948, 961, 950), noise=0.15))
        self.assertEqual(code, at.GOOD, said)
        tries = rec["modes"]["two channels, 125 MS/s each"]["tries"]
        self.assertEqual({(k["half"], k["code"]) for k in tries if k["of"] % 100}, {("CH1", -32)})
        self.assertIn(-32, halves(rec)[0]["codes"][3])

    def test_level_out_of_reach(self):
        """A step no position holds: its neighbour stands in, then none; code 0 lost leaves no verdict. All of it is told."""
        real = at.Mode.look

        def scan_without(*lost):
            def look(self, lane, code):
                below, above, miss = real(self, lane, code)
                return (float(below > above), float(above >= below), miss) if lane == 0 and code in lost else (below, above, miss)
            with mock.patch.object(at.Mode, "look", look):
                return scan(Scope(noise=0.2))
        code, rec, said = scan_without(32)
        self.assertEqual((code, halves(rec)[0]["levels"]), (at.GOOD, [0, 96, -32, 64, -64]), said)
        self.assertIn("CH1: the level can't be held between codes 31 and 32", said)
        self.assertIn("level at code 32 could not be held: code 96 instead", said)
        self.assertGreaterEqual(sum(k["code"] == 32 for k in rec["modes"]["two channels, 125 MS/s each"]["tries"]), at.TRIES)
        code, rec, said = scan_without(32, 96, 48)
        self.assertEqual((code, halves(rec)[0]["levels"]), (at.GOOD, [0, None, -32, 64, -64]), said)
        self.assertIn("level at code 32 could not be held: left out", said)
        for lost in ((32, 96, 48, 64, -32, -96, -48), (0,)):
            code, rec, said = scan_without(*lost)
            self.assertEqual((code, halves(rec)[0]["verdict"], halves(rec)[1]["verdict"]), (at.ASK, "UNSURE", "GOOD"), said)

    def test_refused(self):
        for kw in ({"gateware": "stock"}, {"model": "HDS2202S"}, {"features": 0x1FFF}):
            s = Scope(**kw)
            code, rec, said = scan(s)
            self.assertEqual((code, rec), (at.CUT, None))
            self.assertIn("refused", said)
            self.assertFalse([c for c in s.lines if "?" not in c], "nothing written")

    def test_ctrl_c(self):
        for over in ({}, {"TRIG:STAT": "STOP"}, {"SYST:MODE": "DMM"}, {"CHAN2:DISP": "0", "TRIG:EDGE:SOUR": "CHAN1"}):
            for die in ((1, "CHAN1:SCAL"), (300, "WAV:DATA?"), (900, "TFOR"), (8000, ":DEBug:ADC:PHAS?")):
                with self.subTest(die=die, **over):
                    s = Scope(die=die, how=KeyboardInterrupt, **over)
                    code, rec, said = scan(s)
                    self.assertIsNone(s.die, "the run never got there")
                    self.assertEqual((code, rec["ended"]), (at.CUT, "stopped by hand"), said)
                    self.assertNotIn("verdict", rec)
                    self.assertNotIn("not given back", said)
                    self.given_back(s, over)

    def test_cable_pulled(self):
        code, rec, said = scan(Scope(die=(900, "WAV:DATA?")))
        self.assertEqual(code, at.CUT)
        self.assertIn("No such device", rec["ended"])
        self.assertIn("USB went away", said)
        self.assertIn("CHAN1:SCAL 0.05", said)
        self.assertNotIn("verdict", rec)


if __name__ == "__main__":
    unittest.main()
