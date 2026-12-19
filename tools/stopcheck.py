#!/usr/bin/env python3
"""Stop while a host holds a record keeps that record (docs/scpi.md "One record"), on the loopback (Gen Out -> CH1).

    stopcheck.py [--ble [NAME]]

Running at several timebases, WAV:DATA? holds a record; then STOP, or the Run/Stop key, and WAV:DATA? again: the same
bytes. The sine is not a multiple of the screen, so a restarted record differs. Settings and the generator are put back.
Run in this repo's .venv with the scope on the open firmware.
"""
import argparse
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
KEYS = ("TIM:SCAL", "TIM:OFFS", "CHAN1:SCAL", "CHAN1:PROB", "CHAN1:OFFS", "CHAN2:DISP", "TRIG:EDGE:LEV", "TRIG:SWE",
        "SOUR:FUNC", "SOUR:FREQ", "SOUR:VOLT", "OUTP")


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
    fails = 0

    def data():
        return s.query_ieee("WAV:DATA?", 5000)
    try:
        for c in ("SOUR:FUNC SIN", "SOUR:VOLT 1", "OUTP ON", "CHAN2:DISP OFF", "CHAN1:PROB 1", "CHAN1:SCAL 0.2",
                  "CHAN1:OFFS 0", "TRIG:EDGE:LEV 0", "TRIG:SWE AUTO", "WAV:SOUR CHAN1", "WAV:STAR 1", "WAV:STOP 8000",
                  "WAV:POIN 0"):
            s.write(c)
        for tb, freq in ((10e-6, 23.7e3), (1e-3, 237), (10e-3, 23.7)):
            s.write(f"SOUR:FREQ {freq}")
            s.write(f"TIM:SCAL {tb}")
            for how, stop in (("STOP", "STOP"), ("Run/Stop key", "SYST:KEY PLAY")):
                s.write("RUN")
                time.sleep(0.5)
                held = data()
                running = s.query("TRIG:STAT?")
                s.write(stop)
                time.sleep(0.3)
                state, kept = s.query("TRIG:STAT?"), data()
                ok = held == kept and len(set(held)) > 50 and running != "STOP" and state == "STOP"
                fails += not ok
                differ = sum(x != y for x, y in zip(held, kept))
                print(f"{'ok  ' if ok else 'FAIL'} {tb * 1e3:g} ms/div, {how}: {running} -> {state}, "
                      f"{differ} of {len(held)} samples differ")
    finally:
        s.write("RUN")
        for k, v in was.items():
            s.write(f"{k} {v}")
        s.close()
    print("all checks passed" if not fails else f"{fails} failed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
