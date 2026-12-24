"""The on-scope checks give every setting back on every exit, against a model of the scope's settings: volts are at the
probe tip, so a scale set before its probe factor comes back ten times out (an HDS242S left at 100 V/div, 2026-12-19)."""
import contextlib
import io
import struct
import sys
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools/host")]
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
                  "CHAN1:COUP": "AC", "CHAN2:DISP": "1", "TRIG:EDGE:SOUR": "CHAN2", "TRIG:EDGE:SLOP": "NEG",
                  "TRIG:SWE": "NORM", "SOUR:FUNC": "SIN", "SOUR:ARB:WAVE": "LOG", "SOUR:FREQ": "1234", "SOUR:VOLT": "4",
                  "SOUR:VOLT:OFFS": "0.2", "OUTP:LOAD": "INF", "OUTP": "0", ":SAVe:SHOT:SINGle": "0", "MEAS:SHOW": "FREQ",
                  "MEAS:SOUR": "CHAN1", "MEAS:DISP": "0", "DISP:CONT TIMECURSORS": "0"} | over
        self.range, self.probe, self.pos, self.level = 6, 10, 25, 10  # 1 V/div at the input: 10 V/div at 10X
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
                self.out.append(b"#3160" + struct.pack("<3I", 0, self.ms, self.ms).ljust(160, b"\0") + b"\n")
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
    def run_check(self, module, model, *argv):
        """main() against the model, ended wherever the model or the missing waveform ends it."""
        real = hds25s.HDS25S
        with mock.patch.object(hds25s, "HDS25S", lambda *a, **k: real(link=model, lock=False)), \
                mock.patch.object(sys, "argv", ["check", *argv]), mock.patch("time.sleep"), \
                contextlib.redirect_stdout(io.StringIO()) as said:
            try:
                module.main()
            except (Stop, SystemExit, hds25s.HDS25SError, ValueError, IndexError, KeyError):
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
                                 (openosc_scpi_check, "KEY MODE", ())):
            for over in ({}, {"SYST:MODE": "GEN"}, {"TRIG:STAT": "STOP"}):
                with self.subTest(module.__name__, at=at, **over):
                    m = Model(at, **over)
                    before = m.state()
                    self.run_check(module, m, *argv)
                    self.assertIsNone(m.die_at, "the check never got there")
                    self.assertEqual(m.state(), before)

    def test_says_what_was_not_taken(self):
        m = Model()
        s = hds25s.HDS25S(link=m, lock=False)
        with mock.patch("time.sleep"), self.assertRaisesRegex(hds25s.HDS25SError, "not given back: TIM:SCAL is 1, was 0.0002"):
            with s.kept("TIM:SCAL"):
                s.write("TIM:SCAL 1")
                m.put = lambda k, a: None


if __name__ == "__main__":
    unittest.main()
