#!/usr/bin/env python3
"""What an EG4X20BG256 image made for this board does with every ball: the bus, the registers, each output's source.

    python3 tools/re/fabric/trace.py IMAGE MAP.json [--offset 0x20] [--registers] [--clocks]

IMAGE as for fpgaio.py (a flash dump, .bin or .bit); MAP.json from fabric.py learn. Takes about 20 s, offline, touches
no hardware. Address decoders are found by their truth tables and put in order by comparing the registers they select
with docs/re/fpga-registers.md; the order of the data balls is the one traced in V6.1.0, checked against carry chains.
The output describes someone else's image: keep it out of git. docs/gateware-tracing.md
"""
import argparse
import collections
import itertools
import os
import re

import fabric
from fabric import fpgaio

REGISTERS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../docs/re/fpga-registers.md")
READS = {"D14": 0, "E15": 0}                          # NE and NOE low: the strobes of a decoder that acts on a read
DATA = "C15 C16 E16 F15 C11 A11 B12 A12 C13 A13 B14 C10 E10 A14 B15 B16".split()  # D0 to D15
# vtk wire of the clock network by the bits a ctmux sets for one clock, from our designs with clocks and strobes.
VTK = {"": 0, "S0S1": 1, "S0S2": 2, "S0S3": 3, "S0S4": 4, "Z0Z1": 6, "S0S2Z0Z1": 8, "S0S3Z0Z1": 9, "S0S4Z0Z1": 10,
       "S0S5Z0Z1": 11, "Z0Z2": 12, "S0S2Z0Z2": 14, "S0S4Z0Z2": 16, "S0S5Z0Z2": 17, "Z0Z3": 18, "S0S1Z0Z3": 19,
       "S0S2Z0Z3": 20, "S0S4Z0Z3": 22, "Z0Z4": 24, "S0S1Z0Z4": 25, "S0S2Z0Z4": 26, "S0S3Z0Z4": 27, "Z0Z5": 30}
# Where logic enters the clock network: tiles whose clk0 and clk1 lead there.
ENTRIES = ((0, 36), (0, 37), (40, 36), (40, 37), (19, 0), (20, 0), (19, 71), (20, 71))


def pad_tile(site):
    """(x, y, pad) of a site such as pl47c."""
    e, c, p = re.fullmatch(r"p([lrtb])(\d+)([a-d])", site).groups()
    c = int(c)
    return dict(l=(0, c), r=(fabric.XM, c), t=(c, fabric.YM), b=(c, 0))[e] + (ord(p) - 97,)


def documented():
    """Registers docs/re/fpga-registers.md lists as written, and those only read."""
    written, read = set(), set()
    with open(REGISTERS) as f:
        for line in f:
            m = re.match(r"\| ((?:`[0-9A-F]{2}`[-/, ]*)+)[^|]*\|[^|]*\| ([RW/]+) ?\|", line)
            if not m:
                continue
            w = [int(v, 16) for v in re.findall(r"`([0-9A-F]{2})`", m[1])]
            if len(w) == 2 and re.search(r"`[0-9A-F]{2}`-`[0-9A-F]{2}`", m[1]):
                w = list(range(w[0], w[1] + 1))
            (written if "W" in m[2] else read).update(w)
    return written, read - written


def split_reads(found):
    """({clock: decoder} of the writes, the same of the reads): a register may be clocked by the read of an index (V8
    clears a flag so), which is no write and must not hide a strobe all the writes share."""
    reads = {c: d for c, d in found.items() if READS.items() <= d.items()}
    return {c: d for c, d in found.items() if c not in reads}, reads


class Trace:
    def __init__(self, image, db, offset):
        self.n = fabric.Net(fabric.Image(image, db, offset), db)
        self.balls = fpgaio.decode(self.n.im.bits, fpgaio.load_db())
        self.at = {pad_tile(r["site"]): b for b, r in self.balls.items()}
        self.index = {}  # clock source of a register: its index
        self.address, self.strobes = [], []
        self.codes = {}
        self.regs = self.clocked_by_logic()
        self.solve_address()

    def ball(self, g):
        """Ball a source is the input of."""
        if g[0] == "block":
            m = re.match(r"pad\[(\d)\]\.", g[3])
            if m:
                return self.at.get((g[1], g[2], int(m[1])))
        return None

    def slices(self):
        for xy, (t, _) in self.n.im.named.items():
            if t == "plb":
                for k in range(4):
                    yield xy + (k,)

    def clocked_by_logic(self):
        out = collections.defaultdict(list)
        for x, y, k in self.slices():
            if not self.n.driven(x, y, "clk%d" % (k // 2)):
                continue
            for i in (0, 1):
                g = ("cell", x, y, k, "q", i)
                p = self.n.inputs(g)[1]
                if p["d"][0] not in ("none", "const") and p["clk"][0] == "cell":
                    out[p["clk"]].append((g, p["d"]))
        return out

    def decoder(self, g):
        """{ball: level} for a source that is active for exactly one combination of balls."""
        leaf, tab = self.n.table(g)
        names = [self.ball(c) for c in leaf]
        if not tab or sum(tab) != 1 or None in names:
            return None
        at = tab.index(1)
        return {b: at >> (len(names) - 1 - i) & 1 for i, b in enumerate(names)}

    def solve_address(self):
        found = {c: d for c, d in ((c, self.decoder(c)) for c in self.regs) if d and len(d) >= 10}
        found, self.on_read = split_reads(found)
        used = collections.Counter(b for d in found.values() for b in d)
        common = [b for b, c in used.items() if c == len(found)]
        levels = {b: {d[b] for d in found.values()} for b in common}
        self.strobes = {b: min(v) for b, v in sorted(levels.items()) if len(v) == 1}
        self.address = sorted(set(common) - set(self.strobes))
        if len(self.address) != 8:
            raise SystemExit("found %d address balls, not 8: %s" % (len(self.address), self.address))
        written, read = documented()
        codes = {c: tuple(d[b] for b in self.address) for c, d in found.items()}
        best = []
        for order in itertools.permutations(range(8)):
            got = {sum(v << s for v, s in zip(c, order)) for c in set(codes.values())}
            best.append((len(got & written) - len(got & read), order, got))
        best.sort(key=lambda r: -r[0])
        if best[0][0] == best[1][0]:
            raise SystemExit("two orders of the address balls fit equally well (%d registers)" % best[0][0])
        self.score = best[0][0], len(best[0][2]), best[1][0], sorted(best[0][2] - written)
        self.order = dict(zip(self.address, best[0][1]))
        self.index = {c: self.number(d) for c, d in found.items()}
        self.on_read = sorted(self.number(d) for d in self.on_read.values())

    def number(self, levels):
        return sum(levels[b] << s for b, s in self.order.items())

    def register(self, clock):
        """Index of the register a source writes, or None."""
        if clock[0] != "cell":
            return None
        if clock not in self.index:
            d = self.decoder(clock)
            self.index[clock] = self.number(d) if d and set(self.order) <= set(d) else None
        return self.index[clock]

    def name(self, g, deep=True):
        b = self.ball(g)
        if b:
            return "D%d" % DATA.index(b) if b in DATA else b
        if g[0] == "clock":
            return g[1]
        if g[0] == "const":
            return str(g[1])
        if g[0] != "cell":
            return "unset" if g[0] == "none" else " ".join(map(str, g))
        if g[4] == "q":
            p = self.n.inputs(g)[1]
            r = self.register(p["clk"])
            if r is not None:
                return "%02X.%s" % (r, self.name(p["d"], False))
            return "reg x%dy%d_%d.%d@%s" % (g[1:4] + (g[5], p["clk"][1] if p["clk"][0] == "clock" else "logic"))
        r = self.register(g)
        if r is not None:
            return "write %02X" % r
        if not deep:
            return "logic"
        leaf, cells = self.n.cone(g)
        what = collections.Counter(re.sub(r"reg x.*@", "regs on ", self.name(c, False)) for c in leaf if c[0] != "none")
        return "logic, %d cells, from %s" % (cells, ", ".join("%d %s" % (c, w) if c > 1 else w
                                                             for w, c in sorted(what.items(), key=lambda t: t[0])))

    def pad_clock(self, ball):
        """Clock of a pad's own register: pads c and d use the neighbouring tile's wires."""
        site = self.balls[ball]["site"]
        x, y, p = pad_tile(site)
        if p > 1:
            x, y = (x + 1, y) if site[1] in "tb" else (x, y - 1)
        w = "clk%d" % (0 if p in (0, 3) else 1)
        return self.n.src(x, y, w) if self.n.driven(x, y, w) else None

    def pad_wire(self, x, y, pad, pin):
        """(wire, "") of a pad's pin; one our designs never used gets the place all its likes on that side have."""
        pin = "pad[%d].%s" % (pad, pin)
        a = self.n.into.get((x, y, pin))
        if a:
            return a, ""
        side = (lambda u, v: u == x) if x in (0, fabric.XM) else (lambda u, v: v == y)
        off = {(w[0] - u, w[1] - v, w[2]) for (u, v, q), w in self.n.into.items() if q == pin and side(u, v)}
        if len(off) != 1:
            return None, ""
        dx, dy, w = off.pop()
        return (x + dx, y + dy, w), " (wire inferred from its likes)"

    def outputs(self):
        for b, r in self.balls.items():
            if r["direction"] not in ("out", "in/out"):
                continue
            x, y, p = pad_tile(r["site"])
            row = []
            for pin in ("do[0]", "do[1]", "ts", "ce", "rst"):
                a, how = self.pad_wire(x, y, p, pin)
                g = self.n.src(*a) if a else None
                if g and g[0] != "none" and not (pin == "ts" and g == ("const", 0)):
                    row.append("%s = %s" % (pin.replace("[0]", ""), self.name(g) + how))
                    if pin.startswith("do") and g[0] == "cell" and g[4] == "q" and " = reg " in row[-1]:
                        row.append("its input = " + self.name(self.n.inputs(g)[1]["d"]))
            c = self.pad_clock(b) if r["registers"] else None
            if c:
                row.append("pad clock = " + self.name(c))
            yield b, r["direction"], "+".join(r["registers"]), "; ".join(row) or "not found"

    def reads(self):
        """({strobe: level}, indexes) the data balls answer reads at, by their output enable; or None."""
        for b in DATA:
            a, _ = self.pad_wire(*pad_tile(self.balls[b]["site"]), "ts")
            leaf, tab = self.n.table(self.n.src(*a)) if a else ([], None)
            names = [self.ball(c) for c in leaf]
            if not tab or not set(self.order) <= set(names) or len(set(tab)) != 2:
                continue
            rare = int(sum(tab) * 2 < len(tab))  # driven for the fewer combinations
            on = [{n: i >> (len(names) - 1 - j) & 1 for j, n in enumerate(names)}
                  for i, v in enumerate(tab) if v == rare]
            strobes = {n: {e[n] for e in on} for n in names if n not in self.order}
            if all(len(v) == 1 for v in strobes.values()):
                return {n: v.pop() for n, v in strobes.items()}, sorted({self.number(e) for e in on})
        return None

    def data_votes(self):
        """(rising, not): neighbours along a register's carry chain; its bits must rise."""
        home = {}
        for c, regs in self.regs.items():
            for g, d in regs:
                if self.ball(d) in DATA and self.index.get(c) is not None:
                    home[g] = self.index[c], DATA.index(self.ball(d))
        chain = collections.defaultdict(list)
        for x, y, k in self.slices():
            if self.n.carry(x, y, k):
                for i, pin in itertools.product((0, 1), "abcde" if k > 1 else "abcd"):
                    g = self.n.src(x, y, pin + str(2 * k + i))
                    if g in home:
                        chain[home[g][0], x, k // 2].append((y, k, i, pin, home[g][1]))
        up = [a[4] <= b[4] for v in chain.values() for a, b in itertools.pairwise(sorted(v))]
        return sum(up), len(up) - sum(up)

    def clocks(self):
        for k, (_, on) in sorted((k, v) for k, v in self.n.im.named.items() if isinstance(k, str) and "ctmux" in k):
            base = 8 if k.endswith(("y19", "y55")) else 0
            bits = sorted((m[1], int(m[2])) for m in (re.fullmatch(r"MC1_([SZ])_(\d+)", z) for z in on) if m)
            used = {int(re.search(r"EN_(\d+)", z)[1]) for z in on if "SP_EN" in z}
            row = []
            for m in range(8):
                s = "".join("%s%d" % (a, i - 6 * m) for a, i in bits if 6 * m <= i < 6 * m + 6)
                if base + m in used:
                    row.append("gclk%d = vtk%s" % (base + m, VTK.get(s, "? (%s)" % s)))
            yield k + ": " + ", ".join(row)
        for xy in ENTRIES:
            for w in ("clk0", "clk1"):
                if self.n.driven(*xy, w):
                    yield "into the clock network at x%dy%d %s: %s" % (*xy, w, self.name(self.n.src(*xy, w)))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("image")
    p.add_argument("map")
    p.add_argument("--offset", type=lambda v: int(v, 0))
    p.add_argument("--registers", action="store_true", help="list every register the decoders write and its data bits")
    p.add_argument("--clocks", action="store_true", help="list the clock network's settings and what logic feeds it")
    a = p.parse_args()
    t = Trace(a.image, fabric.load(a.map), a.offset)
    im = t.n.im
    print("%d of %d set bits named, %d unknown to the map" % (len(im.used), len(im.bits), len(im.bits) - len(im.used)))
    print("address, bit 0 first: %s; strobes, the same in every write: %s"
          % (" ".join(sorted(t.order, key=t.order.get)), " ".join("%s=%d" % v for v in t.strobes.items())))
    print("  %d of %d decoded registers are documented as written (next best order: %d); not documented: %s"
          % (t.score[0], t.score[1], t.score[2], " ".join("%02X" % v for v in t.score[3]) or "none"))
    if t.on_read:
        print("registers clocked by a read (NE and NOE low) at: %s" % " ".join("%02X" % v for v in t.on_read))
    r = t.reads()
    if r:
        new = sorted(set(r[1]) - documented()[1])
        print("data balls drive at %s, for %d indexes; not documented as only read: %s"
              % (" ".join("%s=%d" % v for v in r[0].items()), len(r[1]), " ".join("%02X" % v for v in new) or "none"))
    v = t.data_votes()
    print("data as in V6.1.0, bit 0 first: %s; along carry chains %d neighbours rise, %d don't" % ((" ".join(DATA),) + v))
    if a.registers:
        rows = collections.defaultdict(set)
        for c, regs in t.regs.items():
            if t.index.get(c) is not None:
                rows[t.index[c]].update(t.name(d, False) for _, d in regs)
        for r, s in sorted(rows.items()):
            print("  %02X %s" % (r, " ".join(sorted(s, key=lambda z: (len(z), z)))))
    if a.clocks:
        print(*t.clocks(), sep="\n")
    for b, way, regs, row in t.outputs():
        print("%-4s %-7s %-10s %s" % (b, way, regs, row))
    if t.n.note:
        print("left open on the way:", dict(t.n.note))
    if v[1] or not v[0]:
        raise SystemExit("the carry chains don't confirm the data balls' order: every D0-D15 above is unproven")
    if set(t.strobes.values()) != {0}:
        raise SystemExit("a strobe is high in writes: not the bus known from V6.1.0")


if __name__ == "__main__":
    main()
