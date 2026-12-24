"""tools/gw_bench.py offline: the mapping and sweep comparisons, the trace parser, the scope commands on a fake, and
stage 4's ADC analysis on synthetic records."""
import argparse
import contextlib
import csv
import io
import itertools
import json
import math
import random
import re
import sys
import tempfile
import time
import types
import unittest
from contextlib import redirect_stdout
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import gw_bench as gb  # noqa: E402

try:
    import hds25s
except ImportError:      # no .venv: the library's error is all these tests need
    hds25s = types.ModuleType("hds25s")
    hds25s.HDS25SError = type("HDS25SError", (Exception,), {})
    sys.modules["hds25s"] = hds25s


class Fake:
    """A scope on FreeHDS's main image: settings echo, measurements from `level`, FPGA registers in a dict."""

    def __init__(self, gateware="freehds", outp="0", stuck=0):
        self.sent, self.regs, self.stuck, self.closed = [], {0: 0x4648, 4: 0x4453, 0x49: 1}, stuck, False
        self.gateware, self.outp, self.bus_calls = gateware, outp, []

    def write(self, cmd):
        self.sent.append(cmd)
        if cmd.startswith(":DEBug:FPGA "):
            r, v = (int(x) for x in cmd.split(" ")[1].split(","))
            self.regs[r] = v | self.stuck if r == 9 else v

    def query(self, cmd):
        self.sent.append(cmd)
        if cmd.startswith(":DEBug:FPGA? "):
            r = int(cmd.split(" ")[1])
            if r == 0x52:   # ADC_LIVE: the port's count with ADC_DATA bit 1, else the balls
                self.regs[0x52] = self.regs.get(0x52, 0) + 21 if self.regs.get(0x51, 0) & 2 else 0x7F80
            return str(self.regs.get(r, 0))
        if cmd.startswith(":DEBug:FPGA:BUS? "):
            n, seed = (int(x) for x in cmd.split(" ")[1].split(","))
            self.bus_calls.append((n, seed))
            wrong = 2 if self.stuck else 0
            return f"{n},{wrong},{n // 5000},{17 if wrong else -1},9,{0x0001 if wrong else 0},{0x0101 if wrong else 0}"
        info = f"C84015,{self.gateware},0,851968,786432,160"
        return {"*IDN?": "FreeHDS,HDS25S,SERIAL,0.30.0", ":SYST:GATE:INFO?": info,
                "OUTP?": self.outp, "TRIG:STAT?": "TD", ":SYST:ERR?": "0,\"No error\""}.get(cmd, "1")

    def measure(self, ch, item):
        return {"AVER": 0.01 * ch, "PKPK": 0.004, "FREQ": float("nan"), "MAX": 0.012, "MIN": 0.008,
                "VAMP": 1.0}[item]

    def counts(self, ch):
        return {}, [3, -2, 1]

    def close(self):
        self.closed = True


def args(**kw):
    base = dict(dry_run=False, ble=None, gen=False, gen_only=False, probe=1, note="", settle=0, count=100, seed=1,
                out="")
    return argparse.Namespace(**base | kw)


def quiet(f, *a, **kw):
    with redirect_stdout(io.StringIO()):
        return f(*a, **kw)


class Map(unittest.TestCase):
    def write(self, folder, name, rows):
        p = Path(folder) / name
        with p.open("w", newline="") as f:
            csv.writer(f).writerows([("line", "mcu pin", "ball", "note"), *rows])
        return p

    def test_map(self):
        table = gb.traced()
        good = [(k, "P", b, "") for k, b in gb.bus_lines(table).items()]
        self.assertEqual(len(good), 27)
        with tempfile.TemporaryDirectory() as d:
            ok = self.write(d, "a.csv", good)
            self.assertEqual(quiet(gb.check_map, [ok, ok], table), gb.SAME)
            swapped = [good[1][:2] + (good[0][2], ""), good[0][:2] + (good[1][2], "")] + good[2:]
            self.assertEqual(quiet(gb.check_map, [self.write(d, "b.csv", swapped)], table), gb.STOP)
            self.assertEqual(quiet(gb.check_map, [self.write(d, "c.csv", good[:-1])], table), gb.STOP)
            noted = good[:-1] + [good[-1][:3] + ("more than one ball",)]
            self.assertEqual(quiet(gb.check_map, [self.write(d, "d.csv", noted)], table), gb.ASK)


class Image(unittest.TestCase):
    def test_balls(self):
        table = gb.traced()
        way = {"inout": "in/out"}
        unit = {r["ball"]: [r["ball"], "", "", way.get(r["direction"], r["direction"])] for r in table}
        refused = {"T3": ["cso_b"], "R11": ["cclk"], "M14": ["dout"]}
        self.assertEqual(gb.check_balls(unit, table, refused), [])
        unit["T3"] = ["T3", "", "", "in"]
        self.assertEqual(gb.check_balls(unit, table, refused), [])
        unit["R11"] = ["R11", "", "", "out"]
        self.assertIn("SPI1 ball cclk", " ".join(gb.check_balls(unit, table, refused)))
        unit["R11"], unit["A1"] = ["R11", "", "", "in"], ["A1", "", "", "out"]
        self.assertIn("A1: used", " ".join(gb.check_balls(unit, table, refused)))
        del unit["A1"]
        unit["K3"] = ["K3", "", "", "in"]
        self.assertIn("K3: traced out (fe_att[0])", " ".join(gb.check_balls(unit, table, refused)))

    def test_trace(self):
        head = ("address, bit 0 first: E11 D11 D12 G14 F14 F13 E13 H13; strobes, the same in every write: D14=0 D16=0\n"
                "data balls drive at D14=0 E15=0, for 63 indexes; not documented as only read: none\n"
                "data as in V6.1.0, bit 0 first: C15 C16 E16 F15 C11 A11 B12 A12 C13 A13 B14 C10 E10 A14 B15 B16; "
                "along carry chains 331 neighbours rise, 0 don't\n")
        table = gb.traced()
        self.assertEqual(gb.check_trace(head, table), [])
        self.assertTrue(gb.check_trace(head.replace("E11 D11", "D11 E11"), table))
        self.assertTrue(gb.check_trace(head.replace("D14=0 E15=0", "D14=0 E15=1"), table))
        self.assertTrue(gb.check_trace(head.replace(", 0 don't", ", 2 don't"), table))
        a = gb.trace_rows("A4   out     OREG       do = reg x22y4_2.1@gclk13; pad clock = gclk13\n"
                          "B3   out                do = 29.D2\n")
        b = gb.trace_rows("A4   out     OREG       do = reg x1y2_0.0@gclk2; pad clock = gclk2\n"
                          "B3   out                do = 29.D1\n")
        self.assertEqual(a["A4"], b["A4"])
        self.assertEqual(a["B3"], "out  do = 29.D2")
        self.assertNotEqual(a["B3"], b["B3"])


class Scope(unittest.TestCase):
    def test_bus(self):
        s = Fake(gateware="stock")
        self.assertEqual(quiet(gb.bus, args(), s), gb.STOP)
        self.assertFalse([c for c in s.sent if c.startswith((":DEBug:FPGA ", ":DEBug:FPGA:"))], "nothing under stock")
        s = Fake()
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(gb.bus(args(count=2_500_000), s), gb.SAME)
        self.assertEqual(s.bus_calls, [(1_000_000, 1), (1_000_000, 2), (500_000, 3)])
        self.assertIn("2,500,000 bus accesses", out.getvalue())
        self.assertNotIn(0x51, s.regs, "the ADC port is the second run's")
        self.assertTrue(s.closed)
        out = io.StringIO()
        with redirect_stdout(out):
            self.assertEqual(gb.bus(args(count=1000), Fake(stuck=1)), gb.STOP)
        self.assertIn("access 17, register 09 read 0101 for 0001 (bits 0100)", out.getvalue())

    def test_port(self):
        s = Fake(gateware="stock")
        self.assertEqual(quiet(gb.port, args(), s), gb.STOP)
        self.assertFalse([c for c in s.sent if c.startswith((":DEBug:FPGA ", ":DEBug:FPGA:"))], "nothing under stock")
        s = Fake()
        self.assertEqual(quiet(gb.port, args(), s), gb.SAME)
        self.assertEqual(s.regs[0x51], 0, "ADC_DATA as found")
        self.assertEqual(s.bus_calls, [])
        self.assertTrue(s.closed)

    def test_sweep(self):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "s.json"
            s = Fake(gateware="stock")
            self.assertEqual(quiet(gb.sweep, args(out=str(out)), s), gb.SAME)
            rec = json.loads(out.read_text())
            self.assertEqual(rec["gateware"], "stock")
            self.assertEqual(rec["idn"], "0.30.0")
            self.assertEqual(len(rec["ranges"]), 2 * len(gb.VDIV) * len(gb.COUPLINGS))
            self.assertFalse([c for c in s.sent if c.startswith(("SOUR", "OUTP ", "CONF", ":DEBug"))])
            restore = s.sent[s.sent.index("CHAN1:PROB 1", 20):]
            self.assertEqual(restore[:2], ["CHAN1:PROB 1", "CHAN2:PROB 1"])
            self.assertEqual(quiet(gb.compare, args(base=str(out), new=str(out), tol_div=0.2, tol_pct=3, tol_freq=0.5)),
                             gb.ASK, "stock's against stock's proves nothing of ours")
            rec["gateware"] = "freehds"
            out.write_text(json.dumps(rec))
            self.assertEqual(quiet(gb.compare, args(base=str(out), new=str(out), tol_div=0.2, tol_pct=3, tol_freq=0.5)),
                             gb.SAME)
            rec["ranges"][0]["aver"] += 0.5 * rec["ranges"][0]["vdiv"]
            rec["ranges"][1]["clipped"] = True
            rec["ranges"][1]["aver"] = 99.0
            moved = Path(d) / "m.json"
            moved.write_text(json.dumps(rec))
            self.assertEqual(quiet(gb.compare, args(base=str(out), new=str(moved), tol_div=0.2, tol_pct=3,
                                                    tol_freq=0.5)), gb.STOP)

            s = Fake()
            self.assertEqual(quiet(gb.sweep, args(out=str(out), gen=True), s), gb.SAME)
            on, off = s.sent.index("OUTP ON"), s.sent.index("OUTP OFF")
            self.assertLess(on, off)
            self.assertEqual(s.sent.count("OUTP ON"), 1)
            self.assertTrue(all(not c.startswith("CHAN") for c in s.sent[off - 1:off]), "OUTP OFF before the rest")
            full = json.loads(out.read_text())
            self.assertEqual(len(full["gen"]), len(gb.GEN_CASES))
            self.assertTrue(all(g["trig"] for g in full["gen"]))
            # The generator alone, against a file that has the ranges too
            only, tols = Path(d) / "o.json", dict(tol_div=0.2, tol_pct=3, tol_freq=0.5)
            self.assertEqual(quiet(gb.sweep, args(out=str(only), gen_only=True), Fake()), gb.SAME)
            self.assertEqual(json.loads(only.read_text())["ranges"], [])
            self.assertEqual(quiet(gb.compare, args(base=str(out), new=str(only), **tols)), gb.SAME)
            full["gen"][0]["trig"] = False
            only.write_text(json.dumps(full))
            self.assertEqual(quiet(gb.compare, args(base=str(out), new=str(only), **tols)), gb.STOP)

            class Signal(Fake):         # a square of 3 V on both channels: the trigger follows the channel read
                def measure(self, ch, item):
                    return {"MAX": 3.0, "MIN": 0.0, "PKPK": 3.0}.get(item, super().measure(ch, item))
            s = Signal()
            self.assertEqual(quiet(gb.sweep, args(out=str(only)), s), gb.SAME)
            at = s.sent.index("TRIG:EDGE:SOUR CHAN2")
            self.assertEqual(s.sent[at + 1], "TRIG:EDGE:LEV 1.5")

            s = Fake(outp="1")
            self.assertEqual(quiet(gb.sweep, args(out=str(Path(d) / "n.json")), s), gb.STOP)
            self.assertFalse([c for c in s.sent if not c.endswith("?")], "nothing changed while the output is on")

    def test_near(self):
        self.assertTrue(gb.near(math.nan, math.nan, 1))
        self.assertFalse(gb.near(math.nan, 0.0, 1))
        self.assertTrue(gb.near(1.0, 1.1, 0.2))


class FakeAdc(Fake):
    """Our gateware with the :DEBug:ADC holds; records of a model ADC: an offset from FE_POS and noise (codes), or the
    probe compensation square (phase), each through a fault: a code map, or phases that give stray samples."""

    def __init__(self, gateware="freehds", k=0.5, fault=None, bad=None, n=1000, low=0):
        super().__init__(gateware)
        self.own, self.k, self.fault, self.bad, self.n = {1: 15000, 2: 15100}, k, fault, bad or {}, n
        self.pos, self.phase, self.edges, self.holds = dict(self.own), 0, [0, 0], set()
        self.regs |= {100: 944, 101: 950, 102: 0x0300, 103: 0x7F7F}
        self.rng, self.low = random.Random(3), low

    def write(self, cmd):
        super().write(cmd)
        head, _, arg = cmd.partition(" ")
        if not head.startswith(":DEBug:ADC"):
            return
        v = [int(x) for x in arg.split(",")] if arg else []
        if head == ":DEBug:ADC:POS":
            self.pos[v[0]] = v[1]
            self.holds.add(f"pos{v[0]}")
        elif head == ":DEBug:ADC:PHAS":
            self.phase = v[0]
            self.holds.add("phase")
        elif head == ":DEBug:ADC:EDGE":
            self.edges = v
            self.holds.add("edges")
        elif head == ":DEBug:ADC:END":
            self.pos, self.phase, self.edges, self.holds = dict(self.own), 0, [0, 0], set()

    def query(self, cmd):
        head, _, arg = cmd.partition(" ")
        if head == ":DEBug:ADC:POS?":
            self.sent.append(cmd)
            ch = int(arg)
            return f"{self.pos[ch]},{self.own[ch]},{int(f'pos{ch}' in self.holds)}"
        if head == ":DEBug:ADC:PHAS?":
            self.sent.append(cmd)
            return f"{self.phase},0,{int('phase' in self.holds)}"
        if head == ":DEBug:ADC:EDGE?":
            self.sent.append(cmd)
            return f"{self.edges[0]},{self.edges[1]},{int('edges' in self.holds)}"
        return super().query(cmd)

    def code(self, x):
        v = round(x)
        v = self.fault(v) if self.fault else v
        return max(gb.WAV_LO, min(gb.WAV_HI, v))

    def counts(self, ch):
        if self.bad is None or not self.bad:
            m = self.k * (self.pos[ch] - self.own[ch])
            return {}, [self.code(m + self.rng.gauss(0, 1.2)) for _ in range(self.n)]
        stray = self.phase in self.bad.get((ch, self.edges[ch - 1]), ())
        out = []
        for i in range(self.n):
            lvl = 84 if i % 600 >= 300 else 0
            if i % 300 == 0:
                lvl = 42     # one sample on the edge
            out.append(self.code(lvl + self.low + self.k * (self.pos[ch] - self.own[ch]) + self.rng.gauss(0, 0.7)))
        if stray:
            out[450] += 32
        return {}, out


def adc_args(what, out, **kw):
    base = dict(dry_run=False, ble=None, what=what, out=out, ch=[1, 2], note="", vdiv=0.1, tb=5e-4, settle=0,
                per_step=1.0, records=1, edges=20, phase=None, edge=[0, 0], long=10_000, guard=8, min_window=16)
    return argparse.Namespace(**base | kw)


class Adc(unittest.TestCase):
    def steps(self, fault=None):
        s, out = FakeAdc(fault=fault), []
        for p in range(14740, 15262, 2):   # one count a step, past both ends
            s.pos[1] = p
            out.append(gb.code_step(p, s.counts(1)[1]))
        return out

    def test_codes(self):
        v, lines = gb.analyse_codes(self.steps(), 1.0)
        self.assertEqual(v, gb.SAME, lines)
        v, lines = gb.analyse_codes(self.steps(lambda c: c & ~4), 1.0)   # bit 2 stuck low
        self.assertEqual(v, gb.STOP)
        self.assertIn("missing codes", " ".join(lines))
        swap = lambda c: (c & ~0x18) | (c >> 1 & 8) | (c << 1 & 16)   # noqa: E731  bits 3 and 4 swapped
        v, lines = gb.analyse_codes(self.steps(swap), 1.0)
        self.assertEqual(v, gb.STOP)
        self.assertIn("means falling back", " ".join(lines))
        flip = random.Random(5)
        v, lines = gb.analyse_codes(self.steps(lambda c: c ^ 64 if flip.random() < 1e-4 else c), 1.0)
        self.assertEqual(v, gb.STOP)
        self.assertIn("far from their record's middle", " ".join(lines))

    def test_glitches(self):
        sq = [0] * 100 + [40] + [84] * 100 + [0] * 100
        self.assertEqual(gb.glitches(sq), [])
        self.assertEqual(gb.glitches([42] + sq + [42]), [], "the record's ends up to a level aren't judged")
        sq[50] = 16
        sq[150] = 52
        sq[195] = 60   # inside the guard after the edge at 100: not judged
        self.assertEqual(gb.glitches(sq), [50, 150])
        self.assertIsNone(gb.glitches([3, 4, 5] * 100))

    def test_window(self):
        clean = [True] * 64
        self.assertEqual(gb.circular_run(clean), (0, 64))
        clean[10:20] = [False] * 10
        self.assertEqual(gb.circular_run(clean), (20, 54))
        self.assertEqual(gb.window_points(20, 54), [47, 34, 60])
        self.assertEqual(gb.circular_run([False] * 64), (0, 0))
        self.assertEqual(gb.window_points(0, 64), [0, 21, 42])

    def test_codes_on_scope(self):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "codes.json"
            s = FakeAdc(gateware="stock")
            self.assertEqual(quiet(gb.adc, adc_args("codes", str(out)), s), gb.STOP)
            self.assertFalse([c for c in s.sent if c.startswith(":DEBug:ADC") or c.startswith(":DEBug:FPGA ")])
            s = FakeAdc()
            self.assertEqual(quiet(gb.adc, adc_args("codes", str(out)), s), gb.SAME)
            rec = json.loads(out.read_text())
            self.assertEqual(rec["ch1"]["step"], 2)
            self.assertEqual(s.holds, set())
            self.assertEqual([s.regs[r] for r in gb.VRT], [944, 950, 0x0300, 0x7F7F], "VRT given back")
            self.assertIn(":DEBug:FPGA 100,1024", s.sent)
            self.assertEqual(quiet(gb.adc, adc_args("codes", str(out), ch=[2]), FakeAdc(fault=lambda c: c & ~4)),
                             gb.STOP)

    def test_phase_on_scope(self):
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "phase.json"
            # CH1 rising clean in 20-50, falling nowhere; CH2 rising clean everywhere but 0-9
            bad = {(1, 0): set(range(64)) - set(range(20, 51)), (1, 1): set(range(64)), (2, 0): set(range(10))}
            s = FakeAdc(bad=bad)
            self.assertEqual(quiet(gb.adc, adc_args("phase", str(out), vdiv=1.0), s), gb.SAME)
            w = json.loads(out.read_text())["window"]
            self.assertEqual(w, {"edges": [0, 0], "start": 20, "length": 31, "points": [35, 28, 42]})
            self.assertEqual(s.holds, set())
            # At a given phase: the long count alone
            s = FakeAdc(bad=bad)
            self.assertEqual(quiet(gb.adc, adc_args("phase", str(out), phase=35), s), gb.SAME)
            self.assertEqual(list(json.loads(out.read_text())["long"]), ["35"])
            self.assertEqual(quiet(gb.adc, adc_args("phase", str(out), phase=5), FakeAdc(bad=bad)), gb.STOP)
            # Narrow: an ASK; nowhere clean: a STOP
            bad[(1, 0)] = set(range(64)) - {30, 31, 32}
            self.assertEqual(quiet(gb.adc, adc_args("phase", str(out)), FakeAdc(bad=bad)), gb.ASK)
            bad[(1, 0)] = set(range(64))
            self.assertEqual(quiet(gb.adc, adc_args("phase", str(out)), FakeAdc(bad=bad)), gb.STOP)
            # CH2 alone: its falling edge, clean all round (half A left rising); the long count a third apart
            self.assertEqual(quiet(gb.adc, adc_args("phase", str(out), ch=[2]), FakeAdc(bad=bad)), gb.ASK)
            w = json.loads(out.read_text())["window"]
            self.assertEqual((w["edges"], w["length"], w["points"]), ([0, 1], 64, [0, 21, 42]))

    def test_low_level_centred(self):
        """The square's low level is moved to codes -1 and 0 first; where the position doesn't move it, a STOP."""
        bad = {(c, 0): set(range(64)) - set(range(20, 51)) for c in (1, 2)} | {(c, 1): set(range(64)) for c in (1, 2)}
        with tempfile.TemporaryDirectory() as d:
            out = str(Path(d) / "p.json")
            s = FakeAdc(bad=bad, low=13)
            self.assertEqual(quiet(gb.adc, adc_args("phase", out), s), gb.SAME)
            held = [c for c in s.sent if c.startswith(":DEBug:ADC:POS ")]
            self.assertTrue(held)
            self.assertEqual((s.holds, s.regs[0x51] if 0x51 in s.regs else 0), (set(), 0))
            s = FakeAdc(bad=bad, low=13, k=0)
            self.assertEqual(quiet(gb.adc, adc_args("phase", out), s), gb.STOP)

    def test_codes_at_a_phase(self):
        with tempfile.TemporaryDirectory() as d:
            s = FakeAdc()
            a = adc_args("codes", str(Path(d) / "c.json"), phase=35, edge=[0, 1])
            self.assertEqual(quiet(gb.adc, a, s), gb.SAME)
            self.assertLess(s.sent.index(":DEBug:ADC:PHAS 35"), s.sent.index(":DEBug:ADC:POS? 1"))
            self.assertEqual(s.sent.count(":DEBug:ADC:END"), 1)     # held for both channels

    def test_whole_memory_returns(self):
        """ACQ:MDEP? told a whole record in high resolution or averaging: given back as 65536, before the mode."""
        class Scope(FakeAdc):
            def query(self, cmd):
                v = super().query(cmd)
                return {"ACQ:MDEP?": "8000", ":ACQuire:TYPE?": kind, "CHAN2:DISP?": "1"}.get(cmd, v)
        with tempfile.TemporaryDirectory() as d:
            for kind, want in (("HRES", "ACQ:MDEP 65536"), ("AVER", "ACQ:MDEP 65536"), ("NORM", "ACQ:MDEP 8000")):
                s = Scope()
                self.assertEqual(quiet(gb.adc, adc_args("codes", str(Path(d) / "c.json")), s), gb.SAME)
                sent = s.sent[s.sent.index(":DEBug:ADC:END"):]
                self.assertEqual([c for c in sent if c.startswith("ACQ:MDEP")], [want])
                if kind == "HRES":
                    self.assertLess(sent.index(want), sent.index(":ACQuire:TYPE HRES"))


class Order(unittest.TestCase):
    """CH1 alone, interleaved: the compensation's edge through both halves, b a given time after a."""

    def run_with(self, after=0.5, route=True, clock=0x23, square=True, rise=1.2, tail=0, late=0.0):
        class Scope(FakeAdc):
            slope = 1

            def write(self, cmd):
                if cmd.startswith("TRIG:EDGE:SLOP"):
                    self.slope = -1 if cmd.endswith("NEG") else 1
                super().write(cmd)

            def query(self, cmd):
                return str(clock) if cmd == ":DEBug:FPGA? 80" else super().query(cmd)

            def counts(self, ch):
                t0, out = 500 + self.rng.random(), []       # clocks; the edge spans `rise` of them
                at = lambda t: 82 * min(1, max(0, 0.5 + self.slope * (t - t0) / rise))  # noqa: E731
                for n in range(1000):
                    a, b = (at(n), at(n + after)) if square else (0, 0)
                    over = tail * self.slope * math.exp((t0 - n) / 80) if n > t0 else 0      # an untrimmed probe's
                    a, b = a + over, b + over
                    if self.rng.random() < late:
                        b += 32                                 # a bit taken at the wrong moment
                    out += [round(v + self.rng.gauss(0, 0.4)) for v in (a, b if route else -55)]
                return {}, out
        with tempfile.TemporaryDirectory() as d, redirect_stdout(io.StringIO()) as text:
            s = Scope()
            v = gb.adc(adc_args("order", str(Path(d) / "o.json"), ch=[1]), s, sleep=lambda t: None)
        self.assertFalse([c for c in s.sent if c.startswith((":DEBug:ADC:EDGE ", ":DEBug:ADC:PHAS "))])
        return v, text.getvalue()

    def test_order(self):
        for rise in (0.6, 1.2, 4):
            self.assertEqual(self.run_with(rise=rise)[0], gb.SAME, rise)
            v, text = self.run_with(after=-0.5, rise=rise)
            self.assertEqual(v, gb.STOP)
            self.assertIn("swapped", text)
        self.assertEqual(self.run_with(after=0)[0], gb.ASK)
        v, text = self.run_with(tail=14)
        self.assertEqual(v, gb.SAME)
        self.assertIn("in the edges' tails", text)
        v, text = self.run_with(late=1e-3)
        self.assertEqual(v, gb.STOP)
        self.assertIn("don't suit interleaving", text)

    def test_refused(self):
        for kw, word in ((dict(route=False), "stays flat"), (dict(square=False), "records have an edge"),
                         (dict(clock=0x03), "G3 isn't high"), (dict(clock=0x29), "doesn't interleave")):
            v, text = self.run_with(**kw)
            self.assertEqual(v, gb.STOP)
            self.assertIn(word, text)


class Stage2(unittest.TestCase):
    """The one run of stage 2's image: golden is loaded again however it ends."""

    def run_with(self, version=0x8001, stage=gb.stage2, stuck=0, gateware="freehds", back=True, fail=0, broken=False,
                 slow=False, hiccup=False, garbled=0, clock=1, codes=None):
        state = dict(gateware=gateware, tries=0, golden=0, t=0.0, garbled=garbled)
        links = []

        class Scope(Fake):
            def query(self, cmd):
                if stage is gb.stage4 and cmd == f":DEBug:FPGA? {0x52}":
                    return str(next(self.codes))
                if cmd == "*IDN?" and state["garbled"]:
                    state["garbled"] -= 1
                    return "1"             # another query's reply
                if broken and cmd.startswith(":DEBug:FPGA:BUS?"):
                    state["hiccup"] = hiccup
                    raise hds25s.HDS25SError("no reply")
                if cmd == ":SYST:GATE:INFO?" and len(links) == 1 and slow:
                    raise hds25s.HDS25SError("half a reply")
                if cmd == ":SYST:GATE:INFO?":
                    return f"C84015,{state['gateware']},0,851968,786432,160"
                return super().query(cmd)

            def write(self, cmd):
                if cmd == ":SYST:GATE:REL GOLD":
                    state["golden"] += 1
                    if back:
                        state["gateware"] = "stock"
                    raise OSError(5, "Input/Output Error")     # the scope starts over under the link
                super().write(cmd)

        def open_():
            state["tries"] += 1
            if state.pop("hiccup", False):
                raise hds25s.HDS25SError("busy")     # the open that should load golden
            if state["tries"] <= fail:
                raise hds25s.HDS25SError("not there yet")
            s = Scope(stuck=stuck)
            s.regs |= {5: version, 8: 1, 0x50: clock}
            s.codes = itertools.cycle(codes or [0x01FF, 0x02FE, 0xFF00])
            self.assertTrue(all(x.closed for x in links), "the library's lock takes one link at a time")
            links.append(s)
            return s

        def sleep(t):
            state["t"] += t
        with redirect_stdout(io.StringIO()) as out:
            v = stage(args(count=3_000_000, live=20), open_, sleep=sleep, now=lambda: state["t"])
        return v, state["golden"], out.getvalue()

    def test_good(self):
        v, golden, text = self.run_with(fail=5, slow=True)
        self.assertEqual((v, golden), (gb.SAME, 1))
        self.assertIn("no access in 3,000,000 failed", text)
        self.assertIn("stock's gateware runs again", text)

    def test_stage3(self):
        v, golden, text = self.run_with(version=1, stage=gb.stage3)
        self.assertEqual((v, golden), (gb.SAME, 1))
        self.assertIn("LOOK AT THE SCREEN", text)
        self.assertNotIn("ADC port", text)
        self.assertEqual(self.run_with(stage=gb.stage3)[:2], (gb.STOP, 1))     # stage 2's image
        self.assertEqual(self.run_with(version=1, stage=gb.stage3, broken=True)[:2], (gb.STOP, 1))

    def test_stage4(self):
        run = lambda **kw: self.run_with(version=1, stage=gb.stage4, **kw)  # noqa: E731
        v, golden, text = run()
        self.assertEqual((v, golden), (gb.SAME, 1))
        self.assertIn("ADC half A: -2 to 0, mean -1.1, 3 codes in 20", text)
        self.assertIn("ADC half B: -1 to 2", text)
        v, golden, text = run(codes=[0x7F00, 0x7F01])           # B clipped
        self.assertEqual((v, golden), (gb.ASK, 1))
        self.assertIn("half B stands at", text)
        self.assertEqual(run(codes=[0x00FF])[0], gb.STOP)       # stage 2's reading: no ADC drives the balls
        self.assertEqual(run(stuck=4)[0], gb.STOP)
        self.assertEqual(run(clock=0)[:2], (gb.STOP, 1))

    def test_golden_whatever_happens(self):
        for kw in (dict(version=0x0001), dict(stuck=0x100), dict(broken=True), dict(gateware="none")):
            v, golden, text = self.run_with(**kw)
            self.assertEqual((v, golden), (gb.STOP, 1), kw)
        v, golden, text = self.run_with(broken=True, hiccup=True)
        self.assertEqual((v, golden), (gb.STOP, 1))
        self.assertIn("stock's gateware runs again", text)
        self.assertEqual(self.run_with(garbled=3)[:2], (gb.SAME, 1))
        v, golden, text = self.run_with(back=False)
        self.assertEqual(v, gb.STOP)
        self.assertGreater(golden, 1)           # asked again while ours still answers
        self.assertIn("SWITCH THE SCOPE OFF", text)

    def test_nothing_to_test(self):
        self.assertEqual(self.run_with(gateware="stock")[:2], (gb.STOP, 0))
        self.assertEqual(self.run_with(fail=10_000)[:2], (gb.STOP, 0))


class Relay(unittest.TestCase):
    """The relay check: a relay that moves keeps the amplitude; one that doesn't is read through the wrong factor."""

    def run_with(self, stuck=None, scale=0.2, volts=0.33, now=False):
        class Scope(Fake):
            def __init__(self):
                super().__init__()
                self.set, self.changes = {"CHAN1:SCAL": str(scale), "CHAN1:PROB": "1"}, []

            def write(self, cmd):
                key, _, v = cmd.partition(" ")
                if key == "CHAN1:SCAL" and (float(v) > 0.201) != (float(self.set[key]) > 0.201):
                    self.changes.append(float(v))
                self.set[key] = v
                super().write(cmd)

            def query(self, cmd):
                return self.set[cmd[:-1]] if cmd[:-1] in self.set else super().query(cmd)

            def measure(self, ch, item):
                want = float(self.set["CHAN1:SCAL"]) > 0.201
                have = want if stuck is None else stuck
                return volts * (1 if have == want else 10 if want else 0.1)

            @contextlib.contextmanager
            def kept(self, *keys):
                was = {k: self.query(k + "?") for k in keys}
                yield was
                for k, v in was.items():
                    self.write(f"{k} {v}")
        s = Scope()
        with redirect_stdout(io.StringIO()) as out:
            v = gb.relay(args(ch=1, now=now), s, sleep=lambda t: None)
        self.assertTrue(s.closed)
        return v, s.changes, out.getvalue()

    def test_moves(self):
        self.assertEqual(self.run_with()[:2], (gb.SAME, [0.5, 0.2]))        # two changes, two clicks

    def test_stuck(self):
        for stuck in (False, True):
            self.assertEqual(self.run_with(stuck=stuck)[0], gb.STOP)

    def test_refused(self):
        self.assertEqual(self.run_with(scale=1)[:2], (gb.STOP, []))         # its start would click too
        v, changes, text = self.run_with(volts=0.004)
        self.assertEqual(v, gb.STOP)
        self.assertIn("no square", text)

    def test_now_changes_nothing(self):
        self.assertEqual(self.run_with(scale=0.5, now=True)[:2], (gb.SAME, []))


class Loopback(unittest.TestCase):
    """genoff's note that Gen Out is on CH1, in a folder of its own."""

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.addCleanup(setattr, gb, "LOOP", gb.LOOP)
        gb.LOOP = Path(d.name) / "bench" / "loopback.json"


class GenOff(Loopback):
    """Gen Out on CH1: 0 V off, the sine on; +3.5 V while off stops before the output goes on."""

    def run_with(self, off=0.02, connected=True, err="0", gateware="freehds", regs=None, **kw):
        class Scope(Fake):
            on = False

            def write(self, cmd):
                self.on = cmd == "OUTP ON" if cmd.startswith("OUTP ") else self.on
                super().write(cmd)

            def query(self, cmd):
                return err if cmd == ":SYST:ERR?" else super().query(cmd)

            def measure(self, ch, item):
                if not connected:
                    return {"AVER": 0.0, "PKPK": 0.08, "FREQ": float("nan")}[item]
                return {"AVER": 0.01 if self.on else off, "PKPK": 2.06 if self.on else 0.08, "FREQ": 1000.1}[item]

            @contextlib.contextmanager
            def kept(self, *keys):
                yield {}
                self.write("OUTP OFF")
        s = Scope(gateware)
        s.regs |= regs or {}
        with redirect_stdout(io.StringIO()) as out:
            v = gb.genoff(args(any_off=False, **kw), s, sleep=lambda t: None)
        self.assertTrue(s.closed and not s.on)
        return v, out.getvalue(), s.sent

    def test_verdicts(self):
        self.assertEqual(self.run_with()[0], gb.SAME)
        v, text, sent = self.run_with(off=3.5)
        self.assertEqual(v, gb.STOP)
        self.assertIn("+3.5 V", text)
        self.assertEqual(self.run_with(off=1.4)[0], gb.STOP)
        self.assertEqual(self.run_with(gateware="stock")[0], gb.STOP)
        self.assertNotIn("OUTP ON", sent)
        self.assertEqual(self.run_with(off=0.6)[0], gb.ASK)
        self.assertEqual(self.run_with(connected=False)[0], gb.STOP)      # 0 V read from nothing is no pass
        self.assertEqual(self.run_with(err="-221")[0], gb.STOP)

    def test_zero_code(self):
        new = {0x0F: 3, 0x56: 0x1AF3, 0x57: 0x1AF3}
        self.assertEqual(self.run_with(regs=new)[0], gb.SAME)
        self.assertEqual(json.loads(gb.LOOP.read_text())["zero"], 0x1AF3)
        v, text, _ = self.run_with(regs=new | {0x57: 0x1B0B})               # the write to 57 didn't take
        self.assertEqual(v, gb.STOP)
        self.assertIn("didn't take", text)
        self.assertFalse(gb.LOOP.exists())                                  # a failed run leaves no older note
        self.assertEqual(self.run_with(regs={0x56: 0x1AF3})[0], gb.SAME)    # an image without 57


class After7(Loopback):
    """After stage 7: each step's verdict on a scope that behaves, and on one that fails it."""

    def run_with(self, what, gateware="freehds", file=None, **kw):
        k = dict(open_=0x1E, off=0.01, result="COMPLETE", image=-650, flags=3, recovers=True, comes_back=False,
                 lost=False, trims=(144, -96, 7), b3=2, d0=-3, features=3, zero=0x1AF3, nominal=False)
        k.update(kw)

        class Scope(Fake):
            on, n, state = False, 0, "ok"

            def write(self, cmd):
                if cmd.startswith("OUTP "):
                    self.on = cmd == "OUTP ON"
                if cmd.startswith(":DEBug:GATEware:FAULt "):
                    self.on = k["comes_back"]
                    self.n, self.state = (self.n + 1, "ok") if k["recovers"] else (self.n, "failed")
                super().write(cmd)

            def query(self, cmd):
                z = k["trims"]
                fixed = {":SYST:ERR?": "0", "OUTP?": str(int(self.on)), ":DEBug:FPGA? 13": str(k["open_"]),
                         ":DEBug:FPGA? 86": str(k["zero"]), ":DEBug:FPGA? 87": str(k["zero"]),
                         ":DEBug:FPGA? 15": str(k["features"]), ":DEBug:ILV:D0?": str(k["d0"]),
                         ":DEBug:FPGA? 96": "1" if not (k["lost"] and self.n) else "0",
                         "SYST:CAL:STAT?": f"HZERO,IDLE,{k['result']},100,1", ":SYSTem:TRIM:MESSage?": "as the scope says",
                         ":SYSTem:TRIM:RESults?": ";".join([f"{z[0]},{z[1]},{z[2]},0,0,2,2,-430,{k['image']},{k['flags']}"] * 10),
                         ":DEBug:GATEware:FAULt?": f"{self.state},{self.n}"}
                if cmd in fixed:
                    return fixed[cmd]
                if cmd.startswith(":DEBug:ILV? "):
                    return f"{k['b3'] if cmd.endswith(' 4') else 0},{z[2]}"
                r = re.match(r":DEBug:FPGA\? (\d+)$", cmd)
                return "5" if r and int(r[1]) not in (0, 4, 0x49) else super().query(cmd)

            def measure(self, ch, item):
                return {"AVER": 0.01 if self.on else k["off"], "PKPK": 2.05 if self.on else 0.08}[item]

            @contextlib.contextmanager
            def kept(self, *keys):
                yield {}
                self.write("OUTP OFF")
        s = Scope(gateware)
        with redirect_stdout(io.StringIO()) as out:
            v = gb.after7(args(what=what, file=file, nominal=k["nominal"]), s, sleep=lambda t: None)
        self.assertTrue(s.closed and not s.on)
        return v, out.getvalue()

    def loop(self, age=60):
        gb.LOOP.parent.mkdir(exist_ok=True)
        gb.LOOP.write_text(json.dumps({"time": time.time() - age, "zero": 0x1AF3}))

    def test_shut(self):
        v, text = self.run_with("shut", open_=0x0E)                        # 0 V, but is anything connected?
        self.assertEqual(v, gb.STOP)
        self.assertIn("Gen Out is on CH1", text)
        self.loop(age=7200)
        self.assertEqual(self.run_with("shut", open_=0x0E)[0], gb.STOP)
        self.loop()
        self.assertEqual(self.run_with("shut", open_=0x0E, zero=0x1B0B)[0], gb.STOP)    # not the code it was given
        self.assertEqual(self.run_with("shut", open_=0x0E, zero=0x1B0B, nominal=True)[0], gb.SAME)
        self.assertEqual(self.run_with("shut", open_=0x0E, nominal=True)[0], gb.STOP)
        self.assertEqual(self.run_with("shut", open_=0x0E)[0], gb.SAME)
        self.assertEqual(self.run_with("shut")[0], gb.STOP)                # the group is open: nothing is judged
        self.assertEqual(self.run_with("shut", open_=0x0E, off=0.2)[0], gb.ASK)
        self.assertEqual(self.run_with("shut", open_=0x0E, off=3.5)[0], gb.STOP)

    def test_calibration(self):
        for what in ("zero", "image"):
            self.assertEqual(self.run_with(what)[0], gb.SAME)
            self.assertEqual(self.run_with(what, result="INPUT")[0], gb.STOP)
            self.assertEqual(self.run_with(what, gateware="stock")[0], gb.STOP)
        self.assertEqual(self.run_with("image", image=-420)[0], gb.ASK)
        self.assertEqual(self.run_with("image", flags=11)[0], gb.ASK)

    def test_older_image(self):
        for what in ("zero", "fault"):
            v, text = self.run_with(what, features=0)
            self.assertEqual(v, gb.STOP)
            self.assertIn("older image", text)

    def test_fault(self):
        self.assertEqual(self.run_with("fault")[0], gb.SAME)
        self.assertEqual(self.run_with("fault", recovers=False)[0], gb.STOP)
        self.assertEqual(self.run_with("fault", comes_back=True)[0], gb.STOP)
        v, text = self.run_with("fault", lost=True)
        self.assertEqual(v, gb.STOP)
        self.assertIn("60 0001 -> 0000", text)
        self.assertEqual(self.run_with("fault", off=3.5)[0], gb.STOP)

    def test_stocks_trims_stay(self):
        with tempfile.TemporaryDirectory() as d:
            f = str(Path(d) / "t.json")
            self.assertEqual(self.run_with("trims", file=f)[0], gb.STOP)   # ours runs
            self.assertFalse(Path(f).exists())
            for _ in range(2):
                self.assertEqual(self.run_with("trims", "stock", file=f)[0], gb.SAME)
            for kw in ({"trims": (1, 2, 3)}, {"b3": 3}, {"d0": 0}):
                self.assertEqual(self.run_with("trims", "stock", file=f, **kw)[0], gb.STOP)


class LentScope(Fake):
    """Gen Out on CH1 and the compensation terminal on CH2, as src/gen.c, src/trigout.c and the gateware drive them.
    BROKEN names what doesn't work; TAU is 56's filter. The terminal as measured on 2026-12-20: it falls at once and
    rises RELEASE after its pin lets go, then with RISE (63 %); "board" is that session's image, E4 not inverted."""
    DT = 1e-3           # of the rolling record
    RELEASE, RISE = 1.35e-6, 1.5e-6

    def __init__(self, broken="", tau=5e-3, ch2=True, features=511):
        super().__init__()
        self.broken, self.tau, self.ch2 = broken, tau, ch2
        self.regs |= {0x0F: features, 0x19: 0}
        self.k = {"OUTP": "0", "TRIG:OUTP": "OFF", "TRIG:OUTP:WIDT": "1e-06", "TRIG:OUTP:LEV": "3.3",
                  "TRIG:OUTP:POL": "POS",
                  "TRIG:OUTP:SIGN": "TRIG", "TRIG:EDGE:SOUR": "CHAN1", "SOUR:FREQ": "1000", "SOUR:VOLT": "1"}
        self.errors, self.hist, self.offset, self.amp = [], [0.0] * 8000, 0.0, 0.0
        self.code, self.lo, self.hi, self.up = 0.0, 0.0, 0.0, False
        self.rng, self.given = random.Random(1), False

    # --- Gen Out ---

    def level(self):
        return float(self.k["TRIG:OUTP:LEV"]) * (1.2 if self.broken == "high" else 1)

    def idle(self):
        return self.offset + (self.amp if self.k["TRIG:OUTP:POL"] == "NEG" else -self.amp) / 2

    def ramp(self):
        """A millisecond of gen.c's ramp_poll, for filters of up to 200 ms."""
        self.lo += (self.code - self.lo) / 200
        self.hi += (self.code - self.hi) / 200
        half, lead = self.level() / 2, self.level() / 8
        self.code = min(half, self.lo + lead) if self.up else max(0.0, self.hi - lead)
        self.lo, self.hi = min(self.lo, self.code), max(self.hi, self.code)
        self.amp = 2 * (self.code if self.broken == "together" else self.lo)
        if not self.up and not self.code and self.broken == "stays":
            self.code = self.offset = half

    def wait(self, seconds):
        for _ in range(round(seconds / self.DT)):
            if self.lent() and (self.up or self.code):
                self.ramp()
            elif not self.lent():
                self.code = float(self.k.get("SOUR:VOLT:OFFS", "0")) if self.k["OUTP"] == "1" else 0.0
                self.lo = self.hi = self.amp = 0.0
            self.offset += (self.code - self.offset) * (1 - math.exp(-self.DT / self.tau))
            self.hist.append(self.idle())
        self.hist = self.hist[-8000:]

    def lent(self):
        return self.k["TRIG:OUTP"] == "GEN"

    # --- commands ---

    def refuse(self, k, v):
        on, gen = self.k["OUTP"] == "1", self.k["TRIG:EDGE:SOUR"] == "WGEN"
        return k == "TRIG:OUTP" and v == "GEN" and (gen or on and not self.lent()) or \
            k == "TRIG:EDGE:SOUR" and v == "WGEN" and self.lent() or \
            k in ("TRIG:OUTP:LEV", "TRIG:OUTP:POL") and on and self.lent() and v != self.k[k]

    def write(self, cmd):
        super().write(cmd)
        k, _, v = cmd.partition(" ")
        v = {"ON": "1", "OFF": "0"}.get(v, v) if k != "TRIG:OUTP" else v
        if self.refuse(k, v) and self.broken != "takes":
            self.errors.append('-221,"Settings conflict"')
            return
        if k == "OUTP" and v != self.k["OUTP"] and self.lent():
            self.up = v == "1"
        if k == "TRIG:OUTP" and self.lent() and v != "GEN":
            self.up, self.k["OUTP"] = False, "0"
        if cmd == "TRIG:FORC":
            self.regs[0x19] += 1
            self.forced = True
        self.k[k] = v

    def query(self, cmd):
        if cmd in (":SYST:ERR?", "SYST:ERR?"):
            return self.errors.pop(0) if self.errors else '0,"No error"'
        if cmd == ":DEBug:FPGA? 25" and (self.k["TRIG:EDGE:SOUR"] != "CHAN1" or self.k.get("SOUR:FUNC") == "PULS"):
            self.regs[0x19] += 1        # a signal to trigger on
            self.forced = False
        return self.k[cmd[:-1]] if cmd[:-1] in self.k else super().query(cmd)

    def measure(self, ch, item):
        assert ch == 2
        cycle = self.k["TRIG:OUTP"] == "COMP" and self.k["TRIG:OUTP:SIGN"] == "WAVE"
        f = float(self.k["SOUR:FREQ"]) if cycle else 1000.0
        if not self.ch2 or self.broken == "lost" and self.given:
            return {"FREQ": float("nan"), "PKPK": 0.08}[item]
        self.given = self.given or cycle
        return {"FREQ": f, "PKPK": 3.3 if f < 4e6 else 1.5}[item]

    def record(self, ch):
        yinc, n = 0.5 * 3 / 80, 8000
        if self.k.get("ACQ:ROLL") == "FORC":
            n = round(16 * float(self.k["TIM:SCAL"]) / self.DT)
            dt, t0 = n * self.DT / 8000, 0.0
            v = [self.hist[-n + k * n // 8000] for k in range(8000)]
        else:
            width, at, dt = float(self.k["TRIG:OUTP:WIDT"]), 140e-9, 4e-9
            t0 = -n / 2 * dt
            high = self.level() if ch == 1 else 3.3
            inv = self.k["TRIG:OUTP:POL"] == "NEG"
            ok = self.broken != "silent" and (self.broken != "forced only" or getattr(self, "forced", False))
            v = [high * ((ok and at < t0 + k * dt <= at + width * (1.1 if self.broken == "wide" else 1)) != inv)
                 for k in range(n)]
            if ch == 2:
                v = self.terminal([x > 0 for x in v] if self.broken != "board" else [x == 0 for x in v], dt)
        raw = [min(max(round(x / yinc + self.rng.uniform(-2, 2)) + 48, 0), 255) for x in v]
        return {"xorig": t0, "xinc": dt, "yinc": yinc, "yorg": -80, "yref": 128}, raw

    def terminal(self, want: list[bool], dt: float) -> list[float]:
        """The terminal for the levels its pin asks: low at once, high only RELEASE after the ask, then slowly."""
        out, v, since = [], 3.3 * want[0], 1.0
        for w in want:
            since = since + dt if w else 0.0
            v = 0.0 if since < self.RELEASE and not (w and v > 0) else v + (3.3 - v) * (1 - math.exp(-dt / self.RISE))
            out.append(v)
        return out

    @contextlib.contextmanager
    def kept(self, *keys):
        yield {}
        self.write("OUTP OFF")


class TrgOut(unittest.TestCase):
    def run_with(self, **kw):
        s = LentScope(**kw)
        with tempfile.TemporaryDirectory() as d, mock.patch.object(gb, "OUT", Path(d)), redirect_stdout(io.StringIO()) as out:
            v = gb.trgout(args(), s, sleep=s.wait)
            s.kept_files = sorted(p.name for p in Path(d).iterdir())
        self.assertTrue(s.closed and s.k["OUTP"] == "0" and s.k["TRIG:OUTP"] == "OFF", out.getvalue())
        back = [s.k[f"TRIG:OUTP:{k}"] for k in ("WIDT", "LEV", "POL", "SIGN")]
        self.assertEqual(back, ["1e-06", "3.3", "POS", "TRIG"])
        return v, out.getvalue(), s

    def test_good(self):
        v, text, s = self.run_with()
        self.assertEqual(v, gb.SAME, text)
        tau = float(re.search(r"filter: ([\d.]+) ms", text)[1])
        self.assertTrue(4 < tau < 6, tau)
        self.assertIn("the pulse comes 14", text)

    def test_one_probe(self):
        v, text, _ = self.run_with(ch2=False)
        self.assertEqual(v, gb.ASK)
        self.assertNotIn("FAIL", text)

    def test_outside_stops_at_once(self):
        v, text, s = self.run_with(broken="high")
        self.assertEqual(v, gb.STOP)
        self.assertIn("OWNER", text)
        self.assertEqual(s.sent.count("OUTP ON"), 2 + ("TRIG:OUTP:LEV 2.5" in s.sent) * 2)
        self.assertNotIn("TRIG:OUTP:LEV 3.3", s.sent[:-8])          # 1.8 V shows it, or 2.5

    def test_filter(self):
        self.assertEqual(self.run_with(tau=60e-3)[0], gb.SAME)
        v, text, s = self.run_with(tau=180e-3)      # no ramp is tried
        self.assertEqual(v, gb.STOP, text)
        self.assertNotIn("coming on", text)
        self.assertNotEqual(self.run_with(broken="together", tau=90e-3)[0], gb.SAME)

    def test_each_fails(self):
        for broken in ("stays", "takes", "silent", "wide", "lost"):
            with self.subTest(broken=broken):
                v, text, _ = self.run_with(broken=broken)
                self.assertEqual(v, gb.STOP, text)

    def test_board_inverts(self):  # session 4: the terminal idled high and fell for 3.4 us; inverted, no pulse at all
        v, text, s = self.run_with(broken="board")
        self.assertEqual(v, gb.STOP, text)
        self.assertIn("the terminal's pulse, inverted: none", text)

    def test_forced_only(self):  # the bench's 2026-12-20: forced pulses, none after a real trigger
        v, text, s = self.run_with(broken="forced only")
        self.assertEqual(v, gb.STOP, text)
        self.assertIn("never above 1.65 V", text)
        self.assertIn("trgout-gen-out.csv", s.kept_files)

    def test_refused(self):
        v, _, s = self.run_with(features=255)
        self.assertEqual(v, gb.STOP)
        self.assertNotIn("OUTP ON", s.sent)


class Levels(unittest.TestCase):
    """Stage 1.3's levels check: levels made on the spot; a level or a way of driving that differs STOPs."""

    def run_with(self, unit_rows):
        ref_rows = ["A1,x,out,NONE,0,steady,,", "T13,x,out,NONE,0,clock,,"]
        head = "# made here\nball,signal,stock,pull,level,how,high,note\n"

        def fake(script, image, *extra):
            rows = unit_rows if Path(image).name == "unit.bin" else ref_rows
            Path(extra[1]).write_text(head + "\n".join(rows) + "\n")
            return 0, ""
        keep, gb.run_tool = gb.run_tool, fake
        try:
            with tempfile.TemporaryDirectory() as d, redirect_stdout(io.StringIO()) as out:
                v = gb.levels_check(Path(d) / "unit.bin", Path(d) / "ref.bin", Path(d))
            return v, out.getvalue()
        finally:
            gb.run_tool = keep

    def test_levels(self):
        self.assertEqual(self.run_with(["A1,x,out,NONE,0,steady,,", "T13,x,out,NONE,0,clock,,"])[0], gb.SAME)
        v, text = self.run_with(["A1,x,out,NONE,0,steady,,", "T13,x,out,NONE,0,write,,"])   # T13 from AA bit 0
        self.assertEqual(v, gb.STOP)
        self.assertIn("T13: V8 ('0', 'clock'), this ('0', 'write')", text)
        self.assertEqual(self.run_with(["A1,x,out,NONE,1,steady,,", "T13,x,out,NONE,0,clock,,"])[0], gb.STOP)

if __name__ == "__main__":
    unittest.main()
