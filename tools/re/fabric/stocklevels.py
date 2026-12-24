#!/usr/bin/env python3
"""The level each ball of an Owon image takes after configuration, by running its traced logic; for stage 2's image.

    python3 tools/re/fabric/stocklevels.py IMAGE MAP [--out out/fabric/stock-levels.csv]

Every ball the image uses, one row: its direction and pull under stock, and for an output the level it holds after
configuration with no MCU write (registers at their start values, Net.setup's, the bus idle), run for RUN clocks of the
pad's clock. `tools/gw_build.py --top fh_bus_top` gives each ball it doesn't drive the weak pull of that level. Takes
about 35 s, offline. The file describes Owon's image: it stays in out/, never in git (docs/gateware-bench.md stage 2).

How: steady (one level throughout), settles (changes, then holds for the run's second half), mostly (toggles but holds
one level at least 3/4 of the second half), clock (toggles nearer even: 0, the level of a stopped clock), write (a
register only an MCU write loads: a fabric register's start is read; a pad register's isn't decoded, 0 as TD's start,
*likely*), unread (the pad's data wire isn't in the map: the level is what 1 there gives, a guess). A pad's own reset
is wired on a few balls and its polarity isn't decoded: both are run, taken to give 0 (*likely*), and where they lead
to different levels the row says so and keeps the active-low one's: the buzzer (R12), whose data runs freely, is silent
until `AB` bit 0 is set only if its reset acts on 0.
"""
import argparse
import csv
import hashlib
import pathlib
import sys

import trace
from sim import Sim
from stocknums import Stock

ROOT = pathlib.Path(__file__).resolve().parents[3]
BALLS_CSV = ROOT / "gateware/constraints/balls.csv"
RUN = 100_000      # clocks: more than a panel frame (81,984) and ten periods of the slowest free-running output
HEAD = ["ball", "signal", "stock", "pull", "level", "how", "high", "note"]


def judge(seq):
    """(level, how, share high in the second half) of a ball's levels, one per clock; 0.5 a clock that gave both."""
    half = seq[len(seq) // 2:]
    high = sum(half) / len(half)
    if all(v == seq[0] for v in seq) and seq[0] in (0, 1):
        return seq[0], "steady", high
    if all(v == half[0] for v in half) and half[0] in (0, 1):
        return half[0], "settles", high
    if high >= 0.75 or high <= 0.25:
        return int(high >= 0.75), "mostly", high
    return 0, "clock", high


class Levels:
    def __init__(self, k):
        self.k, self.n, self.t = k, k.n, k.t

    def pads(self, ball):
        """{pin: source} of an output pad: data (both edges), and its reset."""
        x, y, p = trace.pad_tile(self.t.balls[ball]["site"])
        out = {}
        for pin, key in (("do[0]", "d0"), ("do[1]", "d1"), ("rst", "rst")):
            a, _ = self.t.pad_wire(x, y, p, pin)
            out[key] = self.n.src(*a) if a else ("none", pin)
        return out

    def sim(self, sources, clock):
        """A simulator of the sources' registers on clock; others held at their start values, the bus strobes idle."""
        s = Sim(self.n, sources, ("clock", clock) if clock else None)
        for g in s.foreign:
            s.inputs[g] = self.n.setup(g)["value"]
        leaves = set()
        for g in sources + [q for r, _ in s.regs.values() for q in (r["d"], r["ce"], r["sr"])]:
            leaves |= self.n.cone(g)[0]
        for g in leaves:
            b = self.t.ball(g)
            if b in self.t.strobes:
                s.inputs[g] = 1 - self.t.strobes[b]
        return s

    def run(self, balls, clock):
        """{ball: {pin: [level each clock]}} for the cells behind these balls' pads, run together on one clock."""
        pads = {b: self.pads(b) for b in balls}
        cells = sorted({g for p in pads.values() for g in p.values() if g[0] == "cell"})
        seqs = {g: [] for g in cells}
        if cells:
            s = self.sim(cells, clock)
            for _ in range(RUN):
                for g in cells:
                    seqs[g].append(s.value(g))
                s.step()

        def levels(g, pin):
            if g[0] == "cell":
                return seqs[g]
            if g[0] == "const":
                return [g[1]] * RUN
            if g[0] == "none":     # no routing: data reads 1 (fpgaio.py), an unwired reset never acts
                return [1 if pin != "rst" else None] * RUN
            return None            # a clock network: toggles
        return {b: {pin: levels(g, pin) for pin, g in p.items()} for b, p in pads.items()}

    def written(self, g):
        """The register an MCU write loads that a source only passes on, through registers with no reset or enable."""
        for _ in range(4):
            if g in self.k.reg.values() and self.t.ball(self.n.inputs(g)[1]["d"]) in trace.DATA:
                return g
            if g[0] != "cell" or g[4] != "q":
                return None
            r = self.n.inputs(g)[1]
            if r["ce"][0] != "none" or r["sr"][0] not in ("none", "const"):
                return None
            g = r["d"]
        return None

    def output(self, ball, r, got):
        """(level, how, high, note) of one output ball."""
        d0, d1, rst = got["d0"], got["d1"], got["rst"]
        src = self.pads(ball)["d0"]
        if self.t.ball(src) in trace.DATA:
            return 0, "write", "", f"pad register loaded by {self.t.name(self.t.pad_clock(ball))} from the MCU's data"
        if d0 is None:
            return 0, "clock", "", "a clock network's output, straight to the pad"
        reg = self.written(src)
        if reg and all(v == d0[0] for v in d0):
            return (d0[0], "write", "", f"{self.t.name(reg)}, its start value read")
        ddr = any(x.startswith("DDR") for x in r["registers"])
        data = [a if not ddr or a == b else 0.5 for a, b in zip(d0, d1)]
        if src[0] == "none":
            v = judge(data if rst is None or rst[0] is None else [0 if q == 0 else d for d, q in zip(data, rst)])
            return v[0], "unread", v[2], f"data wire not in the map: {v[1]} if it is 1; not proof of what drives it"
        note = ""
        if rst is None or rst[0] is None:
            return (*judge(data), note)
        res = [judge([0 if q == act else v for v, q in zip(data, rst)]) for act in (0, 1)]
        if res[0][0] == res[1][0]:
            return (*res[0], "; ".join(x for x in (note, "pad reset wired; either polarity gives this level") if x))
        return (*res[0], f"pad reset wired, polarity not decoded: {res[1][0]} ({res[1][1]}) if it acts on 1")


def table(image, db):
    k = Stock(image, db)
    lv = Levels(k)
    ours = {}
    with open(BALLS_CSV) as f:
        ours = {r["ball"]: r["signal"] for r in csv.DictReader(f)}
    used = {b: r for b, r in k.t.balls.items() if r["direction"] != "unused"}
    outs = [b for b, r in used.items() if r["direction"] == "out"]
    by_clock = {}
    for b in outs:
        c = k.t.pad_clock(b) if k.t.balls[b]["registers"] else None
        key = c[1] if c and c[0] == "clock" else None
        by_clock.setdefault(key, []).append(b)
    got = {}
    for clock, balls in sorted(by_clock.items(), key=lambda t: str(t[0])):
        if clock is None:      # no pad register: each runs on its own logic's clock
            for b in balls:
                got.update(lv.run([b], None))
        else:
            got.update(lv.run(balls, clock))
    rows = []
    for b in sorted(used, key=lambda b: (b[0], int(b[1:]))):
        r = used[b]
        stock = {"in": "in", "out": "out", "in/out": "inout"}.get(r["direction"], r["direction"])
        if stock == "out":
            level, how, high, note = lv.output(b, r, got[b])
            high = f"{high:.3f}" if high != "" else ""
        else:
            level, how, high, note = "-", "input", "", ""
        rows.append({"ball": b, "signal": ours.get(b, ""), "stock": stock, "pull": r["pull"], "level": level,
                     "how": how, "high": high, "note": note})
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image")
    ap.add_argument("map")
    ap.add_argument("--out", default=str(ROOT / "out/fabric/stock-levels.csv"))
    a = ap.parse_args()
    rows = table(a.image, a.map)
    sha = hashlib.sha256(pathlib.Path(a.image).read_bytes()).hexdigest()
    out = pathlib.Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    with open(out, "w", newline="") as f:
        f.write(f"# {pathlib.Path(a.image).name} sha256 {sha}: stocklevels.py; Owon's levels, keep out of git\n")
        w = csv.DictWriter(f, HEAD)
        w.writeheader()
        w.writerows(rows)
    outs = [r for r in rows if r["stock"] == "out"]
    count = {}
    for r in outs:
        count[r["level"], r["how"]] = count.get((r["level"], r["how"]), 0) + 1
    print(f"{out}: {len(rows)} balls, {len(rows) - len(outs)} inputs; outputs by level and how: " +
          ", ".join(f"{n} {lvl} {how}" for (lvl, how), n in sorted(count.items(), key=str)))
    odd = [r["ball"] for r in outs if "not decoded" in r["note"]]
    if odd:
        print(f"{len(odd)} balls whose level depends on a pad reset's polarity: {' '.join(odd)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
