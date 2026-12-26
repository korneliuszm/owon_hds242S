#!/usr/bin/env python3
"""One build's speed on the scope over USB, in about two and a half minutes, and the comparison with the builds measured before.

    .venv/bin/python tools/buildbench.py --install out/bench/app-0.25.0.bin 0.25.0   # puts it on through the loader, then measures
    .venv/bin/python tools/buildbench.py NAME                                        # the build that is on
    .venv/bin/python tools/buildbench.py                                             # only the comparison

Before the first build: the scope on its meter screen in V, leads off, CH2, the cursors and every menu closed; then leave
its keys alone. Each run writes out/bench/<NAME>.json (--dir) and prints every build there against 0.25.0 (--base).
All settings are given back. The meter's and scope's screen changes switch the meter chip's supply 10 times.
"""
import argparse
import hashlib
import json
import statistics
import sys
import time
from pathlib import Path

import respcheck as rc
from respcheck import hds25s

ROOT = Path(__file__).resolve().parents[1]
SETTLED_MS = 20_000  # after a start the loader slots are checked and the settings written
SAVE_S = 12.0  # with no command sent: the settings are stored 3 s after their last change, and not within 1 s of a command


def loop(h, out: dict, lines: list[str], n: int, singles: dict | None = None) -> None:
    key = rc.vet(h, lines)
    with rc.loop_kept(h, key):
        ts = rc.loop_times(h, n, lines, key)
    for i, line in enumerate(lines):
        # by the command alone where both values cost the same: the values hang on the scope's settings
        name = f"{line if key in ('RUN', 'SYST:MODE') else f'{key} {i + 1}'}: ms"
        out[name] = statistics.median(ts[i::2])
        if singles is not None:
            singles[name] = [round(t, 3) for t in ts[i::2]]
        print(f"  {name} {out[name]:.2f}")


def still(h, out: dict, name: str, seconds: float = 4.0) -> None:
    r = rc.rate(h, seconds)
    out[f"{name}: loop /s"], out[f"{name}: frame us"] = r["loop"], r["frame_us"]
    print(f"  {name}: loop {r['loop']:.0f}/s, last frame {r['frame_us']} us")


def settle(why: str) -> None:
    print(f"waiting {SAVE_S:.0f} s: {why}")
    time.sleep(SAVE_S)


def block(h, installed: bool = False) -> tuple[dict, dict]:
    """The values, and the single times of those with few turns."""
    out: dict = {}
    singles: dict = {}
    rc.meter_ready(h)  # says what to do before anything has moved
    if installed:
        settle("the new build stores its settings")
    try:
        measure(h, out, singles)
    finally:  # else an install straight after this loses what was given back
        settle("the scope stores what was given back")
    return out, singles


def measure(h, out: dict, singles: dict) -> None:
    loop(h, out, ["SYST:MODE SCOP", "SYST:MODE DMM"], 10, singles)
    with h.kept():
        for screen, word in (("scope", "SCOP"), ("meter", "DMM"), ("generator", "GEN")):
            if word == "GEN" and not h.idn().split(",")[1].endswith("S"):
                continue  # no generator fitted
            h.write("SYST:MODE " + word)
            time.sleep(rc.MODE_PAUSE)
            still(h, out, f"{screen}, still")
    with h.kept(*rc.HOLD_KEPT):
        rc.hold_ready(h)
        was = rc.heavy_was(h)
        try:
            rc.heavy(h, "both")
            still(h, out, "scope, Source Both and cursors")
        finally:
            for cmd in was:
                h.write(cmd)
        time.sleep(0.5)
        rows = []
        for key in ("RIGHT", "LEFT") * 2:
            h.write(f":SYSTem:KEY {key},3000")
            time.sleep(0.7)  # past the first repeat, 0.4 s in
            rows.append(rc.rate(h, 2.0)["loop"])
            time.sleep(0.8)
        out["scope, arrow held: loop /s"] = statistics.mean(rows)
        print(f"  arrow held: loop {statistics.mean(rows):.0f}/s")
    loop(h, out, ["TIM:SCAL 1ms", "TIM:SCAL 500us"], 100)
    probe, now = float(h.query("CHAN1:PROB?")), float(h.query("CHAN1:SCAL?"))
    pair = (0.1, 0.2) if rc.relay_side(now / probe) == "low" else (1, 2)  # the relay stays where it is
    loop(h, out, [f"CHAN1:SCAL {v * probe:g}" for v in pair], 100)
    level = float(h.query("TRIG:EDGE:LEV?"))
    loop(h, out, [f"TRIG:EDGE:LEV {level + 0.4 * now:g}", f"TRIG:EDGE:LEV {level:g}"], 100)
    loop(h, out, ["STOP", "RUN"], 100)


def compare(folder: Path, base: str) -> None:
    runs = sorted((json.loads(p.read_text()) for p in folder.glob("*.json")), key=lambda r: (r["name"] != base, r["time"]))
    if not runs:
        print(f"nothing measured yet in {folder}")
        return
    print(f"\n{'':44}" + "".join(f"{r['name'][:18]:>20}" for r in runs))
    for k in dict.fromkeys(k for r in runs for k in r["values"]):
        first, row = runs[0]["values"].get(k), f"{k:44}"
        for r in runs:
            v = r["values"].get(k)
            change = f" {100 * (v / first - 1):+4.0f} %" if v is not None and first and r is not runs[0] else ""
            row += f"{'-' if v is None else f'{v:.4g}' + change:>20}"
        print(row)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("name", nargs="?", help="what to call this build; none: only compare")
    ap.add_argument("--install", type=Path, metavar="APP.BIN", help="put this image on first (oscupdate.py)")
    ap.add_argument("--dir", type=Path, default=ROOT / "out/bench")
    ap.add_argument("--base", default="0.25.0", help="the build the others are compared with (0.25.0)")
    args = ap.parse_args()
    if args.name:
        run = {"name": args.name, "time": time.time()}
        if args.install:
            run["sha256"] = hashlib.sha256(args.install.read_bytes()).hexdigest()
            import oscupdate
            oscupdate.update(args.install)
        with hds25s.HDS25S() as h:
            run["idn"] = h.idn()
            print(run["idn"])
            while rc.status(h)["millis"] < SETTLED_MS:
                time.sleep(1.0)
            run["values"], run["singles"] = block(h, bool(args.install))
        args.dir.mkdir(parents=True, exist_ok=True)
        (args.dir / f"{args.name}.json").write_text(json.dumps(run, indent=1) + "\n")
    compare(args.dir, args.base)
    return 0


if __name__ == "__main__":
    sys.exit(main())
