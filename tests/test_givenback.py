"""The on-scope checks give every setting back on every exit, against a model of the scope's settings: volts are at the
probe tip, so a scale set before its probe factor comes back ten times out (an HDS242S left at 100 V/div, 2026-12-19)."""
import contextlib
import io
import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools/host")]
import buildbench  # noqa: E402
import gencheck  # noqa: E402
import hds25s  # noqa: E402
import openosc_scpi_check  # noqa: E402
import respcheck  # noqa: E402
import singlesave_check  # noqa: E402
import stopcheck  # noqa: E402
import viewcheck  # noqa: E402

RANGES = (0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10)  # V/div at the input
LIMIT = {"INF": 5.0, "50": 2.5}  # the generator's largest Vpp by OUTP:LOAD


class Stop(Exception):
    pass


class Model:
    """A link to a scope that keeps settings as src/zoyi_scpi.c and src/gen.c do: CHAN:SCAL, :OFFS and the level are
    volts at the probe tip, SING starts the acquisition, TRIG:SWE alone doesn't, a position or scale needs it running."""
    binary = True

    def __init__(self, die_at=None, **over):
        self.v = {"SYST:MODE": "SCOP", "TRIG:STAT": "AUTO", "TIM:SCAL": "0.0002", "TIM:OFFS": "0.0001",
                  "CHAN1:COUP": "AC", "CHAN2:DISP": "1", "TRIG:EDGE:SOUR": "CHAN2",
                  "TRIG:SWE": "NORM", "SOUR:FUNC": "SIN", "SOUR:ARB:WAVE": "LOG", "SOUR:FREQ": "1234", "SOUR:VOLT": "4",
                  "SOUR:VOLT:OFFS": "0.2", "OUTP:LOAD": "INF", "OUTP": "0", ":SAVe:SHOT:SINGle": "0", "MEAS:SHOW": "FREQ",
                  "MEAS:SOUR": "CHAN1", "MEAS:DISP": "0", "DISP:CONT TIMECURSORS": "0",
                  "TRIG:EDGE:SLOP": "NEG", "FUNC": '"VOLT"'} | over
        self.range, self.probe, self.pos, self.level = 6, 10, 25, 10  # 1 V/div at the input: 10 V/div at 10X
        self.menu = 0  # status.ui_state
        self.die_at, self.lines, self.out, self.ms = die_at, [], [], 0

    def state(self):
        return dict(self.v), self.range, self.probe, self.pos, self.level

    def ask(self, k):
        vdiv = RANGES[self.range] * self.probe
        volts = {"CHAN1:SCAL": vdiv, "CHAN1:PROB": self.probe, "CHAN1:OFFS": self.pos / 25 * vdiv,
                 "TRIG:EDGE:LEV": self.level / 25 * vdiv}
        return f"{volts[k]:g}" if k in volts else self.v.get(k)

    def put(self, k, a):
        vdiv, running = RANGES[self.range] * self.probe, self.v["TRIG:STAT"] != "STOP"
        if k in ("RUN", "STOP"):
            self.v["TRIG:STAT"] = "AUTO" if k == "RUN" else "STOP"
        elif k == "SING":
            self.v["TRIG:SWE"], self.v["TRIG:STAT"] = "SING", "WAIT"
        elif k == "CHAN1:PROB":
            self.probe = int(a)
        elif k == "CHAN1:SCAL":
            want = float(a) / self.probe
            if running:
                self.range = min(range(10), key=lambda r: max(RANGES[r] / want, want / RANGES[r]))
        elif k == "CHAN1:OFFS":
            if running:
                self.pos = round(float(a) / vdiv * 25)
        elif k == "TRIG:EDGE:LEV":
            self.level = round(float(a) / vdiv * 25)
        elif k == "SOUR:VOLT" and float(a) > LIMIT[self.v["OUTP:LOAD"]]:
            pass
        elif k == "SOUR:FREQ":
            self.v[k] = f"{float(a):g}"
        elif k in self.v:
            self.v[k] = {"ON": "1", "OFF": "0", "CHANnel1": "CHAN1", "BOTH": "BOTH"}.get(a, a)
            if k == "OUTP:LOAD":
                self.v["SOUR:VOLT"] = f"{min(float(self.v['SOUR:VOLT']), LIMIT[a]):g}"

    def write(self, data, timeout_ms, response=True):
        line = data.decode().strip()
        self.lines.append(line)
        if self.die_at and self.die_at in line:
            self.die_at = None
            raise Stop(line)
        k, _, a = line.partition(" ")
        if k == "DISP:CONT" or k == "DISP:CONT?":
            k = "DISP:CONT TIMECURSORS" + ("?" if k[-1] == "?" else "")
            a = a.partition(",")[2]
        if k.endswith("?"):
            if k == ":DEBug:STATus?":
                self.ms += 1000
                self.out.append(b"#3160" + struct.pack("<3I", 0, self.ms, self.ms).ljust(0x8C, b"\0") + struct.pack("<I", self.menu) + bytes(16) + b"\n")
                return
            r = {"*IDN?": "FreeHDS,HDS25S,S,1", ":SAVe:SHOT:STATus?": "state=idle,saves=3", "SYST:ERR?": '0,"No error"'}.get(k) or self.ask(k[:-1]) or "0"
            self.out.append(r.encode() + b"\n")
        else:
            self.put(k, a)

    def reply(self, timeout_ms):
        if not self.out:
            raise TimeoutError
        return self.out.pop(0)

    more = reply

    def drain(self):
        self.out.clear()

    def close(self):
        pass


class GivenBack(unittest.TestCase):
    def run_check(self, module, model, *argv, end=(Stop, SystemExit, hds25s.HDS25SError, ValueError, IndexError, KeyError)):
        """main() against the model, ended wherever the model or the missing waveform ends it."""
        real = hds25s.HDS25S
        with mock.patch.object(hds25s, "HDS25S", lambda *a, **k: real(link=model, lock=False)), \
                mock.patch.object(sys, "argv", ["check", *argv]), mock.patch("time.sleep"), \
                contextlib.redirect_stdout(io.StringIO()) as said:
            try:
                module.main()
            except end:
                pass
        return said.getvalue()

    def test_every_check_every_exit(self):
        cases = ((viewcheck, "WAV:VIEW"), (viewcheck, "SOUR:FREQ 5"), (viewcheck, "CHAN1:OFFS 0"),
                 (stopcheck, "WAV:DATA"), (stopcheck, "STOP"), (stopcheck, "CHAN1:OFFS 0"),
                 (gencheck, "CHAN1:OFFS 0"), (gencheck, "PKPK"), (gencheck, "WAV:PRE"))
        for module, at in cases:
            for over in ({}, {"TRIG:STAT": "STOP"}, {"SYST:MODE": "DMM"}, {"OUTP": "1"}, {"TRIG:SWE": "SING"}):
                with self.subTest(module.__name__, at=at, **over), mock.patch.object(gencheck, "genwave_tables", lambda: [None] * 14):
                    m = Model(at, **over)
                    before = m.state()
                    self.run_check(module, m)
                    self.assertIsNone(m.die_at, "the check never got there")
                    self.assertEqual(m.state(), before)

    def test_load_before_amplitude(self):
        """4 Vpp fits a High-Z load only: the load goes back first."""
        with mock.patch.object(gencheck, "genwave_tables", lambda: [None] * 14):
            m = Model("PKPK")
            before = m.state()
            self.run_check(gencheck, m, "--load", "50")
            self.assertEqual(m.state(), before)

    def test_small_checks(self):
        for module, at, argv in ((singlesave_check, "TRIG:FORC", ()), (singlesave_check, ":SAVe:SHOT:STATus", ()),
                                 (respcheck, "MEAS:SOUR CHANnel1", ("--heavy", "one")), (respcheck, "TRIG:EDGE:LEV 4.1", ()),
                                 (respcheck, "DEBug:STATus", ("--heavy", "both")), (openosc_scpi_check, "SYST:CAP", ()),
                                 (respcheck, "TIM:SCAL 1", ("--loop", "TIM:SCAL 1", "TIM:SCAL 2")),
                                 (respcheck, "CHAN1:SCAL 20", ("--loop", "CHAN1:SCAL 10", "CHAN1:SCAL 20")),
                                 (respcheck, "STOP", ("--loop", "RUN", "STOP")),
                                 (openosc_scpi_check, "KEY MODE", ())):
            for over in ({}, {"SYST:MODE": "GEN"}, {"TRIG:STAT": "STOP"}):
                with self.subTest(module.__name__, at=at, **over):
                    m = Model(at, **over)
                    before = m.state()
                    self.run_check(module, m, *argv)
                    self.assertIsNone(m.die_at, "the check never got there")
                    self.assertEqual(m.state(), before)

    def test_loop_and_hold_refusals(self):
        """Nothing is sent but queries where a pair would wear the scope or can't be put back."""
        dmm = {"SYST:MODE": "DMM"}
        cases = ((("--loop", "CHAN1:SCAL 2", "CHAN1:SCAL 5"), {}, "one side"),     # 200 and 500 mV/div at the input, 10X
                 (("--loop", "CHAN1:SCAL 1", "CHAN1:SCAL 2000mV"), {}, "one side"),  # the present 10 V/div is across
                 (("--loop", "TIM:SCAL 1", "TIM:OFFS 1"), {}, "one command"), (("--loop", "OUTP ON", "OUTP OFF"), {}, "takes one of"),
                 (("--loop", "TIM:SCAL 1;OUTP ON", "TIM:SCAL 2"), {}, "takes one of"),
                 (("--loop", "SYST:MODE DMM", "SYST:MODE SCOP"), {}, "start on the meter"),
                 (("--loop", "SYST:MODE DMM", "SYST:MODE SCOP"), dmm | {"FUNC": '"CURR"'}, "is in DCA"),
                 (("--loop", "SYST:MODE DMM", "SYST:MODE SCOP"), dmm | {"FUNC": '"VOLT AC"', "FUNC2": '"FREQ"'}, "is in FREQ"),
                 (("--hold", "UP"), {}, "CH2 off"), (("--hold", "UP"), {"CHAN2:DISP": "0", "DISP:CONT TIMECURSORS": "1"}, "cursors"),
                 (("--hold", "UP"), {"CHAN2:DISP": "0", "menu": 1}, "menu"))
        for argv, over, why in cases:
            with self.subTest(argv, **over):
                m = Model(**over)
                m.menu = m.v.pop("menu", 0)
                before = m.state()
                with self.assertRaisesRegex(SystemExit, why):
                    self.run_check(respcheck, m, *argv, end=(Stop,))
                self.assertEqual(m.state(), before)
                changes = [c for c in m.lines if "?" not in c and c not in ("RUN", "STOP", "CHAN1:SCAL 10", "CHAN1:OFFS 10", "TRIG:EDGE:LEV 4", "TIM:SCAL 0.0002", "TIM:OFFS 0.0001")]
                self.assertEqual(changes, [])

    def test_hold_and_screens(self):
        m = Model("KEY LEFT", **{"CHAN2:DISP": "0"})
        before = m.state()
        self.run_check(respcheck, m, "--hold", "RIGHT")
        self.assertIsNone(m.die_at)
        self.assertEqual(m.state(), before)
        m = Model(**{"SYST:MODE": "DMM"})
        with mock.patch("time.sleep") as nap:
            real = hds25s.HDS25S(link=m, lock=False)
            respcheck.loop(real, None, ["SYST:MODE SCOP", "SYST:MODE DMM"])
        self.assertEqual(m.lines.count("SYST:MODE DMM"), 6)  # five turns, and given back
        self.assertEqual(sum(c.args[0] >= 1.5 for c in nap.call_args_list), 11)
        self.assertEqual(m.v["SYST:MODE"], "DMM")

    def test_buildbench(self):
        for at in (None, "KEY LEFT", "TIM:SCAL 1ms", "MEAS:SOUR BOTH"):
            with self.subTest(at), tempfile.TemporaryDirectory() as d:
                m = Model(at, **{"SYST:MODE": "DMM", "CHAN2:DISP": "0"})
                m.ms = 30000
                before = m.state()
                said = self.run_check(buildbench, m, "one", "--dir", d, end=(Stop,))
                self.assertIsNone(m.die_at)
                self.assertEqual(m.state(), before)
                self.assertEqual(len(list(Path(d).glob("*.json"))), at is None)
                self.assertEqual("scope, arrow held: loop /s" in said and "STOP: ms" in said, at is None)

    def test_buildbench_waits(self):
        """Silent for 12 s before the first change after an install, and at the end whatever ended it: settings are
        stored only after quiet seconds (an install straight after a run lost two, HDS242S, 2026-12-25)."""
        for at in (None, "MEAS:SOUR BOTH"):
            for install in (False, True):
                with self.subTest(at, install=install), tempfile.TemporaryDirectory() as d:
                    m, waits = Model(at, **{"SYST:MODE": "DMM", "CHAN2:DISP": "0"}), []
                    app = Path(d) / "app.bin"
                    app.write_bytes(b"x")
                    with mock.patch.object(buildbench, "settle", lambda why: waits.append(len(m.lines))), \
                            mock.patch("oscupdate.update") as put:
                        self.run_check(buildbench, m, "one", "--dir", d, *(("--install", str(app)) if install else ()), end=(Stop,))
                    self.assertEqual(put.called, install)
                    self.assertEqual(len(waits), 1 + install)
                    self.assertEqual(waits[-1], len(m.lines))  # nothing sent after it
                    if install:
                        self.assertFalse([c for c in m.lines[:waits[0]] if "?" not in c])
                    if at is None:
                        singles = json.loads((Path(d) / "one.json").read_text())["singles"]
                        self.assertEqual({k: len(v) for k, v in singles.items()}, {"SYST:MODE SCOP: ms": 5, "SYST:MODE DMM: ms": 5})
        m = Model()  # not on the meter screen: refused before anything moved, no wait
        with mock.patch.object(buildbench, "settle") as wait, self.assertRaises(SystemExit):
            m.ms = 30000
            self.run_check(buildbench, m, "one", end=(Stop,))
        wait.assert_not_called()

    def test_says_what_was_not_taken(self):
        m = Model()
        s = hds25s.HDS25S(link=m, lock=False)
        with mock.patch("time.sleep"), self.assertRaisesRegex(hds25s.HDS25SError, "not given back: TIM:SCAL is 1, was 0.0002"):
            with s.kept("TIM:SCAL"):
                s.write("TIM:SCAL 1")
                m.put = lambda k, a: None


if __name__ == "__main__":
    unittest.main()
