#!/usr/bin/env python3
"""Build random EG4X20 designs of our own with TD, for fabric.py to learn the chip's routing from.

    FREEHDS_TD_DIR=<TD install> python3 tools/re/fabric/designs.py WORK KIND FIRST_SEED COUNT [--jobs 3]

KIND: logic (registers, adders, memories, multipliers on 4 clocks), clocks (the same on 8 to 12 clocks, with resets and
enables from pads), edges (nearly every ball used), strobes (clocks made by logic), resets (active-low resets and
enables, counters, adders), plls (random PLL settings; seeds from 1000: every output on, from 2000: phase pins driven).
Each design takes 3 to 25 s and leaves in WORK/KIND/s<seed> the routed netlist TD writes as text (phy.pnl), the name of
every bit it set (bits.log) and the image (x.bin). Finished ones are kept. Touches no hardware. docs/gateware-tracing.md
"""
import argparse
import json
import os
import random
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(HERE, "..", "fpgaio-db.json")) as f:
    DB = json.load(f)
BALLS = [b for b in DB["balls"] if b not in DB["refused"]]
CLOCK_BALLS = [b for b in BALLS if DB["balls"][b]["clock"]]
TIMEOUT = 400  # s per TD run
TCL = """import_device eagle_20.db -package EG4X20BG256
read_hdl top.v -top top
read_adc top.adc
optimize_rtl
optimize_gate
legalize_phy_inst
place
route
write_pnl phy.pnl
bitgen -bin x.bin -no_date_info -info -log_file bits.log
"""


def constraints(named):
    return "".join("set_pin_assignment { %s } { LOCATION = %s; IOSTANDARD = LVCMOS33; }\n" % x for x in named)


def bus(name, balls):
    return [("%s[%d]" % (name, i), b) for i, b in enumerate(balls)]


def module(ports, body):
    return "module top(%s);\n%s\nendmodule\n" % (", ".join(ports), "\n".join(body))


def logic(seed, many=False):
    """Random registers behind random logic, mostly close by; many: more clocks, global resets, longer ways."""
    r = random.Random(seed)
    if many:
        nck = r.choice((8, 10, 12))
        cks = r.sample(CLOCK_BALLS, min(nck, len(CLOCK_BALLS)))
        sizes, far, reach = (1200, 2200, 3200), .1, 250
    else:
        cks = r.sample(CLOCK_BALLS, 4)
        sizes, far, reach = (1500, 3000, 4500), .04, 60
    nck = len(cks)
    rest = [b for b in BALLS if b not in cks]
    r.shuffle(rest)
    nin = r.randint(30, 70)
    ins, outs = rest[:nin], rest[nin:nin + r.randint(60, 90)]
    size = r.choice(sizes)

    def near(i):
        return "r[%d]" % (r.randrange(size) if r.random() < far else (i + r.randint(-reach, reach)) % size)

    def vec(i, n):
        return "{%s}" % ",".join(near(i) for _ in range(n))

    ports = ["input ck%d" % i for i in range(nck)]
    ports += ["input [%d:0] di" % (nin - 1), "output reg [%d:0] do_" % (len(outs) - 1)]
    body = ["reg [%d:0] r;" % (size - 1), "reg [%d:0] dq; always @(posedge ck0) dq <= di;" % (nin - 1)]
    i = 0
    while i < size:
        ck, edge = r.randrange(nck), r.choice(("posedge", "posedge", "negedge"))
        kind, n = r.random(), min(r.choice((4, 8, 8, 16)), size - i)
        if many:
            ce = r.choice((near(i), "dq[0]", "dq[1]", "di[2]"))
            rs = r.choice((near(i), "dq[3]", "di[4]", "di[5]"))
        else:
            ce, rs = near(i), near(i)
        mode = r.randrange(5)
        sens = "%s ck%d" % (edge, ck) + (" or posedge " + rs if mode == 3 else "")
        pre = ""
        if mode in (2, 3):
            pre = "if (%s) r[%d:%d] <= %d'd%d; else " % (rs, i + n - 1, i, n, r.randrange(1 << n))
        if mode in (1, 3, 4):
            pre += "if (%s) " % ce
        if kind < .25 and n >= 8:
            x, y = vec(i, n), vec(i, n)
            ex = "%s %s %s" % (x, r.choice("+-"), y)
        elif kind < .32 and n >= 8:
            x, y = vec(i, n), vec(i, n)
            ex = "{%d{%s < %s}} ^ %s" % (n, x, y, y)
        else:
            terms = []
            for _ in range(n):
                k = r.choice((1, 2, 3, 4, 4, 4, 5, 6))
                s = [near(i) for _ in range(k)]
                if r.random() < .08:
                    s[0] = "dq[%d]" % r.randrange(nin)
                e = s[0]
                for q in s[1:]:
                    e = "(%s %s %s%s)" % (e, r.choice("&|^"), r.choice(("", "~")), q)
                terms.append(e)
            ex = "{%s}" % ",".join(terms)
        body.append("always @(%s) %sr[%d:%d] <= %s;" % (sens, pre, i + n - 1, i, ex))
        i += n
    hang = []
    for m in range(r.randint(3, 10)):
        wd, aw = r.choice(((9, 10), (8, 10), (16, 9), (4, 11), (8, 12), (16, 11)))
        at = r.randrange(size)
        body.append("reg [%d:0] m%d [0:%d]; reg [%d:0] q%d; always @(posedge ck%d) begin if (%s) m%d[%s] <= %s; end "
                    "always @(posedge ck%d) q%d <= m%d[%s];"
                    % (wd - 1, m, (1 << aw) - 1, wd - 1, m, r.randrange(nck), near(at), m, vec(at, aw), vec(at, wd),
                       r.randrange(nck), m, m, vec(at, aw)))
        hang.append("q%d" % m)
    for m in range(r.randint(1, 8)):
        n, at = r.choice((9, 18)), r.randrange(size)
        body.append("reg [%d:0] p%d; always @(posedge ck%d) p%d <= %s * %s;"
                    % (2 * n - 1, m, r.randrange(nck), m, vec(at, n), vec(at, n)))
        hang.append("p%d" % m)
    k = len(outs)
    for o in range(k):  # everything must be seen: each output folds one slice of the registers
        s = "^r[%d:%d]" % ((o + 1) * size // k - 1, o * size // k) + "".join(" ^ ^" + h for h in hang[o::k])
        body.append("always @(posedge ck%d) do_[%d] <= %s;" % (r.randrange(nck), o, s))
    pins = [("ck%d" % i, c) for i, c in enumerate(cks)] + bus("di", ins) + bus("do_", outs)
    return module(ports, body), constraints(pins)


def clocks(seed):
    return logic(seed, many=True)


def edges(seed):
    """Nearly every ball used, little logic: fills the wires along the chip's edges."""
    r = random.Random(seed * 7919)
    cks = r.sample(CLOCK_BALLS, r.choice((2, 5, 9)))

    def side(b):
        return DB["balls"][b]["site"][:2]

    rest = [b for b in BALLS if b not in cks]
    r.shuffle(rest)
    n = len(rest) * r.choice((3, 4, 5)) // 10
    ins, outs = rest[:n], rest[n:]
    same = r.random() < .6
    body = ["reg [%d:0] dq; always @(posedge ck0) dq <= di;" % (n - 1)]
    for o, b in enumerate(outs):
        near = [i for i, x in enumerate(ins) if side(x) == side(b)] if same else []
        near = near if len(near) > 3 else list(range(n))
        t = ["%s[%d]" % (r.choice(("di", "dq")), r.choice(near)) for _ in range(r.choice((1, 1, 2, 4, 5)))]
        e, k = (" %s " % r.choice("&|^")).join(t), r.random()
        if k < .3:
            body.append("assign do_[%d] = %s;" % (o, e))
            continue
        c = r.randrange(len(cks))
        ce = "if (dq[%d]) " % r.choice(near) if r.random() < .4 else ""
        rs = r.choice(near)
        if r.random() < .4:
            body.append("reg o%d; always @(posedge ck%d or posedge dq[%d]) if (dq[%d]) o%d <= %d; else %so%d <= %s; "
                        "assign do_[%d] = o%d;" % (o, c, rs, rs, o, r.randrange(2), ce, o, e, o, o))
        else:
            body.append("reg o%d; always @(posedge ck%d) %so%d <= %s; assign do_[%d] = o%d;" % (o, c, ce, o, e, o, o))
    ports = ["input ck%d" % i for i in range(len(cks))]
    ports += ["input [%d:0] di" % (n - 1), "output [%d:0] do_" % (len(outs) - 1)]
    pins = [("ck%d" % i, c) for i, c in enumerate(cks)] + bus("di", ins) + bus("do_", outs)
    return module(ports, body), constraints(pins)


def strobes(seed):
    """Clocks made by logic, through global buffers or left to the tool: how they enter the clock network."""
    r = random.Random(seed * 104729)
    balls = list(BALLS)
    r.shuffle(balls)
    n, nin = r.choice((4, 8, 11, 14)), 12
    ad, di, outs = balls[:12], balls[12:12 + nin], balls[12 + nin:12 + nin + 70]
    body = []
    for c in range(n):
        picked = r.sample(range(12), r.choice((4, 8, 10)))
        t = " & ".join(("" if r.random() < .5 else "~") + "ad[%d]" % i for i in picked)
        buf = "EG_LOGIC_BUFG b%d(.i(w%d), .o(k%d));" % (c, c, c) if seed % 3 else "assign k%d = w%d;" % (c, c)
        body.append("wire w%d = %s; wire k%d; " % (c, t, c) + buf)
    for o in range(len(outs)):
        body.append("reg o%d, p%d; always @(posedge k%d) begin p%d <= di[%d]; o%d <= p%d ^ di[%d]; end "
                    "assign do_[%d] = o%d;"
                    % (o, o, o % n, o, r.randrange(nin), o, o, r.randrange(nin), o, o))
    ports = ["input [11:0] ad", "input [%d:0] di" % (nin - 1), "output [%d:0] do_" % (len(outs) - 1)]
    return module(ports, body), constraints(bus("ad", ad) + bus("di", di) + bus("do_", outs))


def resets(seed):
    """Registers with every mix of active high and low, synchronous and not, reset and enable; counters and adders."""
    r = random.Random(seed * 15485863)
    balls = list(BALLS)
    r.shuffle(balls)
    n, nin, nout = 8 * r.choice((20, 60, 140)), 24, 60
    ck = r.choice(CLOCK_BALLS)
    rest = [b for b in balls if b != ck]
    body = ["reg [%d:0] r; reg [%d:0] d; always @(posedge ck0) d <= di;" % (n - 1, nin - 1)]

    def any_bit():
        return "d[%d]" % r.randrange(nin) if r.random() < .3 else "r[%d]" % r.randrange(n)

    for i in range(0, n, 8):
        q, rst, low = "r[%d:%d]" % (i + 7, i), any_bit(), r.random() < .6
        kind, a, b = r.randrange(5), r.randrange(0, n, 8), r.randrange(0, n, 8)
        new = ("%s + 1" % q, "r[%d:%d] + r[%d:%d]" % (a + 7, a, b + 7, b), "r[%d:%d] - r[%d:%d]" % (a + 7, a, b + 7, b),
               "r[%d:%d]" % (a + 7, a), "r[%d:%d] ^ {8{%s}}" % (a + 7, a, any_bit()))[kind]
        ce = "if (%s%s) " % ("!" if r.random() < .5 else "", any_bit()) if r.random() < .6 else ""
        edge = " or %s %s" % ("negedge" if low else "posedge", rst) if r.random() < .5 else ""
        body.append("always @(%s ck0%s) if (%s%s) %s <= 8'd%d; else %s%s <= %s;"
                    % (r.choice(("posedge", "posedge", "negedge")), edge, "!" if low else "", rst, q, r.randrange(256),
                       ce, q, new))
    for o in range(nout):
        body.append("always @(posedge ck0) do_[%d] <= ^r[%d:%d];" % (o, (o + 1) * n // nout - 1, o * n // nout))
    ports = ["input ck0", "input [%d:0] di" % (nin - 1), "output reg [%d:0] do_" % (nout - 1)]
    pins = [("ck0", ck)] + bus("di", rest[:nin]) + bus("do_", rest[nin:nin + nout])
    return module(ports, body), constraints(pins)


PLL = """EG_PHY_PLL #(.FIN("10.000"), .REFCLK_DIV(%d), .FBCLK_DIV(%d), .FEEDBK_MODE("NOCOMP"), .FEEDBK_PATH("%s"), %s,
  .STDBY_ENABLE("DISABLE"), .PLLRST_ENA("%s"), .SYNC_ENABLE("DISABLE"), .GMC_GAIN(%d), .ICP_CURRENT(%d), .KVCO(%d),
  .LPF_CAPACITOR(%d), .LPF_RESISTOR(%d)) p%d (.refclk(%s), .fbclk(%s), .reset(%s), .stdby(1'b0), .clkc(c%d),
  .load_reg(1'b0), .extlock(l%d), .psclk(%s), .psdown(%s), .psstep(%s), .psclksel(%s), .psdone(d%d), .dclk(1'b0),
  .dcs(1'b0), .dwe(1'b0), .di(8'h00), .daddr(6'h00));"""


def plls(seed):
    """1 to 4 PLLs with random dividers and phases: where their settings are. From seed 1000 on 3 PLLs with every output
    on, which fill the clock network: what its entries are. From 2000 on logic drives the phase steps and the reset."""
    r = random.Random(seed * 32452843)
    balls = list(BALLS)
    r.shuffle(balls)
    full, steps = 1000 <= seed < 2000, seed >= 2000
    n = 3 if full else r.choice((1, 2, 3, 4))
    cks = r.sample(CLOCK_BALLS, n)
    outs = [b for b in balls if b not in cks][:5 * n]
    body = []
    for p in range(n):
        ref = r.choice((1, 1, 1, 2, 3, 4, 5, 7))
        out = not full and r.random() < .5  # fed back from output 0 rather than from the VCO
        div = [r.randrange(1, 129) for _ in range(5)]
        if out:
            div[0] = r.randrange(5, 100)
            fb = r.choice([f for f in range(1, 129) if 300 <= 10 / ref * f * div[0] <= 1200] or [1])
        else:
            ref = min(ref, 4)
            fb = r.randrange(30 * ref, min(128, 120 * ref) + 1)
        on = [True] + [full or r.random() < .6 for _ in range(4)]
        outs_ = ", ".join('.CLKC%d_ENABLE("%s"), .CLKC%d_DIV(%d), .CLKC%d_CPHASE(%d), .CLKC%d_FPHASE(%d)'
                          % (i, "ENABLE" if on[i] else "DISABLE", i, div[i], i, r.randrange(128), i, r.randrange(8))
                          for i in range(5))
        body += ["wire [4:0] c%d; wire l%d, d%d; reg [6:0] s%d; always @(posedge ck%d) "
                 "s%d <= {s%d[5:0], l%d ^ d%d ^ s%d[6]};" % ((p,) * 10),
                 PLL % (ref, fb, "CLKC0_EXT" if out else "VCO_PHASE_0", outs_, r.choice(("ENABLE", "DISABLE")),
                        r.randrange(8), r.randrange(1, 32), r.randrange(8), r.randrange(4), r.randrange(128), p,
                        "ck%d" % p,
                        "c%d[0]" % p if out else "1'b0", "s%d[6]" % p if steps else "1'b0", p, p,
                        *(x % p for x in (("ck%d", "s%d[0]", "s%d[1]", "s%d[4:2]") if steps else
                                          ("1'b0%.0s", "1'b0%.0s", "1'b0%.0s", "3'b000%.0s"))), p)]
        for i in range(5):
            q = 5 * p + i
            body.append("reg o%d; always @(posedge c%d[%d]) o%d <= ~o%d; assign do_[%d] = o%d;" % (q, p, i, q, q, q, q)
                        if on[i] else "assign do_[%d] = s%d[%d];" % (q, p, i))
    ports = ["input ck%d" % i for i in range(n)] + ["output [%d:0] do_" % (5 * n - 1)]
    return module(ports, body), constraints([("ck%d" % i, c) for i, c in enumerate(cks)] + bus("do_", outs))


KINDS = dict(logic=logic, clocks=clocks, edges=edges, strobes=strobes, resets=resets, plls=plls)


def build(td, work, kind, seed):
    d = os.path.join(work, kind, "s%d" % seed)
    os.makedirs(d, exist_ok=True)
    if os.path.exists(os.path.join(d, "ok")):
        return seed, "kept", 0
    text, adc = KINDS[kind](seed)
    for name, t in (("top.v", text), ("top.adc", adc), ("b.tcl", TCL)):
        with open(os.path.join(d, name), "w") as f:
            f.write(t)
    start = time.time()
    with open(os.path.join(d, "out.txt"), "w") as log:
        try:
            rc = subprocess.run([td, "-b", "b.tcl", "-log", "build.log"], cwd=d, stdout=log, stderr=subprocess.STDOUT,
                                stdin=subprocess.DEVNULL, timeout=TIMEOUT).returncode
        except subprocess.TimeoutExpired:
            rc = "timeout"
    if rc == 0 and all(os.path.exists(os.path.join(d, x)) for x in ("bits.log", "phy.pnl", "x.bin")):
        with open(os.path.join(d, "ok"), "w") as f:
            f.write("1")
        return seed, "ok", round(time.time() - start)
    return seed, "FAILED (%s), see %s/out.txt" % (rc, d), round(time.time() - start)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("work")
    p.add_argument("kind", choices=KINDS)
    p.add_argument("first", type=int)
    p.add_argument("count", type=int)
    p.add_argument("--jobs", type=int, default=3)
    a = p.parse_args()
    td = os.path.join(os.environ.get("FREEHDS_TD_DIR", ""), "bin", "td.sh")
    if not os.path.exists(td):
        sys.exit("set FREEHDS_TD_DIR to the TD install")
    bad = 0
    with ThreadPoolExecutor(a.jobs) as ex:
        for s, state, took in ex.map(lambda s: build(td, a.work, a.kind, s), range(a.first, a.first + a.count)):
            print("%s s%d: %s, %d s" % (a.kind, s, state, took), flush=True)
            bad += state.startswith("FAILED")
    sys.exit(bool(bad))


if __name__ == "__main__":
    main()
