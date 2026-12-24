#!/usr/bin/env python3
"""tools/gencheck.py's fit on synthetic records: each shape found at any phase with its gain and offset, and a shape
played upside down, backwards or in place of its mirror refused."""
import sys
from pathlib import Path

try:
    import numpy as np
except ImportError:
    print("test_gencheck skipped: no numpy")
    sys.exit(0)

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import gencheck as g  # noqa: E402

fails = 0


def check(name, ok, got):
    global fails
    fails += not ok
    print(f"{'ok  ' if ok else 'FAIL'} {name}: {got}")


def record(table, phase, gain=3.5):
    """A record as gencheck takes it: 3.2 periods in 8000 samples, 8 bits, a count of noise."""
    t = np.arange(8000) * 4e-7 - 1.6e-3
    v = gain * table[((t * g.FREQ + phase) % 1.0 * g.N).astype(int)] - gain / 2
    return t, np.round(v / 0.01875 + np.random.default_rng(1).integers(-1, 2, 8000)) * 0.01875


def passes(t, v, table):
    r, gain, off = g.fit(t, v, table)
    return r <= 0.03 and abs(gain - g.AMP) <= 0.06 * g.AMP, f"residual {100 * r:.1f} %, gain {gain:+.3f}, offset {off:+.3f}"


tables = dict(zip(g.SHAPES, g.genwave_tables()))
for k, (name, tab) in enumerate(tables.items()):
    ok, got = passes(*record(tab, 0.07 + 0.13 * k), tab)
    check(name, ok, got)
up, down, rise = tables["STAIRUP"], tables["STAIRDN"], tables["EXPRISE"]
for name, played, want in (("a falling staircase for a rising one", down, up), ("a rising one for a falling one", up, down),
                           ("a rising staircase upside down", 1 - up, up), ("an exponential upside down", 1 - rise, rise),
                           ("an exponential backwards", rise[::-1], rise)):
    ok, got = passes(*record(played, 0.4), want)
    check(f"refused: {name}", not ok, got)
print(f"{fails} failed" if fails else "all passed")
sys.exit(1 if fails else 0)
