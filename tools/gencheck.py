#!/usr/bin/env python3
"""The generator on the loopback (Gen Out -> CH1, no terminator unless --load 50): Amplitude against Pk-pk on a sine
and a square, then every library shape (SOUR:FUNC ARB) at 1 kHz: its levels, and its form fitted against
src/genwave.c's own values (compiled here with the host's cc and loaded through ctypes). Over USB also an uploaded
table (SOUR:ARB:DATA): its levels and steps at 1024 points, and its repetition at 20 MS/s.

    gencheck.py [--ble [NAME]] [--load 50]

--load 50 sets OUTP:LOAD 50 (for a 50 ohm feed-through on CH1): the levels must then hold at the load.
Settings and the generator are put back. Run in this repo's .venv with the scope on the open firmware.
"""
import argparse
import ctypes
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
KEYS = ("TIM:SCAL", "TIM:OFFS", "CHAN1:SCAL", "CHAN1:PROB", "CHAN1:OFFS", "CHAN1:COUP", "CHAN2:DISP", "TRIG:EDGE:SOUR",
        "TRIG:EDGE:SLOP", "TRIG:EDGE:LEV", "TRIG:SWE", "SOUR:FUNC", "SOUR:ARB:WAVE", "SOUR:FREQ", "SOUR:VOLT",
        "SOUR:VOLT:OFFS", "OUTP:LOAD", "OUTP")
SHAPES = ("STAIRUP", "STAIRDN", "STAIRUD", "EXPRISE", "EXPFALL", "LOG", "SINC", "GAUSS", "LORENTZ", "HSINE", "AMPALT",
          "ATTALT", "BESSELJ", "BESSELY")  # genwave.h's order
FREQ, N = 1000.0, 4096
AMP, VDIV = 3.5, 0.5  # 7 of 8 divisions; at 50 ohm (limit 2.5 Vpp) main() sets 1.4 Vpp on 0.2 V/div
fails = 0


def check(name, ok, got):
    global fails
    fails += not ok
    print(f"{'ok  ' if ok else 'FAIL'} {name}: {got}")


def genwave_tables():
    """Each shape's 0..1 values at N points of the period, from src/genwave.c."""
    d = Path(tempfile.mkdtemp())
    lib = d / "libgenwave.so"
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-o", str(lib), str(HERE.parent / "src" / "genwave.c")], check=True)
    g = ctypes.CDLL(str(lib))
    g.genwave_value.restype = ctypes.c_float
    g.genwave_value.argtypes = (ctypes.c_int, ctypes.c_float)
    return [np.array([g.genwave_value(w, i / N) for i in range(N)]) for w in range(len(SHAPES))]


def fit(t, v, table):
    """Least-squares v = a * shape(p + shift) + b over every shift: the residual's RMS as a share of the fitted swing, the
    gain a and the offset b. Never backwards nor with a <= 0: a rising staircase is a falling one so (2026-12-19)."""
    p = (t * FREQ) % 1.0
    best = (np.inf, 0.0, 0.0)
    for k in range(0, N, 4):
        x = table[((p * N).astype(int) + k) % N]
        A = np.column_stack([x, np.ones_like(x)])
        (a, b), *_ = np.linalg.lstsq(A, v, rcond=None)
        r = np.sqrt(np.mean((v - A @ (a, b)) ** 2)) / max(a, 1e-9)
        if a > 0 and r < best[0]:
            best = (r, a, b)
    return best


def ours(s) -> bool:
    """FreeHDS's own gateware runs: its Pk-pk holds every capture of a frame, so a square's overshoot too."""
    return (s.query(":SYST:GATE:INFO?").split(",") + [""])[1] == "freehds"


def upload(s, codes, rate):
    """A table of codes 0-4095 played at RATE points a second, sent as the OpenOSC Panel does."""
    data = codes.astype("<u2").tobytes()
    n = str(len(data))
    s.write(f"SOUR:ARB:SRAT {rate:.0f}")
    s.link.write(f"SOUR:ARB:DATA #{len(n)}{n}".encode() + data + b"\n", 2000)
    s.write("SOUR:FUNC ARB")
    err = s.query("SYST:ERR?")
    check(f"upload of {len(codes)} points taken", err.startswith("0") and int(s.query("SOUR:ARB:POIN?")) == len(codes), err)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ble", nargs="?", const="HDS25S", help="through the BLE bridge (its name, default HDS25S)")
    ap.add_argument("--load", choices=("INF", "50"), default="INF", help="OUTP:LOAD for the run (default INF: High-Z)")
    a = ap.parse_args()
    global AMP, VDIV
    if a.load == "50":
        AMP, VDIV = 1.4, 0.2
    tables = genwave_tables()
    sys.path.append(str(HERE / "host"))
    import hds25s  # noqa: E402
    s = hds25s.HDS25S(ble=a.ble) if a.ble else hds25s.HDS25S()
    with s.kept(*KEYS):
        for c in (f"OUTP:LOAD {a.load}", "SOUR:FUNC SIN", f"SOUR:FREQ {FREQ}", f"SOUR:VOLT {AMP}", "SOUR:VOLT:OFFS 0",
                  "OUTP ON", "CHAN2:DISP OFF", "CHAN1:PROB 1", "CHAN1:COUP DC", f"CHAN1:SCAL {VDIV}", "CHAN1:OFFS 0",
                  "TIM:SCAL 0.0002", "TIM:OFFS 0", "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:SLOP POS", "TRIG:EDGE:LEV 0",
                  "TRIG:SWE AUTO", "RUN"):
            s.write(c)
        time.sleep(1.0)
        err = s.query("SYST:ERR?")
        check("generator settings taken", err.startswith("0"), err)
        # Amplitude (top minus base) against Pk-pk: equal on a sine, the set figure on a square. Under ours a square's
        # overshoot counts in Pk-pk, which is then only shown
        fh = ours(s)
        for shape in ("SIN", "SQU"):
            s.write(f"SOUR:FUNC {shape}")
            time.sleep(1.0)
            pk = np.median([s.measure(1, "PKPK") for _ in range(3)])
            amp = np.median([s.measure(1, "VAMP") for _ in range(3)])
            if not (fh and shape == "SQU"):
                check(f"{shape}: Pk-pk {AMP} V set", abs(pk - AMP) <= 0.06 * AMP, f"{pk:.3f} V")
            check(f"{shape}: Amplitude", abs(amp - AMP) <= 0.06 * AMP and amp <= pk * 1.01, f"{amp:.3f} V (Pk-pk {pk:.3f})")
        s.write("SOUR:FUNC ARB")
        for w, name in enumerate(SHAPES):
            s.write(f"SOUR:ARB:WAVE {name}")
            time.sleep(1.0)
            t, v = s.waveform(1)
            r, gain, off = fit(t, v, tables[w])
            lo, hi = sorted((off, off + gain))  # from the fit: some shapes reach an end only in a spike a sample can miss
            check(f"{name}: levels -{AMP / 2} .. +{AMP / 2} V", abs(lo + AMP / 2) <= 0.035 * AMP and abs(hi - AMP / 2) <= 0.035 * AMP,
                  f"{lo:+.3f} .. {hi:+.3f} V")
            check(f"{name}: form as genwave.c", r <= 0.03 and abs(gain - AMP) <= 0.06 * AMP,
                  f"residual {100 * r:.1f} % of the swing, gain {gain:+.3f} V, offset {off:+.3f} V")
        if not a.ble:  # the block is USB only
            steps = (0, 4095, 1365, 2730, 1365)  # no symmetry: a reversed or shifted table can't pass as this one
            codes = np.array([steps[i * 5 // 1024] for i in range(1024)])
            upload(s, codes, 1024 * FREQ)
            time.sleep(1.0)
            t, v = s.waveform(1)
            r, gain, off = fit(t, v, codes[np.arange(N) * 1024 // N] / 4095.0)
            lo, hi = sorted((off, off + gain))
            check("uploaded table, 1024 points: levels", abs(lo + AMP / 2) <= 0.035 * AMP and abs(hi - AMP / 2) <= 0.035 * AMP,
                  f"{lo:+.3f} .. {hi:+.3f} V")
            check("uploaded table: steps", r <= 0.03 and abs(gain - AMP) <= 0.06 * AMP, f"residual {100 * r:.1f} %, gain {gain:+.3f} V")
            upload(s, np.array([0] * 10 + [4095] * 10), 20e6)
            s.write("TIM:SCAL 0.0000005")
            time.sleep(1.0)
            f = float(np.median([s.measure(1, "FREQ") for _ in range(3)]))
            check("uploaded table, 20 points at 20 MS/s: 1 MHz", abs(f - 1e6) <= 5e3, f"{f:.0f} Hz")
    print(f"{fails} check(s) failed" if fails else "all checks passed")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
