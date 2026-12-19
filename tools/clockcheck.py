#!/usr/bin/env python3
"""The scope's clock against this computer's, to about 0.1 s (docs/internals.md "Clock").

    python tools/clockcheck.py [--ble]          # read only: the offset, appended to out/clockcheck.csv
    python tools/clockcheck.py [--ble] --set    # set the scope from this computer (then disconnect: the bridge takes it)

The scope gives whole seconds, so this polls :SYST:CLOC:SYNC? (no arguments: it changes nothing) until its second ticks
and takes the tick's time here as the midpoint of the last reply before it and the first after. Reading never sets the
clock (HDS25S clock=False). Run with this repo's .venv; the hds25s library is tools/host/.
"""
import argparse
import csv
import datetime
import pathlib
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "host"))  # the hds25s library
import hds25s  # noqa: E402

OUT = HERE.parent / "out" / "clockcheck.csv"


def read(h):
    """(scope UTC, offset scope - here in seconds, uncertainty, stamp, offset minutes)"""
    def ask():
        r = h.query(":SYST:CLOC:SYNC?").split(",")
        return int(r[0]), int(r[1]), int(r[2]), time.time()
    utc, tz, stamp, t_prev = ask()
    if utc == 0:
        raise SystemExit("the scope has no time")
    for _ in range(200):  # ~1 s of polls at most
        u, tz, stamp, t = ask()
        if u != utc:  # the tick was between the replies at t_prev and t (a reply's own delay cancels about)
            tick = (t_prev + t) / 2
            return u, u - tick, (t - t_prev) / 2, stamp, tz
        t_prev = t
    raise SystemExit("the scope's second never ticked")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--ble", action="store_true", help="through the BLE bridge (else USB)")
    ap.add_argument("--set", action="store_true", help="set the scope's clock from this computer's")
    a = ap.parse_args()
    h = hds25s.HDS25S(timeout_ms=5000, ble="HDS25S" if a.ble else None, clock=False)
    try:
        if a.set:
            if not h.sync_clock():
                raise SystemExit("the scope refused the clock (older firmware?)")
        utc, off, err, stamp, tz = read(h)
    finally:
        h.close()
    now = datetime.datetime.now().astimezone()
    set_at = datetime.datetime.fromtimestamp(stamp).astimezone() if stamp else None
    hours = (utc - stamp) / 3600 if stamp else 0
    print(f"{now:%Y-%m-%d %H:%M:%S}  scope {off:+.2f} s (±{err:.2f}) vs this computer; offset {tz} min; "
          f"set {set_at:%Y-%m-%d %H:%M:%S} ({hours:.2f} h ago)" if set_at else "never set")
    OUT.parent.mkdir(exist_ok=True)
    new = not OUT.exists()
    with OUT.open("a", newline="") as f:
        w = csv.writer(f)
        if new:
            w.writerow(["time", "link", "set", "offset_s", "uncertainty_s", "stamp", "hours_since_set"])
        w.writerow([now.isoformat(timespec="seconds"), "ble" if a.ble else "usb", int(a.set), f"{off:.3f}",
                    f"{err:.3f}", stamp, f"{hours:.3f}"])


if __name__ == "__main__":
    main()
