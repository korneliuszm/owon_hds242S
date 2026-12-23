#!/usr/bin/env python3
"""The front end's balls of an Owon image against FreeHDS's gateware, by running the image's traced logic.

    python3 tools/re/fabric/stockfront.py IMAGE MAP

Our balls come from gateware/constraints/balls.csv. For every value of stock's 58 (gain codes) and 29 (coupling): each
ball a few clocks after the write, against the bit front_end.v puts there for the same value in FE_LINES. Every ball's
level after configuration. 2A (attenuators) and 2E (bandwidth limits) go to the ball by the write alone: either a pad
register, which the simulator doesn't play (each ball's data bit, and that a register's two balls share one write clock;
which strobe that is, the trace doesn't say: *likely* 2A's and 2E's), or, in V8, a fabric register whose strobe is
decoded. Prints the differences; exit 1 if any.
"""
import csv
import pathlib
import re
import sys

from stocknums import Stock

BALLS_CSV = pathlib.Path(__file__).resolve().parents[3] / "gateware/constraints/balls.csv"
# Our signal: stock's register and bit holding the same value (front_end.v: FE_LINES 5:0 = 58, 11:8 = 29, 13:12 = 2E;
# FE_ATT 1:0 = 2A). The ball is that bit.
SIGNALS = {**{f"fe_gain[{i}]": (0x58, i) for i in range(6)}, "fe_dc[0]": (0x29, 0), "fe_dc[1]": (0x29, 2),
           "fe_att[0]": (0x2A, 0), "fe_att[1]": (0x2A, 1), "fe_bwl[0]": (0x2E, 0), "fe_bwl[1]": (0x2E, 1)}
VALUES = {0x58: range(64), 0x29: range(16)}
PADS = (0x2A, 0x2E)                                     # in pad registers


def ours():
    """ball: (stock's register, bit), from our pin table."""
    with open(BALLS_CSV) as f:
        return {r["ball"]: SIGNALS[r["signal"]] for r in csv.DictReader(f) if r["signal"] in SIGNALS}


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    k = Stock(*sys.argv[1:])
    balls = ours()
    bad = []
    if len(balls) != len(SIGNALS):
        bad.append(f"balls.csv names {len(balls)} of the {len(SIGNALS)} front-end signals")
    played = {b: rb for b, rb in balls.items() if rb[0] not in PADS}
    pins = {b: k.pin(b) for b in played}
    for b, g in pins.items():                           # a write register's level after configuration
        start = k.n.setup(g)["value"] if g[0] == "cell" else None
        if start != 0:
            bad.append(f"{b} starts at {start} after configuration, ours 0")
    checked = 0
    for index, values in VALUES.items():
        for v in values:
            s = k.sim(list(pins.values()), k.clock("L4"))
            k.write(s, index, v)
            for _ in range(8):
                s.step()
            for b, g in pins.items():
                reg, bit = played[b]
                want = v >> bit & 1 if reg == index else 0
                checked += 1
                if s.value(g) != want:
                    bad.append(f"{index:02X} = {v:#x}: {b} {s.value(g)}, ours {want}")
    for index in PADS:
        pair = sorted((bit, b) for b, (reg, bit) in balls.items() if reg == index)
        if all(k.reg.get((index, f"D{bit}")) == k.pin(b) for bit, b in pair):
            print(f"{index:02X}: {', '.join(f'{b} = D{bit}' for bit, b in pair)} straight from the register it writes")
            bad += [f"{b} starts at 1" for _, b in pair if k.n.setup(k.pin(b))["value"]]
            continue
        srcs = [k.t.name(k.pin(b)) for _, b in pair]
        clocks = {k.t.name(k.t.pad_clock(b)) for _, b in pair}
        print(f"{index:02X}: {', '.join(f'{b} = {d}' for (_, b), d in zip(pair, srcs))} in pad registers on {clocks}")
        one_clock = len(clocks) == 1 and all(re.match(r"gclk\d+$", c) for c in clocks)
        if srcs != [f"D{bit}" for bit, _ in pair] or not one_clock:
            bad.append(f"{index:02X}'s balls take {srcs} on {clocks}, not their data bits on one write clock")
    print(f"{checked} ball levels compared, {len(bad)} differ")
    for line in bad[:40]:
        print("  " + line)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
