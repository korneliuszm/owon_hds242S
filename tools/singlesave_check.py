#!/usr/bin/env python3
"""Trigger > Save on Single on the scope: with it on, a Single capture completed by Force trigger saves one shot; with it
off, none. The screen, sweep and setting are put back afterwards (the shots stay: oscm.py shots get).

    .venv/bin/python tools/singlesave_check.py [--ble]
"""
import argparse
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "host"))
import hds25s  # noqa: E402


def saves(h) -> int:
    f = dict(x.split("=", 1) for x in h.query(":SAVe:SHOT:STATus?").split(",") if "=" in x)
    return int(f["saves"])


def single(h, wait: float) -> None:
    h.write("TRIG:SWE SING")  # also starts the acquisition
    time.sleep(0.5)
    h.write("TRIG:FORC")
    time.sleep(wait)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--ble", action="store_true")
    args = ap.parse_args()
    ok = True
    with hds25s.HDS25S(timeout_ms=5000, ble="HDS25S" if args.ble else None) as h:
        print(h.idn())
        mode, sweep, was = h.query("SYST:MODE?"), h.query("TRIG:SWE?"), h.query(":SAVe:SHOT:SINGle?")
        try:
            h.write("SYST:MODE SCOP")
            time.sleep(0.5)
            for on, want in (("ON", 1), ("OFF", 0)):
                h.write(f":SAVe:SHOT:SINGle {on}")
                n = saves(h)
                single(h, 3.0)  # the save starts 0.7 s after the capture and takes about 0.9 s
                got = saves(h) - n
                print(f"Save on Single {on}: {got} shot(s) saved, expected {want}  "
                      f"({h.query('TRIG:STAT?')}, {h.query(':SAVe:SHOT:SINGle?')})")
                ok &= got == want
        finally:
            h.write(f":SAVe:SHOT:SINGle {was}")
            h.write(f"TRIG:SWE {sweep}")
            h.write(f"SYST:MODE {mode}")
        print(f"put back: screen {h.query('SYST:MODE?')}, sweep {h.query('TRIG:SWE?')}, "
              f"Save on Single {h.query(':SAVe:SHOT:SINGle?')}")
    print("ok" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
