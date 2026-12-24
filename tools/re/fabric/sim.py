#!/usr/bin/env python3
"""Run traced logic clock by clock, and check that against designs whose Verilog is known.

    python3 tools/re/fabric/sim.py --check WORK MAP      # WORK/resets/s*, from designs.py

As a module: Sim(net, outputs) takes every register the outputs depend on that shares the first one's clock; step() is
one clock. What it doesn't run (other clocks, balls, memories) is an input, 0 unless set. docs/gateware-tracing.md
"""
import argparse
import glob
import os
import random
import re
import sys

import fabric


class Sim:
    """state: {register: 0/1}; inputs: {source: 0/1}; value(source) evaluates logic in the present state."""

    def __init__(self, net, outputs, clock=None):
        self.n, self.state, self.inputs, self.code, self.lines = net, {}, {}, {}, []
        self.clock, self.regs = clock, {}
        self.foreign, self.falling = set(), set()    # registers it can't play: another clock, the falling edge
        todo, seen = list(outputs), set()
        while todo:
            g = todo.pop()
            if g in seen or g[0] != "cell":
                continue
            seen.add(g)
            if g[4] != "q":
                todo += self.pins(g)
                continue
            r = net.inputs(g)[1]
            self.clock = self.clock or r["clk"][:2]
            if r["clk"][:2] == self.clock:
                self.regs[g] = r, net.setup(g)
                todo += [r["d"], r["ce"], r["sr"]]
                if self.regs[g][1]["falling"]:
                    self.falling.add(g)
            else:
                self.foreign.add(g)
        self.slot = {}
        self.reset()
        # The whole next state as one compiled function: the panel's 80,000 clocks a frame need it
        out = [(g, self.next_of(g)) for g in self.regs]
        body = ["def nxt(S, I):"] + [" " + x for x in self.lines] + [" return [%s]" % ", ".join(x for _, x in out)]
        space = {}
        exec("\n".join(body), space)
        self.nxt, self.order = space["nxt"], [g for g, _ in out]

    def reset(self):
        self.vec = [0] * len(self.regs)
        for i, g in enumerate(self.regs):
            self.slot[g] = i
            self.vec[i] = self.regs[g][1]["value"]

    def pins(self, g):
        """What a logic output depends on, for an adder also the cell below it."""
        kind, ins = self.n.inputs(g)
        below = self.below(g) if kind == "carry" else None
        return list(ins.values()) + ([below] if below else [])

    def below(self, g):
        _, x, y, k, o, i = g
        if k < 2:
            c = ("cell", x, y, k, "f", 0) if i else ("cell", x, y, 0, "f", 1) if k else ("cell", x, y - 1, 1, "f", 1)
        elif o == "fx":
            c = ("cell", x, y, k, "f", i)
        else:
            c = ("cell", x, y, k, "fx", 0) if i else (
                ("cell", x, y, 2, "fx", 1) if k == 3 else ("cell", x, y - 1, 3, "fx", 1))
        return c if c[2] >= 0 and self.n.type_at(x, c[2]) == "plb" and self.n.carry(x, c[2], c[3]) else None

    def name(self, text):
        self.lines.append("v%d = %s" % (len(self.lines), text))
        return "v%d" % (len(self.lines) - 1)

    def expr(self, g, undriven="1"):
        if g[0] == "const":
            return str(g[1])
        if g[0] == "none":
            return undriven
        if g in self.slot:
            return "S[%d]" % self.slot[g]
        if g[0] != "cell" or g[4] == "q":
            return "I.get(%r, 0)" % (g,)
        if g not in self.code:
            self.code[g] = self.adder(g)[0] if self.n.inputs(g)[0] == "carry" else self.lut(g)
        return self.code[g]

    def lut(self, g):
        _, x, y, k, o, i = g
        ins, names, tab = self.n.inputs(g)[1], self.n.tables(x, y, k, o, i), []
        for nm in names:
            j = 2 * k + int(nm[-1])
            at = "|".join("%s<<%d" % (self.expr(ins[c + str(j)]), b) for b, c in enumerate("abcd") if c + str(j) in ins)
            tab.append("(%d >> (%s) & 1)" % (self.n.lut(x, y, nm, k), at or "0"))
        if len(tab) == 2:
            sel = self.expr(ins["mi%d" % (2 * k) if k < 2 else "e%d" % (2 * k + i)])
            return self.name("%s if %s else %s" % (tab[1], sel, tab[0]))
        return self.name(tab[0])

    def adder(self, g):
        """(sum, carry) of one bit: below 2 a slice adds a + b, above it a + d and b + e."""
        if ("sum", g) not in self.code:
            _, x, y, k, o, i = g
            j, below = 2 * k + i, self.below(g)
            ci = self.adder(below)[1] if below else "0"
            nm = "LUT%d" % i if k < 2 else "LUT%s%d" % ("G" if o == "fx" else "F", i)
            t, pins = self.n.lut(x, y, nm, k), "abc" + ("e" if o == "fx" else "d")
            src = [self.n.src(x, y, c + str(j)) for c in pins]
            at = self.name("|".join("%s<<%d" % (self.expr(s), b) for b, s in enumerate(src)))
            same = self.name("%d >> %s & 1" % (t, at))
            own = "%d >> (%s & 3) & 1" % (t, at)    # the table's word for its two low pins, inverted in a subtraction
            self.code["sum", g] = self.name("%s ^ %s" % (same, ci)), self.name("%s if %s else %s" % (ci, same, own))
        return self.code["sum", g]

    def next_of(self, g):
        r, how = self.regs[g]
        d, hold = self.expr(r["d"]), "S[%d]" % self.slot[g]
        if r["ce"][0] != "none":
            ce = self.expr(r["ce"])
            d = "(%s if %s else %s)" % ((hold, ce, d) if how["ce_low"] else (d, ce, hold))
        if r["sr"][0] != "none":
            sr = self.expr(r["sr"])
            d = "(%s if %s else %s)" % ((d, sr, how["value"]) if how["sr_low"] else (how["value"], sr, d))
        return d

    def step(self):
        self.vec = self.nxt(self.vec, self.inputs)

    def value(self, g):
        """Of a register or of logic, worked out directly (slow)."""
        if g in self.slot:
            return self.vec[self.slot[g]]
        if not hasattr(self, "seek"):
            self.seek = {}
        if g not in self.seek:
            keep, self.lines, code, self.code = self.lines, [], self.code, {}
            e = self.expr(g)
            body = ["def f(S, I):"] + [" " + x for x in self.lines] + [" return " + e]
            space = {}
            exec("\n".join(body), space)
            self.lines, self.code, self.seek[g] = keep, code, space["f"]
        return self.seek[g](self.vec, self.inputs)


# ---- the check ----

def bit(v, i):
    return v >> i & 1


def verilog(text):
    """For the lines designs.py resets() writes: {first register bit: function(state, d) of the byte's next value},
    {the same: the bits it uses}, the lines not read."""
    number = r"(?:r|d)\[\d+\]"
    out, need, left = {}, {}, []

    def get(name, r, d):
        w, i = re.fullmatch(r"(\w)\[(\d+)\]", name).groups()
        return (r if w == "r" else d)[int(i)]

    for line in text.splitlines():
        m = re.match(r"always @\(\w+ ck0.*?\) if \((!?)(%s)\) r\[\d+:(\d+)\] <= 8'd(\d+); else (?:if \((!?)(%s)\) )?"
                     r"r\[\d+:\d+\] <= (.*);$" % (number, number), line)
        if not m:
            left += [line] if re.search(r"\br\[\d+:\d+\] <=", line) else []
            continue
        low, rst, base, val, clow, ce, new = m.groups()

        def nxt(r, d, low=low, rst=rst, base=int(base), val=int(val), clow=clow, ce=ce, new=new):
            if get(rst, r, d) == (not low):
                return val
            byte = lambda i: sum(r[i + q] << q for q in range(8))
            if ce and get(ce, r, d) == bool(clow):
                return byte(base)
            a = [int(x) for x in re.findall(r"r\[\d+:(\d+)\]", new)]
            if " + 1" in new:
                return byte(a[0]) + 1 & 255
            if " + " in new:
                return byte(a[0]) + byte(a[1]) & 255
            if " - " in new:
                return byte(a[0]) - byte(a[1]) & 255
            return byte(a[0]) ^ (255 if "^" in new and get(re.search(r"\{8\{(.*?)\}\}", new)[1], r, d) else 0)
        out[int(base)] = nxt
        need[int(base)] = {"r[%s]" % base} | {x for x in re.findall(number, line)} | {
            "r[%d]" % i for a in re.findall(r"r\[\d+:(\d+)\]", line) for i in range(int(a), int(a) + 8)}
    return out, need, left


def check(work, path, states=60):
    db, total, wrong, skipped = fabric.load(path), 0, 0, 0
    for d in sorted(glob.glob(os.path.join(work, "resets", "s*"))):
        net = fabric.Net(fabric.Image(os.path.join(d, "x.bin"), db), db)
        rules, need, left = verilog(open(os.path.join(d, "top.v")).read())
        text, cell = open(os.path.join(d, "phy.pnl")).read(), {}
        place = dict(re.findall(r"\tinstance (\S+).*?location (\S+?);", text, re.S))
        for block in text.split("\tnet ")[1:]:
            name = re.match(r"((?:r|d)\[\d+\])\s", block)
            q = re.search(r"(\S+), q\[(\d)\];", block)
            if name and q:
                x, y, k = map(int, re.findall(r"\d+", place[q[1]])[:3])
                cell["cell", x, y, k, "q", int(q[2])] = name[1]
            q = re.search(r"(\S+), diq\[0\];", block)
            if name and q:  # registers in the pads
                x, y, k = map(int, re.findall(r"\d+", place[q[1]])[:3])
                cell["block", x, y, "pad[%d].diq[0]" % k] = name[1]
        mine = [g for g, n in cell.items() if n[0] == "r"]
        s = Sim(net, mine)
        r_ = random.Random(1)
        bad = set()
        # TD merged or dropped some registers: random states would contradict what it knew of them, so skip their users
        names = set(cell.values())
        fair = {b: f for b, f in rules.items() if need[b] <= names}
        skipped += len(rules) - len(fair)
        for _ in range(states):
            r, dq = [r_.randrange(2) for _ in range(8 * len(rules) + 8)], [r_.randrange(2) for _ in range(64)]
            for g, i in s.slot.items():
                n = cell.get(g)
                s.vec[i] = (r if n[0] == "r" else dq)[int(n[2:-1])] if n else 0
            for g, n in cell.items():
                if g not in s.slot:
                    s.inputs[g] = (r if n[0] == "r" else dq)[int(n[2:-1])]
            s.step()
            for base, rule in fair.items():
                v = rule(r, dq)
                for g in mine:
                    i = int(cell[g][2:-1])
                    if base <= i < base + 8 and g in s.slot:
                        total += 1
                        if s.vec[s.slot[g]] != bit(v, i - base):
                            bad.add((cell[g], g[1:]))
        unknown = [g for g in s.slot if g not in cell]
        wrong += len(bad)
        print("%s: %d registers, %d by name of %d, %d not by name, %d lines not read, %d wrong %s"
              % (d, len(s.slot), len(mine), 8 * len(rules), len(unknown), len(left), len(bad), sorted(bad)[:4]))
    print("%d next states compared, %d registers wrong; %d bytes skipped, as TD merged a register they use"
          % (total, wrong, skipped))
    return wrong or not total


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--check", action="store_true", required=True)
    p.add_argument("work")
    p.add_argument("map")
    a = p.parse_args()
    sys.exit(bool(check(a.work, a.map)))


if __name__ == "__main__":
    main()
