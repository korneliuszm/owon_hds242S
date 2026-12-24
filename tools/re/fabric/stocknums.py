#!/usr/bin/env python3
"""The panel's timing, the setup port, the PWM outputs and the ADC clock's phase steps of an Owon image, by running its
traced logic.

    python3 tools/re/fabric/stocknums.py IMAGE MAP

Nothing but numbers comes out; the table in docs/gateware-tracing.md was written from it.
"""
import itertools
import random
import sys

import fabric
import trace
from sim import Sim


class Stock:
    def __init__(self, image, db):
        self.t = trace.Trace(image, fabric.load(db), None)
        self.n = self.t.n
        self.reg = {}
        for clock, rs in self.t.regs.items():
            a = self.t.index.get(clock)
            if a is not None:
                for g, d in rs:
                    self.reg[a, self.t.name(d, False)] = g
        self.strobes = self.strobe_nets()

    def strobe_nets(self):
        """{clock net: {data bit: register}} of the nets that carry a write strobe, not a clock: every register on it
        acts on the falling edge and takes a data ball. Without a write they never change."""
        nets, other = {}, set()
        for x, y, k in self.t.slices():
            for i in (0, 1):
                g = ("cell", x, y, k, "q", i)
                r = self.n.inputs(g)[1]
                if r["clk"][0] != "clock" or r["d"][0] == "none":   # unused, beside a used one, or a flag
                    continue
                b = self.t.ball(r["d"])
                if not self.n.setup(g)["falling"] or b not in trace.DATA:
                    other.add(r["clk"][1])
                else:
                    nets.setdefault(r["clk"][1], {})[trace.DATA.index(b)] = g
        return {c: v for c, v in nets.items() if c not in other}

    def strobed(self, g):
        c = self.n.inputs(g)[1]["clk"]
        return c[0] == "clock" and c[1] in self.strobes

    def clock(self, ball):
        """The clock an output changes on: its pad register's, else its source register's."""
        c = self.t.pad_clock(ball) if self.t.balls[ball]["registers"] else None
        g = self.pin(ball)
        c = c or (self.n.inputs(g)[1]["clk"] if g[0] == "cell" and g[4] == "q" else None)
        return c[1] if c and c[0] == "clock" else None

    def pin(self, ball):
        x, y, k = trace.pad_tile(self.t.balls[ball]["site"])
        return self.n.src(*self.t.pad_wire(x, y, k, "do[0]")[0])

    def sim(self, outputs, clock=None, held=()):
        """held: other clocks whose registers may stay at their configuration values, each printed."""
        s = Sim(self.n, outputs, ("clock", clock) if clock else None)
        for g in s.foreign:                             # a write strobe's registers stay as configuration left them
            if self.strobed(g):
                s.inputs[g] = self.n.setup(g)["value"]
        # The simulator plays one clock's rising edge: a register on the falling edge or on another clock would be wrong
        # The MCU's write registers are inputs, set by write()
        other = {g for g in s.foreign if not self.strobed(g)} - set(self.reg.values())

        def clock_of(g):
            c = self.n.inputs(g)[1]["clk"]
            return c[1] if c[0] == "clock" else "logic"
        kept = {g for g in other if clock_of(g) in held}
        s.held = sorted(kept)
        for g in s.held:
            s.inputs[g] = self.n.setup(g)["value"]
            print("   held at its configuration value %d: %s" % (s.inputs[g], self.t.name(g, False)))
        if s.falling or other - kept:
            raise SystemExit("%d registers on the falling edge, %d on another clock behind %s: the simulator can't "
                             "play them" % (len(s.falling), len(other - kept), outputs))
        return s

    def write(self, s, index, value):
        for b in range(16):
            g = self.reg.get((index, "D%d" % b))
            if g:
                s.inputs[g] = value >> b & 1
        if not any(i == index for i, _ in self.reg):    # its strobe goes over a clock net: the one these outputs use
            nets = {self.n.inputs(g)[1]["clk"][1] for g in s.foreign if self.strobed(g)}
            assert len(nets) == 1, (index, nets)
            for b, g in self.strobes[nets.pop()].items():
                s.inputs[g] = value >> b & 1

    def wave(self, s, g, steps, act=lambda c: None):
        out = []
        for c in range(steps):
            act(c)
            out.append(s.value(g))
            s.step()
        return out


def runs(seq):
    return [(v, len(list(g))) for v, g in itertools.groupby(seq)]


def panel(k):
    h, v, de = (k.pin(b) for b in ("P16", "N14", "R14"))
    s, rows = k.sim([h, v, de]), []
    for _ in range(250000):
        rows.append((s.value(h), s.value(v), s.value(de)))
        s.step()

    def falls(i):
        return [c for c in range(1, len(rows)) if rows[c - 1][i] and not rows[c][i]]
    # A sync's pulse is its shorter level; high pulses are turned over so the rest reads the same
    high = [sum(r[i] for r in rows[len(rows) // 2:]) * 4 < len(rows) for i in (0, 1)]
    rows = [(a ^ high[0], b ^ high[1], c) for a, b, c in rows]
    hs, vs = falls(0), falls(1)
    line, frame = hs[1] - hs[0], vs[1] - vs[0]
    rise = [c for c in range(vs[0], vs[1]) if rows[c][2] and not rows[c - 1][2]]
    print("panel: %d clocks a line, %d lines (%d clocks); clock %s" % (line, frame / line, frame, s.clock[1]))
    if any(high):
        print("   pulses HIGH, not low: %s; below, low and falls mean the pulse and its start" % " ".join(
            n for n, q in zip(("HSYNC", "VSYNC"), high) if q))
    print("   HSYNC low %s clocks, VSYNC low %s clocks, falling %s clocks after HSYNC" % (
        {n for x, n in runs(r[0] for r in rows)[1:-1] if not x},
        {n for x, n in runs(r[1] for r in rows)[1:-1] if not x},
        (vs[0] - hs[0]) % line))
    print("   data enable: %d lines, the first %d lines after VSYNC falls, each %s clocks, %s after HSYNC falls" % (
        len(rise), (rise[0] - vs[0]) // line, {n for x, n in runs(r[2] for r in rows)[1:-1] if x},
        {(c - hs[0]) % line for c in rise}))


def setup_port(k):
    sel, clk, data = (k.pin(b) for b in ("J13", "J14", "K12"))
    # Behind the port counter's carry chain sit panel-clock registers, reset by 2C bit 0, that don't change its timing
    # (random values each clock gave the same waveforms); FD's write starts a word (*likely*: FC holds the data)
    s = k.sim([sel, clk, data], held=("gclk14", "logic"))
    seen = {c for r, _ in s.regs.values() for q in ("d", "ce", "sr") for c in k.n.cone(r[q])[0]}
    start = [c for c in seen if c[0] == "cell" and c not in s.slot and k.n.inputs(c)[1]["d"][0] == "none"]
    assert len(start) == 1, start
    done = k.n.inputs(start[0])[1]["sr"]
    s = k.sim([sel, clk, data, done], held=("gclk14", "logic"))
    k.write(s, 0xFC, 0xA5C3)
    rows = []
    for c in range(9000):
        if c == 4000:
            s.inputs[start[0]] = 1
        if s.value(done):
            s.inputs[start[0]] = 0
        rows.append((s.value(sel), s.value(clk), s.value(data)))
        s.step()
    print("setup port, FC = A5C3 written at 4000; clock %s" % s.clock[1])
    for a in [c for c in range(1, 9000) if rows[c - 1][0] and not rows[c][0]]:
        b = next(c for c in range(a, 9000) if rows[c][0])
        up = [c for c in range(a, b) if rows[c][1] and not rows[c - 1][1]]
        print("   select low %d-%d, rising clocks at +%d, every %s, data %04X" % (
            a, b, up[0] - a, {y - x for x, y in zip(up, up[1:])}, int("".join(str(rows[c][2]) for c in up), 2)))


def alone(k, ball, index, value, steps):
    """An output's wave. Counters of other clocks may share its carry chain: run again with random values in their
    registers at every clock, it must give the same, or it isn't the simulator's to play."""
    g, every = k.pin(ball), {"gclk%d" % i for i in range(16)}
    s = k.sim([g], k.clock(ball), held=every)
    if index:
        k.write(s, index, value)
    w = k.wave(s, g, steps)
    if s.held:
        rnd = random.Random(1)
        s.reset()
        if k.wave(s, g, steps, lambda c: s.inputs.update((h, rnd.randrange(2)) for h in s.held)) != w:
            raise SystemExit("%s depends on registers of another clock: the simulator can't play it" % ball)
    return w


def pwm(k):
    for ball, index, values, steps in (
            ("F16", 0xAD, (0, 1, 500, 1000), 5000), ("C5", 0x54, (0, 1, 6000, 12499), 40000),
            ("D5", 0x56, (0, 1, 6000, 12499), 40000), ("N5", 0x50, (0, 1, 15000, 29999), 95000),
            ("P4", 0x51, (0, 1, 15000, 29999), 95000), ("E4", None, (0,), 25000)):
        for v in values:
            r = runs(alone(k, ball, index, v, steps))
            what = "%02X = %d" % (index, v) if index else "no register"
            pair = r if len(r) < 5 else r[1:3] if r[1][0] == 0 else r[2:4]
            print("%s, %s: (level, clocks) %s" % (ball, what, pair))
    print("R12, while AB = 1: high/low for %s clocks of %s" % (
        runs(alone(k, "R12", 0xAB, 1, 20000))[2:4], k.clock("R12")))
    for v in (0, 1):
        print("T13, AA = %d: %s" % (v, "its data wire isn't in the map" if k.pin("T13")[0] == "none" else
              "high/low for %s clocks of %s" % (runs(alone(k, "T13", 0xAA, v, 12000))[1:4], k.clock("T13"))))


def phase(k):
    """The PLL at x0y0 (the corner's fixed wires) is stepped after a write to D1, which also resets it."""
    step, write = k.n.src(0, 0, "d4"), k.n.src(0, 0, "a1")
    leaf, tab = k.n.table(write, 12)
    hit = [v for v, q in zip(itertools.product((0, 1), repeat=len(leaf)), tab) if q]
    assert len(hit) == 1
    down, clock = (k.t.name(k.n.src(0, 0, p)) for p in ("a5", "c5"))
    print("ADC clock phase: direction from %s, clock %s" % (down, clock))
    for v in (0, 1, 2, 18):
        s = k.sim([step])
        k.write(s, 0xD0, v)

        def act(c, s=s):
            for q, x in zip(leaf, hit[0]):
                s.inputs[q] = x if 100 <= c < 110 else 1 - x
        seq = k.wave(s, step, 400000, act)
        up = [c for c in range(1, len(seq)) if seq[c] and not seq[c - 1]]
        print("   D0 = %d: %d steps, each high %s clocks, the first %s after the write, then every %s" % (
            v, len(up), {n for x, n in runs(seq) if x}, up[0] - 110 if up else "-",
            {b - a for a, b in zip(up, up[1:])}))


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    k = Stock(*sys.argv[1:])
    panel(k)
    setup_port(k)
    pwm(k)
    phase(k)


if __name__ == "__main__":
    main()
