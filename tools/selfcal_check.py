#!/usr/bin/env python3
"""Hardware check of Self calibration (docs/todo.md): run its steps over SCPI and measure what they change.

    selfcal_check.py zero-means [--label before]   # open or grounded inputs: deep-record mean per range and channel
    selfcal_check.py run zero|image [--poll 1]     # SYST:CAL:ZERO SOFT or :SYSTem:TRIM:RUN IMAGE, followed by SYST:CAL:STAT?
    selfcal_check.py show                          # the stored trims and the last runs' levels
    selfcal_check.py diff before after             # two zero-means runs side by side
    selfcal_check.py selftest                      # the reply parser, no scope

Run in this repo's .venv (numpy, pyusb) with the scope on the open firmware; hds25s.py is found beside this repo. Leaves
the scope as it found it (V/div, CH2, timebase, positions; the generator is not touched by zero-means). Nothing here
sends a stock factory command.
"""
import argparse
import json
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
OUT = HERE.parent / "out" / "selfcal"
RANGES = ["10mV", "20mV", "50mV", "100mV", "200mV", "500mV", "1V", "2V", "5V", "10V"]
VDIV = [0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10]
HAND_D5A = [13, 13, 13, 12, 14, 10, 8, 24, 24, 24]  # this unit's values found by hand
FIELDS = ["zero1", "zero2", "d5a", "off1", "off2", "noise1", "noise2", "db_before", "db_after", "flags"]


def parse_results(text: str) -> list[dict]:
    """:SYSTem:TRIM:RESults? -> one dict per range (docs/scpi.md): trims in DAC units and 5A steps, offsets in 0.1 mV,
    noise in counts, image levels in 0.1 dB (None: not measured), flags."""
    rows = []
    for entry in text.strip().split(";"):
        v = [int(x) for x in entry.split(",")]
        if len(v) != len(FIELDS):
            raise ValueError(f"entry {entry!r} has {len(v)} fields, expected {len(FIELDS)}")
        d = dict(zip(FIELDS, v))
        for k in ("db_before", "db_after"):
            d[k] = None if d[k] == 32767 else d[k] / 10
        rows.append(d)
    if len(rows) != 10:
        raise ValueError(f"{len(rows)} entries, expected 10")
    return rows


def print_results(rows: list[dict]):
    print(f"{'range':>6} {'zero1':>6} {'zero2':>6} {'off1 mV':>8} {'off2 mV':>8} {'5A':>4} {'hand':>5} {'noise pp':>9} "
          f"{'image before':>13} {'after':>7} flags")
    for i, d in enumerate(rows):
        db = lambda x: "--" if x is None else f"{x:.1f}"  # noqa: E731
        fl = "".join(c for c, b in (("z", 1), ("i", 2), ("c", 4), ("*", 8)) if d["flags"] & b)
        print(f"{RANGES[i]:>6} {d['zero1']:>6} {d['zero2']:>6} {d['off1'] / 10:>8.1f} {d['off2'] / 10:>8.1f} {d['d5a']:>4} "
              f"{HAND_D5A[i]:>5} {d['noise1']:>4}/{d['noise2']:<4} {db(d['db_before']):>13} {db(d['db_after']):>7} {fl}")


def connect():
    sys.path.append(str(HERE / "host"))
    import hds25s  # noqa: E402
    return hds25s.HDS25S()


def deep(s, ch: int) -> np.ndarray:
    return s.counts(ch)[1].astype(float)  # WAV:DATA? as counts (codes past +-119 clip)


def zero_means(s, label: str):
    """Mean and peak-peak of an 8000-sample record per range and channel at position 0 and 10 ms/div, as the zero step
    sees them. The inputs must be open or grounded and the generator off."""
    keep = {q: s.query(q) for q in ("CHAN1:SCAL?", "CHAN2:SCAL?", "CHAN2:DISP?", "TIM:SCAL?", "CHAN1:OFFS?", "CHAN2:OFFS?")}
    print("found:", keep)
    s.write("CHAN2:DISP 1")
    s.write("TIM:SCAL 10ms")
    s.write("CHAN1:OFFS 0")
    s.write("CHAN2:OFFS 0")
    rows = []
    try:
        for i, name in enumerate(RANGES):
            s.write(f"CHAN1:SCAL {name}")
            s.write(f"CHAN2:SCAL {name}")
            time.sleep(1.5)
            row = {"range": name}
            for ch in (1, 2):
                x = np.concatenate([deep(s, ch) for _ in range(2)])  # two records
                row[f"mean{ch}"] = float(x.mean())
                row[f"pp{ch}"] = float(x.max() - x.min())
                row[f"mv{ch}"] = float(x.mean() * VDIV[i] * 1000 / 25)
            rows.append(row)
            print(f"{name:>6}  CH1 {row['mean1']:+6.2f} counts {row['mv1']:+8.2f} mV pp {row['pp1']:4.0f}   "
                  f"CH2 {row['mean2']:+6.2f} counts {row['mv2']:+8.2f} mV pp {row['pp2']:4.0f}")
    finally:
        for q, v in keep.items():  # scales before offsets (an offset is volts at the present scale)
            s.write(f"{q[:-1]} {v}")
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / f"zero-{label}.json").write_text(json.dumps(rows, indent=1))
    print(f"saved {OUT / f'zero-{label}.json'}")


def run_step(s, step: str, poll: float):
    t0 = time.time()
    s.write("SYST:CAL:ZERO SOFT" if step == "zero" else ":SYSTem:TRIM:RUN IMAGE")  # OpenOSC's name for the zero step
    err = s.query(":SYSTem:ERRor?")
    if not err.startswith("0"):
        sys.exit(f"refused: {err}; {s.query(':SYSTem:TRIM:MESSage?')}")
    while True:  # kind,state,result,percent,run
        time.sleep(poll)
        state = s.query("SYST:CAL:STAT?")
        print(f"{time.time() - t0:5.1f} s  {state}")
        if state.split(",")[1] == "IDLE":
            break
    print("message:", s.query(":SYSTem:TRIM:MESSage?"))
    print_results(parse_results(s.query(":SYSTem:TRIM:RESults?")))


def diff(a: str, b: str):
    ra, rb = (json.loads((OUT / f"zero-{x}.json").read_text()) for x in (a, b))
    print(f"{'range':>6} {'CH1 ' + a:>12} {b:>8} {'CH2 ' + a:>12} {b:>8}   (mean, counts)")
    for x, y in zip(ra, rb):
        print(f"{x['range']:>6} {x['mean1']:>12.2f} {y['mean1']:>8.2f} {x['mean2']:>12.2f} {y['mean2']:>8.2f}")


def selftest():
    sample = ";".join(["-14,-9,13,-28,-28,5,6,-430,-640,3"] * 9 + ["0,0,0,0,0,0,0,32767,32767,0"])
    rows = parse_results(sample)
    assert rows[0]["zero1"] == -14 and rows[0]["db_after"] == -64.0 and rows[9]["db_before"] is None
    assert rows[0]["off1"] == -28 and rows[0]["flags"] == 3
    print_results(rows)
    try:
        parse_results("1,2,3")
        raise SystemExit("a short entry must fail")
    except ValueError:
        pass
    print("selftest ok")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("zero-means")
    p.add_argument("--label", default="now")
    p = sub.add_parser("run")
    p.add_argument("step", choices=["zero", "image"])
    p.add_argument("--poll", type=float, default=1.0)
    sub.add_parser("show")
    p = sub.add_parser("diff")
    p.add_argument("a")
    p.add_argument("b")
    sub.add_parser("selftest")
    a = ap.parse_args()
    if a.cmd == "selftest":
        return selftest()
    if a.cmd == "diff":
        return diff(a.a, a.b)
    with connect() as s:
        if a.cmd == "zero-means":
            zero_means(s, a.label)
        elif a.cmd == "run":
            run_step(s, a.step, a.poll)
        else:
            print("unit tag:", s.query(":SYSTem:TRIM:UNIT?"))
            print_results(parse_results(s.query(":SYSTem:TRIM:RESults?")))


if __name__ == "__main__":
    main()
