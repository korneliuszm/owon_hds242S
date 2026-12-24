#!/usr/bin/env python3
"""The generator of an Owon image, run from its traced logic and compared with our model (gateware/sim/gen_model.py).

    python3 tools/re/fabric/stockgen.py IMAGE MAP [--verdict]     # --verdict: each behaviour against V6.1.0's

Runs the phase, square, table-load and write logic on the generator's clock with bus writes as gen.c makes them. The
block RAMs and the multiplier at x16y0 are outside the map: the table is played as written and the product worked out
here, both stated where used. Every place is found from the DAC's balls backwards by what the logic does, checked on
V6.1.0 and V8; one that can't be proven ends the run. Only numbers come out. docs/gateware-tracing.md
"""
import collections
import itertools
import os
import random
import sys

import trace
from sim import Sim
from stocknums import Stock

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../gateware/sim"))
import gen_model  # noqa: E402

SQ = gen_model.SQUARE_STEP
DAC = "A10 B10 A9 C9 A8 B8 A7 C7 A6 B6 A5 B5 A4 C4".split()     # bits 0-13
HOLDS = [0x88, 0x89, 0x8A]                           # LOW's words: in V6.1.0 their strobes go over clock nets
# V6.1.0's behaviour, for --verdict. Its offset's constant is FFFF; sim.py reads FFFE there (docs/gateware-tracing.md)
V6 = {"phase starts after 82 (square's, table's)": (3, 4), "table address = phase bits 47-35, clocks later": (3, 4),
      "80 alone changes the step before 82": True, "square's engine at 8B =": (1,), "sample forced to 0 at 8B =": (4,),
      "a square's period as the model's (4 cases)": True, "85 alone changes a hold before 87": True,
      "LOW = 100 holds at first after 82, then": (102, 101), "forced sample follows a hold by, clocks": 4,
      "write counter after 8191, 8192 writes": (8191, 0), "load mode after 0, 1, 8191 writes, 83": (1, 1, 0, 1),
      "DAC while 90 = 0": 0x2000, "registers from the sum to the ball": 3, "offset beside the product": 0xFFFF}


def runs(seq):
    return [(v, len(list(g))) for v, g in itertools.groupby(seq)]


def refuse(why):
    raise SystemExit("the generator isn't built as in V6.1.0 and V8: %s; not compared" % why)


def mux(leaf, tab):
    """(select, its input at 0, its input at 1) of a two-way selector's truth table; None for any other logic."""
    if len(leaf) != 3 or not tab:
        return None
    rows = list(zip(itertools.product((0, 1), repeat=3), tab))
    fits = [p for p in itertools.permutations(range(3)) if all(r[p[2] if r[p[0]] else p[1]] == v for r, v in rows)]
    return tuple(leaf[i] for i in fits[0]) if len(fits) == 1 else None


def roles(rows):
    """Which of three controls forces a sample, gives its level and picks its memory; rows: {(3 controls, 2 memory
    bits): next sample}. None unless exactly one reading fits: level while forced, else one memory or the other."""
    fits = {(f, v, b) for f, v, b in itertools.permutations(range(3)) for turn in (0, 1)
            if all(got == (c[v] if c[f] else c[3 + (c[b] ^ turn)]) for c, got in rows.items())}
    return fits.pop() if len(fits) == 1 else None


def order_holds(nets, stop, long=70000):
    """{strobe net: 88, 89 or 8A} by how long LOW holds with a 1 in that net's register alone; stop(net, limit) is that
    time, None past the limit. 88's 1 is a clock, 89's 65,536, 8A's doesn't end. None if the three don't do so."""
    near = {c: stop(c, 300) for c in nets}
    low = [c for c in nets if near[c]]
    if len(nets) != 3 or len(low) != 1:
        return None
    far = {c: stop(c, long) for c in nets if c != low[0]}
    mid = [c for c in far if far[c] == near[low[0]] + 65535]
    top = [c for c in far if far[c] is None]
    return {low[0]: 0x88, mid[0]: 0x89, top[0]: 0x8A} if len(mid) == len(top) == 1 else None


class Gen:
    """The traced generator: the 14 sample registers into the multiplier and every register on its clock behind."""

    def __init__(self, k):
        self.k, self.n, self.t = k, k.n, k.t
        n = self.n
        self.clk = k.clock("A10")
        self.regs = list(self.on_clock())
        self.by_d = collections.defaultdict(list)
        for g in self.regs:
            self.by_d[n.inputs(g)[1]["d"]].append(g)
        self.sums, self.products, self.offsets, self.tail = self.output()
        # The multiplier at x16y0 is unmapped: its pins are those of dsp[0] at x16y27, 27 rows down
        self.a = [n.src(*self.shift(n.into[16, 27, "dsp[0].a[%d]" % i])) for i in range(14)]
        self.b = [n.src(*self.shift(n.into[16, 27, "dsp[0].b[%d]" % i])) for i in range(16)]
        self.sample_stage()
        self.load_stage()
        self.writes()
        self.s = Sim(n, self.a + [self.force, self.level, self.bank, self.load] + self.count + self.address)
        if self.s.clock != ("clock", self.clk) or self.s.falling:
            refuse("its registers aren't all on the DAC's clock")
        self.flags()
        self.ball = {}
        for g in self.s.regs:
            for q in ("d", "ce", "sr"):
                for c in n.cone(self.s.regs[g][0][q])[0]:
                    if c[0] == "block" and self.t.ball(c):
                        self.ball[self.t.ball(c)] = c
        self.watch, self.rows = [], []
        self.idle()

    @staticmethod
    def shift(w):
        return w[0], w[1] - 27, w[2]

    def nm(self, g):
        return "x%dy%d_%d%s%d" % g[1:] if g[0] == "cell" else self.t.name(g, False)

    def on_clock(self):
        for x, y, k in self.t.slices():
            for i in (0, 1):
                g = ("cell", x, y, k, "q", i)
                if self.n.inputs(g)[1]["clk"][:2] == ("clock", self.clk):
                    yield g

    def logic(self):
        for x, y, k in self.t.slices():
            for o, i in itertools.product(("f", "fx"), (0, 1)):
                c = ("cell", x, y, k, o, i)
                kind, ins = self.n.inputs(c)
                if kind == "lut":
                    yield c, ins

    def is_reg(self, g):
        return g[0] == "cell" and g[4] == "q"

    def leaves(self, g):
        """What a source depends on through logic alone, without unset wires and constants."""
        return {c for c in self.n.cone(g)[0] if c[0] not in ("const", "none")}

    # ---- the places, from the DAC backwards ----

    def output(self):
        """For each DAC bit its adder, the two numbers it adds (the multiplier's product, the offset) and the registers
        from the adder to the ball."""
        n, sums, products, offsets, tails = self.n, [], [], [], set()
        for i, ball in enumerate(DAC):
            g, tail = self.k.pin(ball), int(bool(self.t.balls[ball]["registers"]))
            while self.is_reg(g) and tail < 8:
                if n.inputs(g)[1]["clk"][:2] != ("clock", self.clk):
                    refuse("DAC bit %d changes on another clock" % i)
                g, tail = n.inputs(g)[1]["d"], tail + 1
            if g[0] != "cell" or n.inputs(g)[0] != "carry":
                refuse("no adder before DAC bit %d" % i)
            _, x, y, k, o, j = g
            two = [n.src(x, y, p + str(2 * k + j)) for p in ("ab" if k < 2 else "be" if o == "fx" else "ad")]
            wire = [w[1:] for w, p in n.out.items() if p == [(16, 27, "dsp[0].p[%d]" % (16 + i))]]
            mine = [c for c in two if c[0] == "block?" and (c[2] + 27, c[3]) in wire]
            if len(mine) != 1:
                refuse("DAC bit %d doesn't add bit %d of the product" % (i, 16 + i))
            sums.append(g)
            products += mine
            offsets.append(two[1 - two.index(mine[0])])
            tails.add(tail)
        if len(tails) != 1:
            refuse("the DAC's bits pass through different numbers of registers")
        return sums, products, offsets, tails.pop()

    def memory(self, g):
        """(memory bits, control registers) that the register before a sample register depends on."""
        leaf = set().union(*(self.leaves(self.n.inputs(g)[1][q]) for q in ("d", "ce", "sr")))
        ram = sorted(c for c in leaf if c[0] in ("block", "block?") and not self.t.ball(c))
        return ram, leaf - set(ram)

    def next_of(self, g, env):
        """A register's next value from its leaves'."""
        r, how = self.n.inputs(g)[1], self.n.setup(g)
        if r["ce"][0] != "none":
            refuse("%s has an enable" % self.nm(g))
        if r["sr"][0] != "none" and self.n.value(r["sr"], env, {}) != how["sr_low"]:
            return how["value"]
        return self.n.value(r["d"], env, {})

    def sample_stage(self):
        """The sample's two registers, what forces it, and the one sample bit whose wire isn't in the map."""
        n, lost = self.n, [i for i in range(14) if not self.is_reg(self.a[i])]
        have = [g for g in self.a if self.is_reg(g)]
        if len(lost) > 1 or len({n.inputs(g)[1]["sr"] for g in have}) != 1:
            refuse("%d sample bits unread, or no common reset" % len(lost))
        first = [n.inputs(g)[1]["d"] for g in have]
        if not all(self.is_reg(g) for g in first):
            refuse("a sample has one register only")
        controls = self.memory(first[0])[1]
        if len(controls) != 3 or any(len(m) != 2 or c != controls for m, c in map(self.memory, first)):
            refuse("the samples don't share three controls over two memories")
        self.reset = n.inputs(have[0])[1]["sr"]
        if lost:                                     # a pattern our designs never set: the one sample bit left over
            left = [g for g in self.regs if n.inputs(g)[1]["sr"] == self.reset and g not in have and
                    self.is_reg(n.inputs(g)[1]["d"]) and self.memory(n.inputs(g)[1]["d"])[1] == controls]
            if len(left) != 1:
                refuse("%d registers could be sample bit %d" % (len(left), lost[0]))
            self.a[lost[0]] = left[0]
            first.append(n.inputs(left[0])[1]["d"])
            print("multiplier: a%d's wire has a switch pattern the map lacks; the sample bit left over is %s, "
                  "two registers on" % (lost[0], self.nm(n.inputs(first[-1])[1]["d"])))
        controls, found = sorted(controls), set()
        for g in first:
            leaf = controls + self.memory(g)[0]
            found.add(roles({v: self.next_of(g, dict(zip(leaf, v))) for v in itertools.product((0, 1), repeat=5)}))
        if len(found) != 1 or None in found:
            refuse("what forces a sample or picks its memory can't be told")
        self.force, self.level, self.bank = (controls[i] for i in found.pop())

    def load_stage(self):
        """The table's load mode and write counter, from the memory's top address bit: a selector between them."""
        n = self.n
        top = n.inputs(self.bank)[1]["d"]
        m = mux(*n.table(n.inputs(top)[1]["d"])) if self.is_reg(top) else None
        if not m or not all(g in self.regs for g in m):
            refuse("the memory's top address bit doesn't come from a selector")
        self.load, _, high = m

        def controls(g):                             # a reset tied to 0 is none
            return [None if c[0] in ("none", "const") else c for c in (n.inputs(g)[1][q] for q in ("ce", "sr"))]
        self.count = [g for g in Sim(n, [high]).regs if controls(g) == controls(high)]
        self.address = [g for g in self.regs if self.load in n.cone(n.inputs(g)[1]["d"])[0] and
                        (mux(*n.table(n.inputs(g)[1]["d"])) or (0, 0, 0))[::2] in [(self.load, c) for c in self.count]]
        if len(self.address) != 13:
            refuse("%d address bits pass from the phase to the write counter, not 13" % len(self.address))

    # ---- the bus, as stocknums drives it, with the write flags the simulator can't clock ----

    def writes(self):
        """{index: {data bit: its registers}}, TD's copies included, and the same by strobe net."""
        self.data = collections.defaultdict(lambda: collections.defaultdict(list))
        self.nets = collections.defaultdict(lambda: collections.defaultdict(list))
        for x, y, k in self.t.slices():
            for i in (0, 1):
                g = ("cell", x, y, k, "q", i)
                r = self.n.inputs(g)[1]
                b, c = self.t.ball(r["d"]), r["clk"]
                if b in trace.DATA and self.t.index.get(c) is not None:
                    self.data[self.t.index[c]][trace.DATA.index(b)].append(g)
                elif b in trace.DATA and c[0] == "clock" and c[1] in self.k.strobes:
                    self.nets[c[1]][trace.DATA.index(b)].append(g)

    def flags(self):
        """The registers no MCU data goes into: set by NWE, and by 84's strobe where that is a clock net."""
        held = {g: i for v in (self.data, self.nets) for i, bits in v.items() for q in bits.values() for g in q}
        odd = [g for g in self.s.foreign if g not in held]
        self.nwe = [g for g in odd if self.t.ball(self.n.inputs(g)[1]["clk"]) == "D16"]
        self.f84 = [g for g in odd if self.n.inputs(g)[1]["clk"][1] in self.k.strobes]
        if len(self.nwe) != 1 or len(self.f84) > 1 or len(odd) != 1 + len(self.f84):
            refuse("%d registers on other clocks have no known writer" % len(odd))
        for g in self.f84:                           # that it counts the table's writes shows in load_report
            self.data[0x84] = self.nets.pop(self.n.inputs(g)[1]["clk"][1])
        if sorted(self.data[0x84]) != list(range(14)):
            refuse("84 doesn't take D0-D13")
        self.unnamed = sorted({held[g] for g in self.s.foreign if g in held and held[g] in self.nets})
        missing = [i for i in (0x80, 0x81, 0x82, 0x85, 0x86, 0x87, *HOLDS, 0x8B) if i not in self.data]
        if missing != (HOLDS if self.unnamed else []) or len(self.unnamed) != len(missing):
            refuse("%d strobes without an index for %s" % (len(self.unnamed), ["%02X" % i for i in missing]))

    def idle(self):
        s = self.s
        s.inputs[self.ball["D14"]] = s.inputs[self.ball["D16"]] = 1
        for b in self.t.order:
            s.inputs[self.ball[b]] = 0

    def step(self):
        s = self.s
        for f in self.nwe + self.f84:
            if s.value(self.n.inputs(f)[1]["sr"]):
                s.inputs[f] = 0
        if self.watch:
            self.rows.append([s.value(g) for g in self.watch])
        s.step()

    def put(self, bits, v):
        for b, copies in bits.items():
            for g in copies:
                self.s.inputs[g] = v >> b & 1

    def write(self, index, v, low=3, gap=6):
        """NE and NWE low for `low` clocks; registers take the data as the write ends."""
        s = self.s
        for b, at in self.t.order.items():
            s.inputs[self.ball[b]] = index >> at & 1
        s.inputs[self.ball["D14"]] = s.inputs[self.ball["D16"]] = 0
        s.inputs[self.nwe[0]] = 1
        for _ in range(low):
            self.step()
        self.put(self.data.get(index, {}), v)
        if index == 0x84:
            for g in self.f84:
                s.inputs[g] = 1
        self.idle()
        for _ in range(gap):
            self.step()

    def w48(self, base, v):
        for j in range(3):
            self.write(base + j, v >> 16 * j & 0xFFFF)

    def vec(self, regs):
        return self.vec_of(self.s, regs)

    @staticmethod
    def vec_of(s, gs):
        return sum(s.value(g) << i for i, g in enumerate(gs))

    def phase(self, bits):
        return self.vec([bits.get(i, ("const", 0)) for i in range(48)])

    # ---- what needs the running phases ----

    def name_holds(self, stopping):
        """Gives the strobe nets without an index theirs, by LOW's length; leaves the state as it was."""
        if not self.unnamed:
            return
        keep = list(self.s.vec), dict(self.s.inputs)

        def stop(net, limit):
            for c in self.unnamed:
                self.put(self.nets[c], 0)
            self.w48(0x80, SQ)
            while not self.s.value(stopping):        # never in mid-hold: the hold's counter would miss its end
                self.step()
            self.step()
            self.put(self.nets[net], 1)
            seen = 0
            for c in range(limit):
                if self.s.value(stopping):
                    if seen > 1:                     # HIGH, 0 here, holds one clock
                        return seen
                    seen = 0
                else:
                    seen += 1
                self.step()
            return None
        self.write(0x8B, 1)
        self.w48(0x85, 0)
        found = order_holds(self.unnamed, stop)
        if not found:
            refuse("88, 89 and 8A can't be told apart by the holds")
        for c, i in found.items():
            self.data[i] = self.nets[c]
        self.s.vec, self.s.inputs = keep

    def after(self, g):
        """A register and those that only delay it."""
        out, todo = set(), [g]
        while todo:
            g = todo.pop()
            if g not in out:
                out.add(g)
                todo += self.by_d.get(g, [])
        return out

    def engines(self, square, table):
        """Values of 8B that send the square's phase to the memory: from the selector between the two phases' bit 47."""
        one, two, n = self.after(square[47]), self.after(table[47]), self.n
        low = {g: b for b in range(4) for g in self.data[0x8B][b]}
        found = set()
        for c, ins in self.logic():
            a, b = [set(ins.values()) & q for q in (one, two)]
            leaf = self.leaves(c) if len(a) == len(b) == 1 else ()
            if not leaf or not leaf - a - b <= set(low):
                continue
            got = []
            for e, p, q in itertools.product(range(16), (0, 1), (0, 1)):
                env = {g: e >> bit & 1 for g, bit in low.items()} | dict.fromkeys(a, p) | dict.fromkeys(b, q)
                got.append((e, p, q, n.value(c, env, {})))
            pick = tuple(sorted({e for e, p, q, v in got if p != q and v == p}))
            if any(v != (p if e in pick else q) for e, p, q, v in got):
                refuse("the choice between the phases isn't 8B's alone")
            found.add(pick)
        if len(found) != 1:
            refuse("%d choices between the phases found" % len(found))
        return list(found.pop())


def find_phases(gen):
    """The 48-bit accumulators: registers matching bit i of (c - c0) x step, c counted from the write to 82."""
    step = SQ + 0x123456780
    gen.write(0x8B, 0)
    gen.write(0x80, step & 0xFFFF)
    gen.write(0x81, step >> 16 & 0xFFFF)
    gen.watch, gen.rows = list(gen.s.slot), []
    gen.write(0x82, step >> 32)
    for _ in range(300):
        gen.step()
    rows, regs = gen.rows, gen.watch
    gen.watch = []
    found = collections.defaultdict(dict)
    for j, g in enumerate(regs):
        col = [r[j] for r in rows]
        if len(set(col[40:])) < 2:
            continue
        for c0, i in itertools.product(range(12), range(48)):
            if all(col[c] == ((c - c0) * step >> i & 1) for c in range(40, len(rows))):
                if not gen.is_reg(gen.n.inputs(g)[1]["d"]):   # else a delayed copy of an earlier one's bit
                    found[c0][i] = g
    full = {c0: m for c0, m in found.items() if len(m) >= 40}
    if len(full) != 2:
        refuse("%d phase accumulators found" % len(full))
    return [full[c0] for c0 in sorted(full)], sorted(full)


def offset(k, gen):
    """(where the offset beside the product is worked out, its constant c in ((c - 5B) mod 65536) >> 3, wrong values of
    how many, whether sim.py's carry is in doubt there)"""
    n, end = k.n, gen.offsets
    dsp = [i for i, g in enumerate(end) if g == ("block", 16, 18, "dsp[2].p[%d]" % i)]
    if len(dsp) == 14:                               # passed through a multiplier with the other factor 1
        a0 = n.root(*n.into[16, 18, "dsp[2].a[0]"])
        where = "dsp[2] at x16y18 (output register)", "A = 1 (a0 %s, a1-a17 gnd)" % " ".join(map(str, a0))
        end = [n.src(*n.into[16, 18, "dsp[2].b[%d]" % i]) for i in range(13)]
    elif end[13] == ("const", 0):
        where, end = ("the fabric", ""), end[:13]
    else:
        refuse("the number added to the product is neither a multiplier's nor 13 bits from the fabric")
    if not all(gen.is_reg(g) for g in end):
        refuse("the offset's bits aren't registers")
    s, rnd = Sim(n, end), random.Random(1)
    if not s.foreign <= {g for q in gen.data[0x5B].values() for g in q}:
        refuse("the offset takes more than 5B")
    tries, got = list(range(0xFFE0, 0x10000)) + [rnd.randrange(65536) for _ in range(300)], []
    for v in tries:
        for b, copies in gen.data[0x5B].items():
            for g in copies:
                s.inputs[g] = v >> b & 1
        for _ in range(6):
            s.step()
        got.append(sum(s.value(g) << i for i, g in enumerate(end)))
    wrong = {c: sum(g != (c - v & 0xFFFF) >> 3 for v, g in zip(tries, got)) for c in (0xFFFE, 0xFFFF)}
    c = min(wrong, key=wrong.get)
    low = n.inputs(end[0])[1]["d"]                   # down its carry chain to where the borrow comes in
    while s.below(low):
        low = s.below(low)
    doubt = c != 0xFFFF and low[3] > 1 and n.lut(low[1], low[2], "LUTF0", low[3]) == 5
    return where, c, wrong[c], len(tries), doubt


def adder_wrong(gen):
    """Of 300 random products and offsets, how many the DAC's adder doesn't add modulo 2^14."""
    s, rnd, bad = Sim(gen.n, gen.sums, ("clock", gen.clk)), random.Random(2), 0
    for _ in range(300):
        p, q = rnd.randrange(1 << 14), rnd.randrange(1 << 13)
        for pins, v in ((gen.products, p), (gen.offsets, q)):
            for i, g in enumerate(pins):
                if g in s.slot:
                    s.vec[s.slot[g]] = v >> i & 1
                else:
                    s.inputs[g] = v >> i & 1
        bad += gen.vec_of(s, gen.sums) != p + q & 0x3FFF
    return bad


def multiplier(k, gen):
    print("multiplier (x16y0, unmapped): A = sample bits 0-13, B = 5B bits %s" % " ".join(
        str(int(gen.t.name(g, False)[4:])) if gen.t.name(g, False).startswith("5B.D") else "open" for g in gen.b))
    carry = [sorted(c[3] if c[0] == "block" else "x16y%d %s" % (c[2], c[3])
                    for c in (p, q) if c[0] in ("block", "block?")) for p, q in zip(gen.products, gen.offsets)]
    print("   DAC bit 0 adds %s; bit 13 adds %s" % (carry[0], carry[-1]))
    if adder_wrong(gen):
        refuse("the DAC's adder doesn't add the product and the offset")
    (place, other), const, bad, of, doubt = offset(k, gen)
    print("   %s: B = ((%04X - 5B) mod 65536) >> 3, %d of %d values wrong%s" % (
        place, const, bad, of, "; " + other if other else ""))
    worst = collections.Counter()
    for amp in gen_model.AMPS + [0xFFFF, 0x8000, 7, 0]:
        g = gen_model.Gen()
        g.unlocked, g.open, g.on, g.amp, g.table = True, 8, 1, amp, list(range(0, 16384, 2))
        for smp in range(0, 16384, 3):
            g.table[0] = smp
            worst[stock_code(smp, amp, const) - g.code(0)] += 1
    # Only the offset term above is run; the multiplier is outside the map, so its product's bits are assumed
    print("   assumed (multiplier unmapped): DAC = (sample x 5B)[29:16] + B above, mod 2^14; minus our model's"
          " code over %d levels x 5462 samples: %s" % (len(gen_model.AMPS) + 4, dict(sorted(worst.items()))))
    return const if not bad else None, doubt


def stock_code(smp, amp, const):
    return ((smp * amp >> 16) + ((const - amp & 0xFFFF) >> 3)) & 0x3FFF


def decodes(k, gen, squares):
    n, t = k.n, gen.t
    low, zero = {g: b for b in range(4) for g in gen.data[0x8B][b]}, []
    if not gen.leaves(gen.reset) <= set(low):
        refuse("the samples are reset by more than 8B")
    for e in range(16):
        env = {g: e >> b & 1 for g, b in low.items()}
        if n.value(gen.reset, env, {}) != n.setup(gen.a[0])["sr_low"]:
            zero.append(e)
    print("8B: square's accumulator chosen at %s; sample forced to 0 at %s; 8C-8F decoded: %s" % (
        squares, zero, sorted("%02X" % i for i in gen.data if 0x8C <= i <= 0x8F) or "none"))
    r = t.reads()
    print("reads answered among 5B, 80-90: %s" % (sorted("%02X" % i for i in (r[1] if r else ()) if i == 0x5B or
                                                         0x80 <= i <= 0x90) or "none"))
    on = gen.data[0x90][0]
    held = [reset_by(n, k.pin(b), on) for b in DAC]  # 90 = 0 resets them: what they then hold
    print("90 in the phase logic: %s; 90 resets the DAC's registers: %s" % (
        any(g in gen.s.foreign for g in on), None not in held))
    return zero, None if None in held else sum(v << i for i, v in enumerate(held))


def reset_by(n, g, on):
    """The value of the register before a ball that a 0 in one of `on` resets; None if there is none."""
    for _ in range(3):
        if g[0] != "cell" or g[4] != "q":
            return None
        r, how = n.inputs(g)[1], n.setup(g)
        if r["sr"] in on:
            return how["value"] if how["sr_low"] else None
        g = r["d"]
    return None


def square(gen, p38, ce38, hi, lo, clocks):
    gen.write(0x8B, 1)
    gen.w48(0x85, hi)
    gen.w48(0x88, lo)
    gen.w48(0x80, SQ)
    seq = []
    for _ in range(clocks):
        seq.append((gen.phase(p38), gen.s.value(ce38),
                    gen.s.value(gen.force), gen.s.value(gen.level)))
        gen.step()
    return seq


def model_square(hi, lo, clocks):
    g = gen_model.Gen()
    g.unlocked, g.open, g.on, g.engine, g.step, g.half_hi, g.half_lo = True, 8, 1, 1, SQ, hi, lo
    p, hold, out = 0, lo, []
    for _ in range(clocks):
        out.append(p)
        p, hold = g.next(p, hold)
    return out


def period_codes(phases, table):
    """Table codes of one whole period, from the second fall of bit 47 on."""
    top = [p >> 47 for p in phases]
    falls = [c for c in range(1, len(top)) if top[c - 1] and not top[c]]
    a, b = falls[1], falls[2]
    return [table[p >> 35] for p in phases[a:b]], phases[a:b]


def stops(seq):
    """(table index, clocks) of every stop: a run of the enable low."""
    out, c = [], 0
    for v, cnt in runs(x[1] for x in seq):
        if not v:
            out.append((seq[c][0] >> 35, cnt))
        c += cnt
    return out[1:-1]


def square_report(gen, p38, ce38):
    """Whether every period gives the model's codes."""
    table, same = gen_model.square_table(), True
    for hi, lo in ((100, 100), (37, 5), (0x267, 0x267), (0, 0)):
        n_ = 4 * (hi + lo + 20) + 400
        seq = square(gen, p38, ce38, hi, lo, n_)
        top = runs(p >> 47 for p, *_ in seq)[1:-1]
        mine, mp = period_codes(model_square(hi, lo, n_), table)
        theirs, _ = period_codes([p for p, *_ in seq], table)
        print("square HIGH=%d LOW=%d: stock stops (table index, clocks) %s; bit 47 (level, clocks) %s" % (
            hi, lo, stops(seq)[:2], top[:2]))
        print("   model stops (table index, clocks) %s" % [(p >> 35, c) for p, c in runs(mp) if c > 1][:2])
        print("   forced flats (force, level, clocks) %s" % runs((f, lvl) for _, _, f, lvl in seq)[1:5])
        print("   one period, (code, clocks): stock %s" % runs(theirs))
        print("                               model %s" % runs(mine))
        same &= theirs == mine
    return same


def dds_report(gen, p33):
    """80 written alone while the DDS runs: whether the step changes before 82."""
    gen.write(0x8B, 0)
    gen.w48(0x80, 0x10000)
    gen.write(0x80, 0x0100)
    b = []
    for _ in range(4):
        b.append(gen.phase(p33))
        gen.step()
    print("DDS: 80 = 0100 written alone after a step of 10000: the phase then moves by %s a clock (bits 0-1 unread)"
          % sorted("%X" % ((y - x) % (1 << 48)) for x, y in zip(b, b[1:])))
    return any((y - x) % (1 << 48) != 0x10000 for x, y in zip(b, b[1:]))


def load_report(gen):
    regs = gen.count
    seen, vals = [], []
    gen.write(0x83, 0)
    seen.append(("83 = 0", 0, gen.s.value(gen.load), gen.s.value(gen.bank)))
    for i in range(8193):
        vals.append([gen.s.value(g) for g in regs])
        gen.write(0x84, i & 0x3FFF)                  # V8 counts 4 clocks after the write ends, V6.1.0 sooner
        if i in (0, 1, 8190, 8191, 8192):
            for _ in range(8):                       # past the 84 flag's synchroniser
                gen.step()
            seen.append(("%d writes of 84" % (i + 1), i + 1, gen.s.value(gen.load), gen.s.value(gen.bank)))
    vals.append([gen.s.value(g) for g in regs])
    order = {}
    for j in range(len(regs)):
        for b in range(13):
            if all(v[j] == (c >> b & 1) for c, v in enumerate(vals[:8192])):
                order[b] = j
    count = [sum(v[order[b]] << b for b in order) for v in vals]
    playing = list(gen.s.vec), dict(gen.s.inputs)    # the table is in, load mode over
    gen.write(0x83, 1)
    seen.append(("83 = 1", None, gen.s.value(gen.load), gen.s.value(gen.bank)))
    print("table load: the write counter (%d bits, bit order found) reads its write count up to %d writes; "
          "after 8192 writes it reads %d" % (len(order), max(c for c in range(8192) if count[c] == c), count[8192]))
    print("   (when, writes, load mode, RAM bank select): %s" % seen)
    if len(order) != 13:
        refuse("%d bits of the write counter found" % len(order))
    gen.s.vec, gen.s.inputs = playing
    return [regs[order[b]] for b in range(13)], (count[8191], count[8192]), tuple(seen[i][2] for i in (0, 1, 3, 6))


def holds(gen, p38, ce38):
    """(LOW's first hold after a write to 82, its later ones), and how long after a hold's start a sample is forced."""
    seq = square(gen, p38, ce38, 60, 100, 1200)
    low = [c for at, c in stops(seq) if at < 4096]
    halts, flats = ([c for c in range(1, len(seq)) if on(seq[c]) and not on(seq[c - 1])]
                    for on in (lambda r: not r[1], lambda r: r[2]))
    late = {b - a for a, b in zip(halts, flats)}
    return (low[0], *sorted(set(low[1:]))), late.pop() if len(late) == 1 else None


def staging(gen, p38, ce38):
    """A write to 85 alone while the square runs: whether a hold takes it before 87."""
    square(gen, p38, ce38, 100, 100, 600)
    gen.write(0x85, 20)
    later = []
    for _ in range(1200):
        later.append(gen.s.value(ce38))
        gen.step()
    print("85 = 20 written alone mid-run: holds after it %s" % [c for v, c in runs(later)[1:-1] if not v][:4])
    return 21 in [c for v, c in runs(later)[1:-1] if not v]


def address_delay(gen, count, engine, bits):
    """Clocks from a phase's bits 47-35 to the table's address, its bits named by the write counter's beside them."""
    n, at = gen.n, {}
    for g in gen.address:
        at[count.index(mux(*n.table(n.inputs(g)[1]["d"]))[2])] = g
    gen.write(0x8B, engine)
    gen.w48(0x85, 3)
    gen.w48(0x88, 5)
    gen.w48(0x80, SQ)
    phases, rows = [], []
    for _ in range(400):
        phases.append(gen.phase(bits) >> 35)
        rows.append(gen.vec([at[b] for b in range(13)]))
        gen.step()
    fits = [d for d in range(12) if rows[12:] == phases[12 - d:len(phases) - d]]
    return fits[0] if len(fits) == 1 else None


def verdict(got, doubt):
    print("against V6.1.0 (V6 above holds its numbers):")
    for what, want in V6.items():
        show = [("%04X" % v if v is not None else "none fits") if isinstance(want, int) and want > 255 else
                str(v).replace("True", "yes").replace("False", "NO") for v in (got[what], want)]
        same = "same" if got[what] == want else "DIFFERENT"
        if what.startswith("offset") and doubt:
            show[0], same = show[0] + " by sim.py, whose carry into this kind of cell is wrong", "not proven"
        print("   %-52s %s: %s" % (what, show[0], same if same != "DIFFERENT" else same + ", V6.1.0 " + show[1]))


def main():
    args = [a for a in sys.argv[1:] if a != "--verdict"]
    if len(args) != 2:
        sys.exit(__doc__)
    k = Stock(*args)
    gen = Gen(k)
    const, doubt = multiplier(k, gen)
    keep = list(gen.s.vec), dict(gen.s.inputs)
    (square_, table), starts = find_phases(gen)
    squares = gen.engines(square_, table)
    gen.s.vec, gen.s.inputs = keep
    zero, rest = decodes(k, gen, squares)
    (p38, p33), starts = find_phases(gen)
    ce38 = k.n.inputs(p38[min(p38)])[1]["ce"]
    if k.n.setup(p38[min(p38)])["ce_low"]:
        refuse("the square's phase runs while its enable is low")
    print("accumulators: %d and %d bits found, starting %d and %d clocks after a write to 82 begins (reset by its "
          "decode); the first stops in engine 1" % (len(p38), len(p33), starts[0], starts[1]))
    gen.name_holds(ce38)
    got = {"a square's period as the model's (4 cases)": square_report(gen, p38, ce38),
           "85 alone changes a hold before 87": staging(gen, p38, ce38),
           "80 alone changes the step before 82": dds_report(gen, p33)}
    count, wrap, mode = load_report(gen)
    if "--verdict" in sys.argv:
        got |= zip(["LOW = 100 holds at first after 82, then", "forced sample follows a hold by, clocks"],
                   holds(gen, p38, ce38))
        lag = address_delay(gen, count, squares[0], p38), address_delay(gen, count, 0, p33)
        verdict(got | dict(zip([w for w in V6 if w not in got], (
            tuple(starts), lag, tuple(squares), tuple(zero), wrap, mode, rest, gen.tail, const))), doubt)


if __name__ == "__main__":
    main()
