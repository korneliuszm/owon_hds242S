#!/usr/bin/env python3
"""Log PC3 (`:DEBug:PC3?`, stock's "tempertur" input) over time, to fit it to temperature.

Appends `<unix time>,<counts>,<mV>[,<reference degC>]` to out/pc3log.csv, one line per --interval seconds, over BLE by
default (USB with --usb). A reference temperature typed in while it runs (a number and Enter) is put on the next line.

    python tools/pc3log.py -t 1800 --interval 10
"""
import argparse
import select
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "host"))  # the hds25s library
import hds25s  # noqa: E402

OUT = HERE.parent / "out" / "pc3log.csv"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-t", type=float, default=1800, help="seconds to run (default 1800)")
    ap.add_argument("--interval", type=float, default=10, help="seconds between readings (default 10)")
    ap.add_argument("--usb", action="store_true", help="over USB instead of BLE")
    a = ap.parse_args()
    OUT.parent.mkdir(parents=True, exist_ok=True)
    scope = hds25s.HDS25S() if a.usb else hds25s.HDS25S(ble="HDS25S")
    idn = scope.query("*IDN?")
    if not hds25s.is_open_idn(idn):
        raise SystemExit(f"scope runs {idn!r}: :DEBug:PC3? needs the open firmware")
    end = time.time() + a.t
    with OUT.open("a") as f:
        while time.time() < end:
            ref = ""
            if select.select([sys.stdin], [], [], 0)[0]:
                ref = sys.stdin.readline().strip()
            reply = scope.query(":DEBug:PC3?").strip()
            line = f"{time.time():.0f},{reply}" + (f",{ref}" if ref else "")
            print(line, flush=True)
            f.write(line + "\n")
            f.flush()
            time.sleep(a.interval)


if __name__ == "__main__":
    main()
