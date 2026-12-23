#!/usr/bin/env python3
"""WAV:VIEW? (the screen readout as a live view) against the trigger and the record, on the loopback (Gen Out -> CH1).

    viewcheck.py [--ble [NAME]] [--edge]

A square on CH1, triggered on its rising edge: at each timebase and horizontal position the view's crossing of the
trigger level nearest t = 0 must lie within a column of 0 (under stock's gateware at 50 ns/div up to 2.2 before it),
and its levels must match the record's (WAV:DATA?) within 20 mV (ours 30: its columns hold every sample's noise).
Also times WAV:VIEW? against WAV:FRAM?. The window is set past the screen, so the view is the 300
columns drawn. Settings and the generator are put back.

--edge measures instead, without a verdict: the crossing in columns and ns at 20, 50 and 100 ns/div, against the
position (nine columns), then against the trigger level on the rising and the falling edge. What each says:
docs/internals.md, "The edge at 50 ns/div".
Run in this repo's .venv with the scope on the open firmware.
"""
import argparse
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
KEYS = ("TIM:SCAL", "TIM:OFFS", "CHAN1:SCAL", "CHAN1:PROB", "CHAN1:OFFS", "CHAN1:COUP", "CHAN2:DISP",
        "TRIG:EDGE:SOUR", "TRIG:EDGE:SLOP",
        "TRIG:EDGE:LEV", "TRIG:SWE", "WAV:STAR", "WAV:STOP", "SOUR:FUNC", "SOUR:FREQ", "SOUR:VOLT", "OUTP")
EARLY_TB = 50e-9    # stock triggers at a sample, 4 ns or two columns there: the crossing is 0-2 columns early
fails = 0


def check(name, ok, got):
    global fails
    fails += not ok
    print(f"{'ok  ' if ok else 'FAIL'} {name}: {got}")


def parse_frame(b: bytes):
    """WAV:FRAM?/VIEW? payload: 'seq,n' line, n preamble lines, then the bytes of each channel."""
    lines, at = [], 0
    for _ in range(1 + int(b[:b.index(b"\n")].split(b",")[1])):
        e = b.index(b"\n", at)
        lines.append(b[at:e].decode())
        at = e + 1
    out = []
    for ln in lines[1:]:
        f = ln.split(",")
        typ, pts, xinc, xorig, yinc, yorg = int(f[2]), int(f[3]), float(f[5]), float(f[6]), float(f[8]), float(f[9])
        n = pts * (2 if typ == 1 else 1)
        raw = np.frombuffer(b[at:at + n], np.uint8).astype(float)
        at += n
        v = (raw - yorg - 128) * yinc
        out.append((f[0], typ, xinc, xorig, v.reshape(-1, 2) if typ == 1 else v))
    return out


def crossing(mid, level, xinc, xorig, rising=True):
    """Where the view crosses LEVEL nearest t = 0, interpolated, in columns after it; None without a crossing."""
    d = (mid - level) * (1 if rising else -1)
    up = np.where((d[:-1] < 0) & (d[1:] >= 0))[0]
    if not len(up):
        return None
    c = xorig / xinc + up + d[up] / (d[up] - d[up + 1])
    return float(c[np.argmin(abs(c))])


def crossings(s, level, rising=True, n=8):
    """(median, spread) in columns over N views, and the column in seconds."""
    got, xinc = [], float("nan")
    for _ in range(n):
        (_, _, xinc, xorig, mm), = parse_frame(s.query_ieee("WAV:VIEW? 300", 3000))
        c = crossing(mm.mean(axis=1), level, xinc, xorig, rising)
        if c is not None:
            got.append(c)
    return (float(np.median(got)), float(np.ptp(got)), xinc) if got else (float("nan"), 0.0, xinc)


def edge(s):
    """The crossing against the position and the level. The generator runs on the ADC's clock, so every edge meets the
    sample grid alike; the level moves the crossing along the edge, and so across the grid."""
    s.write("SOUR:FREQ 5e6")
    for tb in (20e-9, 50e-9, 100e-9):
        s.write(f"TIM:SCAL {tb}")
        for what, steps in (("position, columns", range(-4, 5)), ("rising, level mV", range(-296, 297, 37)),
                            ("falling, level mV", range(-296, 297, 37))):
            level, rising = 0.2, not what.startswith("falling")
            s.write(f"TRIG:EDGE:SLOP {'POS' if rising else 'NEG'}")
            s.write("TIM:OFFS 0")
            s.write("TRIG:EDGE:LEV 0.2")
            all_ns = []
            print(f"{tb * 1e9:g} ns/div, {what}:")
            for k in steps:
                if what.startswith("position"):
                    s.write(f"TIM:OFFS {k * tb / 25:.4g}")
                else:
                    level = k / 1000
                    s.write(f"TRIG:EDGE:LEV {level}")
                time.sleep(0.4)
                col, spread, xinc = crossings(s, level, rising)
                w = s.query(":DEBug:WINDow?").split(",")
                all_ns.append(col * xinc * 1e9)
                print(f"  {k:+5d}  {col:+.2f} columns  {all_ns[-1]:+.2f} ns  (spread {spread:.2f})  "
                      f"15 {w[6]}, 22 {w[1]}, 24 {w[8]}")
            if not np.all(np.isnan(all_ns)):
                print(f"  {np.nanmin(all_ns):+.2f} to {np.nanmax(all_ns):+.2f} ns, mean {np.nanmean(all_ns):+.2f}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ble", nargs="?", const="HDS25S", help="through the BLE bridge (its name, default HDS25S)")
    ap.add_argument("--edge", action="store_true", help="measure the crossing against position and level, no verdict")
    a = ap.parse_args()
    sys.path.append(str(HERE / "host"))
    import hds25s  # noqa: E402
    s = hds25s.HDS25S(ble=a.ble) if a.ble else hds25s.HDS25S()
    with s.kept(*KEYS):
        for c in ("SOUR:FUNC SQU", "SOUR:VOLT 1", "OUTP ON", "CHAN2:DISP OFF", "CHAN1:PROB 1", "CHAN1:SCAL 0.2",
                  "CHAN1:OFFS 0", "CHAN1:COUP DC", "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:SLOP POS", "TRIG:EDGE:LEV 0.2",
                  "TRIG:SWE AUTO", "WAV:STAR 1", "WAV:STOP 8000", "RUN"):  # a window past the screen: the columns
            s.write(c)
        if a.edge:
            edge(s)
            return
        fh = (s.query(":SYST:GATE:INFO?").split(",") + [""])[1] == "freehds"
        tol = 0.03 if fh else 0.02
        for freq, tb, offs_div in ((5e6, 20e-9, 0), (5e6, 50e-9, 0), (2e6, 100e-9, 0), (2e6, 200e-9, 2), (200e3, 1e-6, 0),
                                  (200e3, 2e-6, -3), (20e3, 20e-6, 1), (2e3, 100e-6, 0), (200, 1e-3, 0)):
            s.write(f"SOUR:FREQ {freq}")
            s.write(f"TIM:SCAL {tb}")
            s.write(f"TIM:OFFS {offs_div * tb}")
            time.sleep(0.6)
            off, spread, _ = crossings(s, 0.2)
            check(f"{tb * 1e6:g} us/div, offset {offs_div} div: rising crossing at t=0",
                  (-2.2 if tb == EARLY_TB and not fh else -1.0) <= off <= 1.0,
                  f"{off:+.2f} columns (spread {spread:.2f})")
            (*_, mm), = parse_frame(s.query_ieee("WAV:VIEW? 300", 3000))
            r = s.waveform(1)[1]
            hi_v, lo_v = np.percentile(mm[:, 1], 90), np.percentile(mm[:, 0], 10)
            hi_r, lo_r = np.percentile(r, 90), np.percentile(r, 10)
            check("  levels against the record", abs(hi_v - hi_r) < tol and abs(lo_v - lo_r) < tol,
                  f"view {lo_v:.3f}/{hi_v:.3f} V, record {lo_r:.3f}/{hi_r:.3f} V")
        for q in ("WAV:VIEW? 300", "WAV:FRAM?"):
            ts = []
            for _ in range(10):
                t0 = time.perf_counter()
                s.query_ieee(q, 3000)
                ts.append((time.perf_counter() - t0) * 1000)
            print(f"     {q}: median {sorted(ts)[5]:.1f} ms")
    print(f"{fails} check(s) failed" if fails else "all checks passed")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
