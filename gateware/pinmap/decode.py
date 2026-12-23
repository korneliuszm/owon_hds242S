#!/usr/bin/env python3
"""What the pin mapping found (docs/gateware-pinmap.md): the result tools/gateware.py map fetched, in words.

    python3 gateware/pinmap/decode.py RESULT.bin [--csv FILE]
"""
import argparse
import csv
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import balls  # noqa: E402

MAGIC, HZ = 0x31504D46, 120e6
STATES = {2: "no answer", 3: "done", 5: "other gateware is loaded: nothing was sent"}
LINES = [f"D{i}" for i in range(16)] + [f"A{i}" for i in range(16, 24)] + ["NE", "NOE", "NWE"]
MCU = ("PD14 PD15 PD0 PD1 PE7 PE8 PE9 PE10 PE11 PE12 PE13 PE14 PE15 PD8 PD9 PD10 "
       "PD11 PD12 PD13 PE3 PE4 PE5 PE6 PE2 PD7 PD4 PD5").split()
HEAD, COUNTS = 11 + 27, 200                     # words before the survey, its entries (pinmap.h pm_result_t)
SIZE = 4 * (HEAD + 4 * COUNTS + 2 + 16)


def decode(data, csv_path):
    w = struct.unpack_from(f"<{SIZE // 4}I", data)
    if w[0] != MAGIC or w[1] not in (0, SIZE):
        print("not a result of this version's program")
        return 1
    state, dead = w[2], w[4]
    print(f"{STATES.get(state, state)} after {w[3]} rounds")
    if state != 3:
        return 1
    names = balls.balls()
    if dead:
        print("data lines without an answer: " + " ".join(LINES[i] for i in range(16) if dead >> i & 1)
              + ", so nothing was counted")
    ok = w[9] == w[10] == 0
    print(f"checks through the lines found: {w[9]} address and {w[10]} data errors")
    rows = []
    for i, m in enumerate(w[11:HEAD]):
        low, high = m & 0xFF, m >> 8                    # the number comes in both bytes: take each bit where its line lives
        ball = (low & ~dead) | (high & dead & 0xFF)
        sure = not dead & dead >> 8 & 0xFF
        name = names[ball] if sure and ball < len(names) else "?"
        note = "more than one ball" if w[8] >> i & 1 and not (dead | dead << 16) >> i & 1 else ""
        if name not in balls.TWO_WAY:
            note = (note + "; " if note else "") + "not among the likely bus balls"
        ok &= name != "?"
        rows.append((LINES[i], MCU[i], name, note))
        print(f"  {LINES[i]:4} {MCU[i]:5} {name:4} {note}")
    if not dead:
        counts = [w[HEAD + 4 * i:HEAD + 4 * i + 4] for i in range(len(names))]
        hz = sum(c[1] for c in counts) / sum(c[0] for c in counts) * HZ
        print(f"FPGA clock {hz / 1e6:.2f} MHz (oscillator {hz / 1e6 * 4:.0f})")
        bus = {r[2] for r in rows}
        for name, (cycles, clocks, highs, falls) in zip(names, counts):
            if name not in bus and (falls or highs != clocks):
                print(f"  {name:4} {falls / cycles * HZ / 1e6:8.3f} MHz, high {highs / clocks:4.0%}"
                      + ("  at most; faster signals fold down" if falls > clocks * 0.4 else ""))
        at = HEAD + 4 * COUNTS
        n = w[at]
        print(f"writes at full speed: {'arrived' if w[at + 1] == 0x5AA5 else 'LOST'}")
        ok &= w[at + 1] == 0x5AA5
        for k, what in enumerate(("read, NE", "read, NOE", "write, NE", "write, NWE")):
            cycles, clocks, highs, _ = w[at + 2 + 4 * k:at + 6 + 4 * k]
            print(f"  {what:10} low {(clocks - highs) / clocks * cycles / HZ * 1e9 / n:6.1f} ns")
    if csv_path:
        with open(csv_path, "w", newline="") as f:
            csv.writer(f).writerows([("line", "mcu pin", "ball", "note"), *rows])
    return not ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("result")
    ap.add_argument("--csv")
    a = ap.parse_args()
    return decode(pathlib.Path(a.result).read_bytes(), a.csv)


if __name__ == "__main__":
    sys.exit(main())
