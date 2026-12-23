"""viewcheck.py's crossing, on a modelled edge: a view whose trigger is taken at a sample, as a digital trigger may."""
import contextlib
import io
import re
import sys
import unittest
from pathlib import Path
from unittest import mock

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools/host")]
import viewcheck  # noqa: E402

RISE, SAMPLE = 30e-9, 4e-9


class Scope:
    """5 MHz, +-0.5 V, linear edges of RISE, the sample grid fixed against them (PHASE); the trigger is the first sample
    past the level, or exactly the crossing with QUANT off. CONST seconds move the view, as a delay table's error would."""

    def __init__(self, quant=True, phase=1.3e-9, const=0.0):
        self.quant, self.phase, self.const = quant, phase, const
        self.tb, self.offs, self.level, self.rising = 50e-9, 0.0, 0.2, True

    def write(self, c):
        k, _, a = c.partition(" ")
        if k == "TIM:SCAL":
            self.tb = float(a)
        elif k == "TIM:OFFS":
            self.offs = float(a)
        elif k == "TRIG:EDGE:LEV":
            self.level = float(a)
        elif k == "TRIG:EDGE:SLOP":
            self.rising = a == "POS"

    def query(self, c):
        return "0,-137,1,300,8000,0,4030,4034,0,39547"

    def query_ieee(self, c, timeout_ms=None):
        t_x = RISE * self.level * (1 if self.rising else -1)  # the edge crosses 0 V at 0
        trig = np.ceil((t_x - self.phase) / SAMPLE) * SAMPLE + self.phase if self.quant else t_x
        col = self.tb / 25
        x0 = -(150 - round(self.offs / col)) * col
        t = (trig - self.const + x0 + np.arange(300) * col + 50e-9) % 200e-9 - 50e-9
        v = np.where(t < 50e-9, np.clip(t / RISE, -0.5, 0.5), np.clip(-(t - 100e-9) / RISE, -0.5, 0.5))
        v = np.where(t > 150e-9, np.clip((t - 200e-9) / RISE, -0.5, 0.5), v) * (1 if self.rising else -1)
        raw = np.repeat(np.round(v / 0.0075) + 128, 2).astype(np.uint8)
        return f"1,1\nCHAN1,0,1,300,1,{col:.9E},{x0:.9E},0,7.5E-3,0,128\n".encode() + raw.tobytes()


class Crossing(unittest.TestCase):
    def test_exact_trigger_is_at_zero(self):
        for rising in (True, False):
            s = Scope(quant=False)
            s.rising = rising
            for s.tb in (20e-9, 50e-9, 100e-9):
                col, spread, xinc = viewcheck.crossings(s, 0.2, rising)
                self.assertLess(abs(col * xinc), 0.2e-9)  # a count of the view is 0.23 ns on this edge
                self.assertEqual(spread, 0)

    def test_no_crossing(self):
        self.assertIsNone(viewcheck.crossing(np.zeros(300), 0.2, 2e-9, -300e-9))
        self.assertTrue(np.isnan(viewcheck.crossings(Scope(), 0.9)[0]))

    def edge(self, scope):
        with mock.patch("time.sleep"), contextlib.redirect_stdout(io.StringIO()) as said:
            viewcheck.edge(scope)
        return [tuple(map(float, m)) for m in re.findall(r"([+-][\d.]+) to ([+-][\d.]+) ns, mean ([+-][\d.]+)", said.getvalue())]

    def test_edge_tells_a_grid_from_a_constant(self):
        """A trigger at samples: steady with the position, up to a sample early with the level. A delay: the same for all."""
        rows = self.edge(Scope())
        self.assertEqual(len(rows), 9)
        for i, (lo, hi, mean) in enumerate(rows):
            if i % 3 == 0:
                self.assertLess(hi - lo, 0.3)
            else:
                self.assertTrue(-4.3 < lo < -3 and -1 < hi < 0.3, (lo, hi))
        for lo, hi, mean in self.edge(Scope(quant=False, const=-2.5e-9)):
            self.assertTrue(hi - lo < 0.5 and abs(mean + 2.5) < 0.3, (lo, hi, mean))


if __name__ == "__main__":
    unittest.main()
