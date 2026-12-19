#!/usr/bin/env python3
"""WAV:VIEW? (the screen readout as a live view) against the trigger and the record, on the loopback (Gen Out -> CH1).

    viewcheck.py [--ble [NAME]]

A square on CH1, triggered on its rising edge: at each timebase and horizontal position the view's crossing of the
trigger level nearest t = 0 must lie within a column of 0, and its levels must match the record's (WAV:DATA?) within
a division's tenth. Also times WAV:VIEW? against WAV:FRAM?. Settings and the generator are put back.
Run in this repo's .venv with the scope on the open firmware.
"""
import argparse
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
KEYS = ("TIM:SCAL", "TIM:OFFS", "CHAN1:SCAL", "CHAN1:PROB", "CHAN1:OFFS", "CHAN2:DISP", "TRIG:EDGE:SOUR", "TRIG:EDGE:SLOP",
        "TRIG:EDGE:LEV", "TRIG:SWE", "SOUR:FUNC", "SOUR:FREQ", "SOUR:VOLT", "OUTP")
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


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ble", nargs="?", const="HDS25S", help="through the BLE bridge (its name, default HDS25S)")
    a = ap.parse_args()
    sys.path.append(str(HERE / "host"))
    import hds25s  # noqa: E402
    s = hds25s.HDS25S(ble=a.ble) if a.ble else hds25s.HDS25S()
    s.write("SYST:MODE SCOP")
    time.sleep(0.3)
    was = {k: s.query(k + "?") for k in KEYS}
    try:
        for c in ("SOUR:FUNC SQU", "SOUR:VOLT 1", "OUTP ON", "CHAN2:DISP OFF", "CHAN1:PROB 1", "CHAN1:SCAL 0.2", "CHAN1:OFFS 0",
                  "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:SLOP POS", "TRIG:EDGE:LEV 0.2", "TRIG:SWE AUTO", "RUN"):
            s.write(c)
        for freq, tb, offs_div in ((5e6, 20e-9, 0), (5e6, 50e-9, 0), (2e6, 100e-9, 0), (2e6, 200e-9, 2), (200e3, 1e-6, 0),
                                  (200e3, 2e-6, -3), (20e3, 20e-6, 1), (2e3, 100e-6, 0), (200, 1e-3, 0)):
            s.write(f"SOUR:FREQ {freq}")
            s.write(f"TIM:SCAL {tb}")
            s.write(f"TIM:OFFS {offs_div * tb}")
            time.sleep(0.6)
            cols = []
            for _ in range(8):  # the crossing of the trigger level nearest t = 0, interpolated, in columns
                (_, typ, xinc, xorig, mm), = parse_frame(s.query_ieee("WAV:VIEW? 300", 3000))
                mid = mm.mean(axis=1)
                up = np.where((mid[:-1] < 0.2) & (mid[1:] >= 0.2))[0]
                x = up + (0.2 - mid[up]) / (mid[up + 1] - mid[up])
                c = xorig / xinc + x
                if len(c):
                    cols.append(c[np.argmin(abs(c))])
            off = float(np.median(cols)) if cols else float("nan")
            check(f"{tb * 1e6:g} us/div, offset {offs_div} div: rising crossing at t=0", abs(off) <= 1.0,
                  f"{off:+.2f} columns (spread {np.ptp(cols) if cols else 0:.2f})")
            r = s.waveform(1)[1]
            hi_v, lo_v = np.percentile(mm[:, 1], 90), np.percentile(mm[:, 0], 10)
            hi_r, lo_r = np.percentile(r, 90), np.percentile(r, 10)
            check("  levels against the record", abs(hi_v - hi_r) < 0.02 and abs(lo_v - lo_r) < 0.02,
                  f"view {lo_v:.3f}/{hi_v:.3f} V, record {lo_r:.3f}/{hi_r:.3f} V")
        for q in ("WAV:VIEW? 300", "WAV:FRAM?"):
            ts = []
            for _ in range(10):
                t0 = time.perf_counter()
                s.query_ieee(q, 3000)
                ts.append((time.perf_counter() - t0) * 1000)
            print(f"     {q}: median {sorted(ts)[5]:.1f} ms")
    finally:
        for k, v in was.items():
            if k != "OUTP":
                s.write(f"{k} {v}")
        s.write(f"OUTP {was['OUTP']}")
    print(f"{fails} check(s) failed" if fails else "all checks passed")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
