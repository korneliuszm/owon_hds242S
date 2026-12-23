#!/usr/bin/env python3
"""Measure which bits of an EG4X20BG256 bitstream configure each ball, and write tools/re/fpgaio-db.json.

    FREEHDS_TD_DIR=<TD install> python3 tools/re/fpgaiodb.py build --work /tmp/pinmap [--jobs 4]
    FREEHDS_TD_DIR=<TD install> python3 tools/re/fpgaiodb.py validate --work /tmp/pinmap --seed 1000 --count 60

build: random full-chip designs give every ball every setting of a fixed list several times, the settings changing
independently from ball to ball. A bit belongs to a ball when it follows that ball's setting alone in every design,
so routing and logic bits, which move between designs, drop out. Further designs mix all settings freely and give
the tables from bit patterns back to settings. validate: new designs, with unrelated logic, decoded by fpgaio.py
and compared with TD's own I/O report. Finished designs are kept in --work and reused. Touches no hardware.
"""
import argparse
import hashlib
import json
import os
import random
import re
import subprocess
import sys
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fpgaio  # noqa: E402

MIN_SEEN = 4  # a setting counts for a ball once this many designs had it
TIMEOUT = 300  # s per TD run; a full-chip design takes a few seconds
TCL = """import_device eagle_20.db -package EG4X20BG256
read_hdl top.v -top top
read_adc top.adc
optimize_rtl
optimize_gate
legalize_phy_inst
place
route
report_area -io_info -file io.rpt
bitgen -bin x.bin -no_date_info -info -log_file bits.log
"""
PULLS = ("NONE", "PULLUP", "PULLDOWN", "KEEPER")
# Standard: bank supply, drives (TD's default first), slews, pulls. From TD's "valid values are ..." replies.
STD = {"LVCMOS33": (33, "8 2 4 12 16 20", "SLOW MED FAST", PULLS),
       "LVTTL33": (33, "8 4 12 16 20", "SLOW MED FAST", PULLS),
       "PCI33": (33, "1.5", "SLOW", ("NONE",)), "LVCMOS25": (25, "8 4 12 16", "SLOW MED FAST", PULLS),
       "LVCMOS18": (18, "8 4 12", "SLOW MED FAST", PULLS), "LVCMOS15": (15, "8 4", "SLOW FAST", PULLS),
       "LVCMOS12": (12, "4 2", "SLOW FAST", PULLS), "SSTL18_I": (18, "8", "MED", ("NONE",))}
DIFF_IN = {"LVDS33": 33, "LVPECL33": 33, "LVDS25": 25}
DIFF_OUT = {"LVDS33_E": 33, "LVPECL33_E": 33, "LVDS25_E": 25}  # on output pairs; LVDS25/LVDS33 only on true ones
DIFF_18 = "DIFF_SSTL18"  # both ways; SSTL18_I is used for outputs only, its inputs need a reference voltage ball
BASE = {33: "LVCMOS33", 25: "LVCMOS25", 18: "LVCMOS18", 15: "LVCMOS15", 12: "LVCMOS12"}
# Inputs: to the fabric, register, DDR pipelined, x2 DDR, delay; DDR not pipelined, latch.
IN_KINDS = ("I", "IR", "ID", "IX", "IY", "IP", "IL")
# Outputs: from the fabric, constant 0, constant 1, register, DDR, x2 DDR, x2l DDR.
OUT_KINDS = ("O", "O0", "O1", "OR", "OD", "OX", "OL")
# Output with enable, same registered, bidirectional, same registered, never driven; TN, BN: T, B with the enable active low.
TRI_KINDS = ("T", "TR", "B", "BR", "Z", "TN", "BN")
# The registers TD's report must name for these; it calls a latch IREG too.
PACKED = {"IR": "IREG", "OR": "OREG", "TR": "OREG;TREG", "BR": "IREG;OREG;TREG", "IL": "IREG"}
# Kinds for the designs that vary the registers' clocks, and for those that add the rarer kinds.
VARIED = ("U", "I", "O", "ID", "IX", "OD", "OX", "IR", "OR", "TR", "BR")
RARE = ("U", "I", "O", "IR", "T", "B", "TN", "BN", "IP", "IL", "OL")


def td_path():
    d = os.environ.get("FREEHDS_TD_DIR")
    if not d or not os.path.exists(os.path.join(d, "bin", "td.sh")):
        sys.exit("set FREEHDS_TD_DIR to the TD install (the folder holding bin/td.sh)")
    return os.path.join(d, "bin", "td.sh")


def td_run(cwd, script):
    with open(os.path.join(cwd, "out.txt"), "w") as out:
        try:
            return subprocess.run([td_path(), "-b", script, "-log", "build.log"], cwd=cwd, stdout=out, timeout=TIMEOUT,
                                  stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL).returncode
        except subprocess.TimeoutExpired:
            return "timeout"


def package(work):
    """Ask TD for the package: ball -> (site, bank), clock-capable balls, LVDS pairs by type."""
    d = os.path.join(work, "package")
    if not os.path.exists(d + "/out.txt"):
        os.makedirs(d, exist_ok=True)
        with open(d + "/q.tcl", "w") as f:
            f.write("import_device eagle_20.db -package EG4X20BG256\n" +
                    "".join("query_current_package -%s\n" % o for o in ("fio", "clock_io", "lvds")))
        td_run(d, "q.tcl")
    text = open(d + "/out.txt").read()
    balls = {m[0].upper(): (m[1], int(m[2])) for m in
             re.findall(r"\|\s+(\w+)\s+\|\s+(p[lrtb]\d+[a-d])\s+\|\s+fio\s+\|\s+(\d+)", text)}
    clocks = [m for m in re.findall(r"\|\s+p[lrtb]\d+[a-d]\s+\|\s+(\w+)\s+\|\s+gclkio", text) if m in balls]
    pairs = {}
    for sec in re.split(r"(?=RUN-1001 : (?:Input|Output|Inout) LVDS pairs)", text)[1:]:
        kind = sec.split()[2]
        for typ, p, n in re.findall(r"\|\s+(E_LVDS|LVDS)\s+\|[^<]*<(\w+) , (\w+)>", sec):
            pairs.setdefault((kind, typ), []).append((p, n))
    if len(balls) < 150 or not clocks or not pairs:
        sys.exit("could not read the package from TD: see " + d + "/out.txt")
    return balls, sorted(clocks), pairs


def key(c):
    return "/".join(str(c.get(k, "-")) for k in ("kind", "std", "drive", "slew", "pull", "n"))


def ofat(v, rare=False):
    """Settings for a bank at supply v, each one step from that supply's plain input or output."""
    b = BASE[v]
    i = dict(kind="I", std=b, pull="PULLUP")
    o = dict(kind="O", std=b, drive="8" if v != 12 else "4", slew="SLOW", pull="NONE")
    out = [dict(kind="U"), i, o]
    out += [dict(o, drive=d) for d in STD[b][1].split()[1:]] + [dict(o, slew=s) for s in STD[b][2].split()[1:]]
    if v == 33:
        out += [dict(i, pull=p) for p in PULLS if p != "PULLUP"] + [dict(o, pull=p) for p in PULLS[1:]]
        out += [dict(i, kind=k) for k in ("IR", "ID", "IX") + (("IP", "IL") if rare else ())]
        out += [dict(i, kind="IY", n=n) for n in (1, 2, 3, 5, 9, 17)]
        out += [dict(o, kind=k) for k in ("O0", "O1", "OR", "OD", "OX", "T", "TR", "B", "BR", "Z")]
        out += [dict(o, kind=k) for k in (("TN", "BN", "OL") if rare else ())]
        out += [dict(kind="I", std="PCI33", pull="NONE"), dict(kind="O", std="PCI33", drive="1.5", slew="SLOW", pull="NONE")]
    return out


def choose(rng, v):
    """A setting drawn freely from everything supported at supply v."""
    std = rng.choice([s for s in STD if STD[s][0] == v])
    kind = rng.choice(OUT_KINDS if std == "SSTL18_I" else ("U", "I", "O", "B", *IN_KINDS, *OUT_KINDS, *TRI_KINDS))
    if kind == "U":
        return dict(kind="U")
    c = dict(kind=kind, std=std, pull=rng.choice(STD[std][3]))
    if kind == "IY":
        c["n"] = rng.randint(1, 32)
    if kind not in IN_KINDS:
        c.update(drive=rng.choice(STD[std][1].split()), slew=rng.choice(STD[std][2].split()))
    return c


def make(rng, pkg, plan, filler, diff=0.06, supply=None, vary=False, kinds=VARIED, ref18=False):
    """Give every ball a setting: with a plan, the fixed list evenly; without, drawn freely. vary: four clocks, both
    edges, clock enables and resets on the I/O registers, so that those choices are not taken for the registers;
    with a plan, only `kinds`. ref18: differential SSTL18 pairs in 1.8 V banks too."""
    balls, clocks, pairs = pkg
    supply = {b: supply or rng.choice((33, 33, 33, 25, 18, 15, 12)) for b in range(1, 9)}
    ck = rng.sample(clocks, 4 if vary else 2)
    cfg = {b: dict(kind="CK", std=BASE[supply[balls[b][1]]], pull="PULLUP") for b in ck}
    true_out = set(pairs.get(("Output", "LVDS"), []))
    any_out = true_out | set(pairs.get(("Output", "E_LVDS"), []))
    for p, n in pairs[("Input", "LVDS")]:
        if p in cfg or n in cfg or rng.random() > diff:
            continue
        v = supply[balls[p][1]]
        ch = [("DI", s) for s in DIFF_IN if DIFF_IN[s] == v]
        if ref18 and v == 18:
            ch += [("DI", DIFF_18)] + ([("DO", DIFF_18)] if (p, n) in true_out else [])
        if (p, n) in any_out:
            ch += [("DO", s) for s in DIFF_OUT if DIFF_OUT[s] == v]
        if (p, n) in true_out and v in (33, 25):
            ch.append(("DO", "LVDS%d" % v))
        if ch:
            kind, std = rng.choice(ch)
            cfg[p], cfg[n] = dict(kind=kind, std=std), dict(kind=kind + "N", std=std)
    for b in sorted(balls, key=lambda _: rng.random()):
        if b not in cfg:
            v = supply[balls[b][1]]
            if plan is None:
                cfg[b] = choose(rng, v)
            else:
                todo = [c for c in ofat(v, kinds is RARE) if not vary or c["kind"] in kinds]
                if kinds is RARE:  # one plain input and output are enough here
                    todo = [c for i, c in enumerate(todo) if c["kind"] not in [x["kind"] for x in todo[:i]]]
                low = min(plan[b, key(c)] for c in todo)
                cfg[b] = rng.choice([c for c in todo if plan[b, key(c)] == low])
                plan[b, key(cfg[b])] += 1
    return dict(cfg=cfg, ck=ck, filler=filler, seed=rng.randrange(1 << 30), vary=vary,
                quad={b: s[:2] + s[2:-1] for b, (s, _) in balls.items()})


def verilog(d):
    """The design as Verilog and pin constraints. Sources come from a 48-bit register fed by all the inputs."""
    rng = random.Random(d["seed"])
    ports, body, sink, adc = [], [], [], []
    used = set()

    def src(n=3):
        while True:
            t = tuple(sorted(rng.sample(range(48), n)))
            if t not in used:
                used.add(t)
                return "(" + "^".join("f[%d]" % x for x in t) + ")"

    oes = [src(2) for _ in range(6)]  # shared enables, as a bus has
    for b, c in sorted(d["cfg"].items()):
        k, p = c["kind"], "p_" + b
        if k in ("U", "DIN", "DON"):
            continue
        dirn = "input" if k in IN_KINDS + ("CK", "DI") else "inout" if k in ("B", "BN", "BR", "Z") else "output"
        ports.append("%s %s" % (dirn, p))
        oe = rng.choice(oes + [src(2)])
        ctl = control(rng, d, b) if d["vary"] else None
        if k in ("I", "DI"):
            sink.append(p)
        elif ctl and k in PACKED and k != "IL":
            parts = {"IR": "i", "OR": "o", "TR": "oe", "BR": "oei"}[k]
            io = [(n, x) for n, x in (("o_" + b, src()), ("e_" + b, src()), ("i_" + b, p)) if n[0] in parts]
            body += ["reg %s; %s" % (n, ctl["ff"] % (n, n, x)) for n, x in io]
            if k != "IR":
                body.append(("assign {0} = o_{1};" if k == "OR" else "assign {0} = e_{1} ? o_{1} : 1'bz;").format(p, b))
            sink += ["i_" + b] if k == "IR" else []
        elif k == "IR":
            body.append("reg i_{0}; always @(posedge clk) i_{0} <= {1};".format(b, p))
            sink.append("i_" + b)
        elif k == "IL":
            body.append("reg i_{0}; always @* if ({1}) i_{0} = {2};".format(b, ctl["D"][5:-1], p))
            sink.append("i_" + b)
        elif k in ("ID", "IX", "IP"):
            two = k != "IX"
            w = ["w%d_%s" % (i, b) for i in range(2 if two else 4)]
            body.append("wire %s;" % ", ".join(w))
            clk = ctl["D" if two else "X"] if ctl else ".clk(clk)" if two else ".pclk(clk), .sclk(clk2)"
            how = "x2" if not two else ' #(.PIPEMODE("NONE"))' if k == "IP" else ""
            body.append("EG_LOGIC_IDDR%s u_%s(%s, %s, .d(%s), .rst(%s));" % (
                how, b, ", ".join(".q%d(%s)" % x for x in enumerate(w)), clk, p, ctl["rst"] if ctl else "1'b0"))
            sink += w
        elif k == "IY":
            body.append("wire y_%s; EG_LOGIC_IDELAY #(.INDEL(%d)) u_%s(.i(%s), .o(y_%s));" % (b, c["n"], b, p, b))
            sink.append("y_" + b)
        elif k in ("O", "DO"):
            body.append("assign %s = %s;" % (p, src()))
        elif k in ("O0", "O1"):
            body.append("assign %s = 1'b%s;" % (p, k[1]))
        elif k == "OR":
            body.append("reg o_{0}; always @(posedge clk) o_{0} <= {1}; assign {2} = o_{0};".format(b, src(), p))
        elif k in ("OD", "OX"):
            clk = ctl[k[1]] if ctl else ".clk(clk)" if k == "OD" else ".pclk(clk), .sclk(clk2)"
            body.append("EG_LOGIC_ODDR%s u_%s(.q(%s), %s, %s, .rst(%s));" % (
                "" if k == "OD" else "x2", b, p, clk, ", ".join(".d%d(%s)" % (i, src()) for i in range(2 if k == "OD" else 4)),
                ctl["rst"] if ctl else "1'b0"))
        elif k == "OL":
            body.append("EG_LOGIC_ODDRx2l u_%s(.q(%s), .s%s, %s, .rst(%s));" % (
                b, p, ctl["D"][1:], ", ".join(".d%d(%s)" % (i, src()) for i in range(4)), ctl["rst"]))
        elif k in ("TN", "BN"):
            body.append("assign %s = %s ? 1'bz : %s;" % (p, oe, src()))
        elif k in ("T", "B"):
            body.append("assign %s = %s ? %s : 1'bz;" % (p, oe, src()))
        elif k in ("TR", "BR"):
            body.append("reg o_{0}, e_{0}; always @(posedge clk) begin o_{0} <= {1}; e_{0} <= {2}; end "
                        "assign {3} = e_{0} ? o_{0} : 1'bz;".format(b, src(), src(), p))
        elif k == "Z":
            body.append("assign %s = 1'bz;" % p)
        if k in ("B", "BN", "Z"):
            sink.append(p)
        if k == "BR" and not ctl:
            body.append("reg i_{0}; always @(posedge clk) i_{0} <= {1};".format(b, p))
        if k == "BR":
            sink.append("i_" + b)
        a = "LOCATION = %s; IOSTANDARD = %s;" % (b, c["std"])
        names = {"pull": "PULLTYPE", "drive": "DRIVESTRENGTH", "slew": "SLEWRATE"}
        a += "".join(" %s = %s;" % (n, c[f]) for f, n in names.items() if f in c)
        if k in ("I", "O", "T", "B", "TN", "BN"):  # registered kinds stay at AUTO, which packs; some balls refuse ON
            a += " PACKREG = OFF;"
        adc.append("set_pin_assignment { %s } { %s }\n" % (p, a))
    if d["filler"]:
        body.append(FILLER.format(w=rng.randint(9, 18), n=rng.randint(17, 60), s=rng.randint(1, 8)))
        sink.append("fill")
    v = "module top(%s);\nwire clk = p_%s, clk2 = p_%s;\nreg [47:0] f;\n" % (", ".join(ports), *d["ck"][:2])
    if d["vary"]:
        v += "wire clk3 = p_%s, clk4 = p_%s;\nwire [1:0] ce = f[3:2] ^ f[9:8], rs = f[5:4] & f[7:6];\n" % tuple(d["ck"][2:])
    v += "always @(posedge clk) f <= {f[46:0], f[47] ^ %s};\n" % (" ^ ".join(sink) or "1'b1")
    return v + "\n".join(body) + "\nendmodule\n", "".join(adc)


def control(rng, d, ball):
    """Clock, edge, enable and reset for a pad's registers; the pads of one site share them, as the silicon asks."""
    r = random.Random("%d %s" % (d["seed"], d["quad"][ball]))
    c1, c2 = r.sample(("clk", "clk2", "clk3", "clk4"), 2)
    rst, ce = r.choice(("", "", "rs[0]", "rs[1]")), r.choice(("", "", "ce[0]", "ce[1]"))
    ff = "always @(%s %s%s) " % (r.choice(("posedge", "posedge", "negedge")), c1, " or posedge " + rst if rst else "")
    ff += "if (%s) %%s <= 1'b%d; else " % (rst, r.randint(0, 1)) if rst else "/* %s */ "
    ff += ("if (%s) " % ce if ce else "") + "%s <= %s;"
    return {"ff": ff, "D": ".clk(%s)" % c1, "X": ".pclk(%s), .sclk(%s)" % (c1, c2), "rst": rst or "1'b0"}


# Logic that has nothing to do with the pins: counter, multiplier, block RAM.
FILLER = """reg [{n}:0] cnt; reg [{w}:0] m1, m2; reg [35:0] mp; reg [15:0] mem [0:2047]; reg [15:0] rd;
always @(posedge clk) begin cnt <= cnt + {s}; m1 <= cnt[{w}:0] ^ f[{w}:0]; m2 <= {{m2[0], m2[{w}:1]}} + f[{w}:0];
mp <= m1 * m2; if (f[1]) mem[cnt[10:0]] <= mp[15:0]; rd <= mem[f[20:10]]; end
wire fill = ^rd ^ ^mp ^ cnt[{n}];"""


def build(work, d):
    """Run TD on one design (or reuse its result). Returns (folder, error or None)."""
    v, adc = verilog(d)
    h = os.path.join(work, "d" + hashlib.sha1((v + adc + TCL).encode()).hexdigest()[:14])
    if not os.path.exists(h + "/done"):
        os.makedirs(h, exist_ok=True)
        for name, text in (("top.v", v), ("top.adc", adc), ("b.tcl", TCL)):
            with open(os.path.join(h, name), "w") as f:
                f.write(text)
        rc = td_run(h, "b.tcl")
        with open(h + "/done", "w") as f:
            f.write(str(rc))
    if not os.path.exists(h + "/x.bin"):
        err = re.findall(r"^.*ERROR:? .*$", open(h + "/out.txt", errors="replace").read(), re.M)
        return h, (err or ["no bitstream, TD returned " + open(h + "/done").read()])[0]
    return h, None


def report(folder):
    """TD's I/O report: ball -> direction, standard, drive, pull, packed registers."""
    out = {}
    for line in open(folder + "/io.rpt"):
        f = line.split()
        if len(f) == 9 and f[1] in ("INPUT", "OUTPUT", "INOUT"):
            out[f[2].upper()] = dict(dir=f[1], std=f[3], drive=f[5], pull=f[6], reg=f[7])
    return out


def tiles(folder):
    """Bit -> (type, name) of the tile that owns it, from bitgen's log of set bits."""
    out, typ = {}, None
    for line in open(folder + "/bits.log"):
        if line.startswith("// Inst:"):
            typ = (line.split("type=")[1].split(",")[0], line[8:].split(",")[0])
        elif line.endswith(")\n"):
            f, b = map(int, line[line.rindex("(") + 1:-2].split(","))
            out[f, b + 6 * (b >= 974) + 6 * (b >= 2920)] = typ  # the log leaves out 2 x 6 padding bits per frame
    return out


def run_all(work, designs, jobs):
    """Build the designs, `jobs` TD runs at a time. Yields (design, folder); reports the ones TD refused."""
    bad = Counter()
    with ThreadPoolExecutor(jobs) as ex:
        for i, (d, (folder, err)) in enumerate(zip(designs, ex.map(lambda x: build(work, x), designs))):
            if err:
                bad[err[:160]] += 1
            else:
                yield d, folder
            if i % 40 == 39:
                print("  %d/%d designs" % (i + 1, len(designs)), file=sys.stderr, flush=True)
    for e, n in bad.most_common():
        print("  refused %d x %s" % (n, e), file=sys.stderr)


def label(d, rep, ball):
    """The setting a ball really got: what was asked for, with the register packing TD reports."""
    c = dict(d["cfg"][ball])
    c["reg"] = rep[ball]["reg"] if ball in rep else "NONE"
    return c


def solve(obs, balls):
    """obs: [(labels, {bit: tile})]. Returns ball -> {bit: settings that turn it on}, and ball -> settings tested."""
    where = defaultdict(int)
    masks = defaultdict(lambda: defaultdict(int))
    for i, (lab, bits) in enumerate(obs):
        for b, t in bits.items():
            if t[0].startswith("iol"):
                where[b] |= 1 << i
        for ball, c in lab.items():
            if c["reg"] == PACKED.get(c["kind"], c["reg"]):  # else the register stayed in the fabric
                masks[ball][key(c)] |= 1 << i
    found, tested = {}, {}
    for ball in balls:
        ms = [(k, m) for k, m in sorted(masks[ball].items(), key=lambda x: -x[1].bit_count())
              if m.bit_count() >= MIN_SEEN and not k.startswith("CK")]
        tested[ball] = {k for k, _ in ms}
        found[ball] = {}
        for b, w in where.items():
            if w.bit_count() >= MIN_SEEN and all(w & m in (0, m) for _, m in ms):
                on = {k for k, m in ms if w & m}
                if on:
                    found[ball][b] = on
    return found, tested


def role(on, tested):
    """Group of a bit, from the settings that turn it on: pad, pull, delay, ireg, oreg, treg, or None to leave it out."""
    k1 = {k.split("/")[0] for k in on}
    if "U" in k1:
        return None
    if k1 <= {"DI", "DIN", "DO", "DON"}:
        return "pad"
    if {"I", "O"} & k1:
        pulls = {k in on for k in tested if k.startswith("I/LVCMOS33/")}
        return "pull" if len(pulls) == 2 else "pad"
    if "IY" in k1:
        return "delay"
    if {"T", "B", "TN", "BN"} & k1:
        return "pad"
    inp, out, tri = k1 & {"IR", "ID", "IX", "IP", "IL"}, k1 & {"OR", "OD", "OX", "OL"}, k1 & {"TR"}
    if inp and not out:
        return "ireg"
    return "oreg" if out and not inp else "treg" if tri and not inp else None


def positions(obs, balls):
    """ball -> {role name: bit}. A role is a response to the settings; each must be found on (nearly) every ball."""
    found, tested = solve(obs, balls)
    common = {k for k in set.intersection(*tested.values()) if not k.startswith("D")}
    print("settings seen at least %d times on every ball: %d" % (MIN_SEEN, len(common)))
    by = defaultdict(lambda: defaultdict(list))
    for ball, bits in found.items():
        for b, on in bits.items():
            grp = role(on, tested[ball])
            if grp:
                se = frozenset(on & common)
                sig = (grp, tuple(sorted(se))) if se else (grp, tuple(sorted({diff_class(k) for k in on if k[0] == "D"})))
                by[sig][ball].append(b)
    names, pos, n = {}, {b: {} for b in balls}, Counter()
    for sig, per in sorted(by.items()):
        single = not sig[1] or not sig[1][0].startswith("diff")
        width = Counter(len(v) for v in per.values()).most_common(1)[0][0]
        if len(per) < 8:
            print("  dropped %s on %d balls: %s" % (sig[0], len(per), " ".join(sig[1][:4])))
            continue
        name = "%s%d" % (sig[0], n[sig[0]])
        n[sig[0]] += 1
        names[name] = sig[1]
        odd = [b for b in balls if len(per.get(b, [])) != width]
        if single and odd:
            print("  %s: %d bits, different on %s" % (name, width, " ".join(odd[:12])))
        for ball, bs in per.items():
            pos[ball][name] = sorted(bs)
    return names, pos


def diff_class(k):
    """Differential settings that share their bits, so that pads with and without true LVDS outputs get the same roles."""
    kind, std = k.split("/")[:2]
    return "diff %s %s" % (kind, "emulated" if std.endswith("_E") else "PECL" if "PECL" in std else "LVDS")


def near(site, tile):
    """Is this routing tile at or next to a pad site? Sites count along the edge as the tile grid does."""
    edge, n = site[1], int(site[2:-1])
    x, y = map(int, re.match(r"x(\d+)y(\d+)$", tile).groups())
    along, across = (y, x) if edge in "lr" else (x, y)
    return abs(along - n) <= 1 and across == {"l": 0, "r": 40, "b": 0, "t": 71}[edge]


DRIVEN = ("O", "OR", "OD", "OX", "OL", "T", "TR", "TN", "B", "BR", "BN")
USES = {"data": (DRIVEN + ("O0", "Z"), ("U", "O1") + IN_KINDS),  # a pad that is never driven has its data tied to 0
        "oe": (TRI_KINDS, ("U",) + OUT_KINDS + IN_KINDS),
        "in": (IN_KINDS + ("B", "BN", "BR", "Z"), ("U", "T", "TN", "TR") + OUT_KINDS)}


def muxes(obs, balls):
    """Routing bits beside each pad that are on only when its output data, enable or input is wired to the fabric."""
    per = []
    for lab, bits in obs:
        t = defaultdict(set)
        for b, (typ, name) in bits.items():
            if typ == "pib":
                t[name].add(b)
        per.append((lab, t))
    names = {n for _, t in per for n in t}
    res = {}
    for ball, (site, _) in balls.items():
        best, tied = None, set()
        for tile in sorted(n for n in names if re.match(r"x\d+y\d+$", n) and near(site, n)):
            got = {}
            for what, (with_, without) in USES.items():
                yes, no, plain = Counter(), Counter(), []
                for lab, t in per:
                    k = lab[ball]["kind"]
                    (yes if k in with_ else no if k in without else Counter()).update(t.get(tile, ()))
                    if what == "oe" and k in OUT_KINDS:
                        plain.append(t.get(tile, set()))
                if what == "oe" and plain and set.intersection(*plain):  # these pads tie even a plain output's enable here
                    tied.add(tile)
                    for b in set.union(*plain):
                        no[b] -= sum(b in x for x in plain)
                    yes.update(dict.fromkeys(set.intersection(*plain), 3))
                got[what] = {b: n for b, n in yes.items() if n >= 3 and not no[b]}
            score = sum(got["data"].values())
            if best is None or score > best[0]:
                best = (score, tile, got)
        _, tile, got = best
        res[ball] = {"in": sorted(got["in"])}
        for what, kind in (("data", "O0"), ("oe", "O" if tile in tied else "Z")):
            on = [(lab[ball]["kind"], t.get(tile, set()) & got[what].keys()) for lab, t in per]
            zero = [b for k, b in on if k == kind]
            code = set.intersection(*zero) if zero else set()  # ties the signal to constant 0
            # The mux has one-hot halves, so its other bits never join this whole code; passing wires do.
            mux = {b for b in got[what] if b in code or not any(b in z for z in zero)
                   and any(not any(b in o and c in o for _, o in on) for c in code)}
            res[ball][what], res[ball][what + "0"] = sorted(mux), sorted(code)
            if len(code) != 2:
                print("  %s: constant %s code has %d bits" % (ball, what, len(code)))
    return res


def truths(c):
    """What the decoder should say for each group of bits, given a ball's setting."""
    k, reg = c["kind"], c["reg"]
    if k == "U":
        pad = "U"
    elif k in ("DI", "DIN", "DO", "DON"):
        pad = k + "|" + c["std"]
    elif k in IN_KINDS + ("CK",):
        pad = "I|" + c["std"]
    else:
        pad = "%s|%s|%s|%s" % ("O" if k in OUT_KINDS else "IO", c["std"], c["drive"], c["slew"])
    ddr = reg if reg.startswith("DDR") else None
    return {"pad": pad, "pull": c.get("pull", "PULLUP" if k == "U" else "NONE"), "delay": str(c.get("n", 0)),
            "ireg": ddr if ddr and k in IN_KINDS else "NONE" if "IREG" not in reg else "LATCH" if k == "IL" else "IREG",
            "oreg": ddr if ddr and k in OUT_KINDS else "OREG" if "OREG" in reg else "NONE",
            "treg": "TREG" if "TREG" in reg else "NONE"}


def tables(obs, names, pos):
    """group -> bit pattern -> the settings that gave it, with their counts."""
    groups = defaultdict(list)
    for n in names:
        groups[re.match(r"[a-z]+", n)[0]].append(n)
    tab = {g: defaultdict(Counter) for g in groups}
    for lab, bits in obs:
        for ball, c in lab.items():
            t = truths(c)
            for g, ns in groups.items():
                pat = fpgaio.pattern(bits, [pos[ball].get(n, ()) for n in ns])
                tab[g][pat][t[g]] += 1
    return {g: {p: dict(c) for p, c in sorted(t.items())} for g, t in tab.items()}, dict(groups)


def collect(work, count, jobs, pkg, seed, plan=None, diff=0.06, supply=None, vary=False, kinds=VARIED, ref18=False):
    """Build `count` designs (one in four with unrelated logic) and read back what each ball got and which bits are on."""
    rng = random.Random(seed)
    designs = [make(rng, pkg, plan, i % 4 == 3, diff, supply, vary, kinds, ref18) for i in range(count)]
    out = []
    for d, folder in run_all(work, designs, jobs):
        own = tiles(folder)
        bits, _ = fpgaio.read_bits(folder + "/x.bin")
        if bits != set(own):
            sys.exit("bits in the file and in bitgen's log differ: " + folder)
        rep = report(folder)
        for b, c in d["cfg"].items():
            check(folder, b, c, rep.get(b))
        out.append(({b: label(d, rep, b) for b in d["cfg"]}, own))
    print("seed %d: %d of %d designs" % (seed, len(out), count))
    return out


def check(folder, ball, c, r):
    """Stop if TD's report says a ball did not get the setting that was asked for."""
    if c["kind"] in ("U", "DIN", "DON"):
        return
    want = {"std": c["std"], "pull": c.get("pull"), "drive": c.get("drive")}
    if not r or any(v and r[k] != v for k, v in want.items()):
        sys.exit("%s: asked for %s on %s, TD reports %s" % (folder, want, ball, r))


def cmd_build(a, pkg):
    balls = pkg[0]
    plan = Counter()
    ofat_obs = collect(a.work, 420, a.jobs, pkg, 1, plan)
    ofat_obs += collect(a.work, 120, a.jobs, pkg, 2, plan, supply=33)  # most settings exist at 3.3 V
    diff_obs = collect(a.work, 90, a.jobs, pkg, 3, Counter(), diff=0.8)
    vary_obs = collect(a.work, 110, a.jobs, pkg, 5, Counter(), supply=33, vary=True)
    vary_obs += collect(a.work, 80, a.jobs, pkg, 6, Counter(), supply=33, vary=True, kinds=RARE)
    free_obs = collect(a.work, 30, a.jobs, pkg, 7, diff=0.4, supply=18, vary=True, ref18=True)
    free_obs += collect(a.work, 120, a.jobs, pkg, 4, vary=True, ref18=True)
    names, pos = positions(ofat_obs + diff_obs + vary_obs, balls)
    obs = ofat_obs + diff_obs + vary_obs + free_obs
    mux = muxes(obs, balls)
    tab, groups = tables(obs, names, pos)
    with open(a.db, "w") as f:
        json.dump({"device": "EG4X20BG256", "made_by": "tools/re/fpgaiodb.py, TD 2026.2 SP1", "groups": groups,
                   "tables": tab, "refused": refused(a.work),
                   "supply": {**{s: v[0] for s, v in STD.items()}, **DIFF_IN, **DIFF_OUT, DIFF_18: 18},
                   "balls": {b: dict(site=balls[b][0], bank=balls[b][1], clock=b in pkg[1],
                                     bits={n: pos[b][n] for n in names if n in pos[b]}, mux=mux[b])
                             for b in sorted(balls, key=fpgaio.ball_order)}}, f, separators=(",", ":"))
        f.write("\n")
    print("%s: %d balls, %d roles, %d bytes" % (a.db, len(balls), len(names), os.path.getsize(a.db)))


def refused(work):
    """Balls TD reserves for configuration, from its own table: name -> setting (gpio: usable, dedicate: refused)."""
    out = {}
    text = open(work + "/package/out.txt").read()
    for names, locs, how in re.findall(r"ARC-1001 :\s+(\S+)\s+\|\s+([A-Z0-9/]+)\s+\|\s+(gpio|dedicate)", text):
        out.update({b: [n, how] for n, b in zip(names.split("/"), locs.split("/"))})
    return out


def cmd_validate(a, pkg):
    """Decode new designs and compare every field with what TD was asked for and reported."""
    db = fpgaio.load_db(a.db)
    right, wrong, wide, fails = Counter(), Counter(), Counter(), []
    for lab, own in collect(a.work, a.count, a.jobs, pkg, a.seed, diff=0.2, vary=True, ref18=True):
        got = fpgaio.decode(set(own), db)
        for ball, c in lab.items():
            for field, ok, n in compare(c, got[ball]):
                (right if ok else wrong)[field] += 1
                wide[field] += n > 1
                if not ok:
                    fails.append((field, ball, key(c), c["reg"], got[ball][SHOWN.get(field, field)]))
    print("field        right  wrong  of these with more than one candidate")
    for f in right | wrong:
        print("%-11s %6d %6d %6d" % (f, right[f], wrong[f], wide[f]))
    for (f, k, g), n in Counter((f, k.split("/")[0], str(g)) for f, _, k, _, g in fails).most_common(15):
        print("  wrong %s x%d: asked %s, decoded %s" % (f, n, k, g))
    for x in fails[:a.show]:
        print("  ", *x)
    return 1 if fails else 0


SHOWN = {"data source": "data", "read back": "reads"}


def compare(c, r):
    """[(field, right, number of candidates)] for one ball; fields that do not apply are left out."""
    k, t = c["kind"], truths(c)
    dirs = {"U": "unused", "I": "in", "O": "out", "IO": "in/out", "DI": "in", "DIN": "in", "DO": "out", "DON": "out"}
    out = [("direction", r["direction"] == dirs[t["pad"].split("|")[0]], 1)]
    if k == "U":
        return out + [("pull", r["pull"] == "PULLUP", 1)]
    out += [("standard", c["std"] in r["standard"], len(r["standard"])),
            ("registers", all(t[g] in r["reg"][g] for g in r["reg"]), max(len(x) for x in r["reg"].values()))]
    if k in ("DI", "DIN", "DO", "DON"):
        return out
    out += [("pull", r["pull"] == c["pull"], 1), ("delay", r["delay"] == c.get("n", 0), 1)]
    if "drive" in c:
        out += [("drive", c["drive"] in r["drive"], len(r["drive"])), ("slew", c["slew"] in r["slew"], len(r["slew"])),
                ("data source", r["data"] == {"O0": "0", "O1": "1", "Z": r["data"]}.get(k, "fabric"), 1)]
    if k in TRI_KINDS:
        out += [("enable", r["enable"] == ("constant" if k == "Z" else "fabric"), 1),
                ("read back", r["reads"] == (k in ("B", "BN", "BR", "Z")), 1)]
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("command", choices=("build", "validate"))
    p.add_argument("--work", required=True, help="folder for the TD runs, outside the repo")
    p.add_argument("--db", default=fpgaio.DB)
    p.add_argument("--jobs", type=int, default=4, help="TD runs at a time")
    p.add_argument("--seed", type=int, default=1000, help="validate: the designs' seed; build uses 1-7")
    p.add_argument("--count", type=int, default=60, help="validate: number of designs")
    p.add_argument("--show", type=int, default=10, help="validate: failures to list")
    a = p.parse_args()
    if a.command == "validate" and a.seed <= 7:
        p.error("seeds 1-7 built the database")
    os.makedirs(a.work, exist_ok=True)
    pkg = package(a.work)
    sys.exit(cmd_build(a, pkg) if a.command == "build" else cmd_validate(a, pkg))


if __name__ == "__main__":
    main()
