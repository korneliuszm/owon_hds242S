#!/usr/bin/env python3
"""Build the FPGA gateware (gateware/): Yosys for resource figures, and Anlogic's TD for place, route and timing.

    python3 tools/gw_build.py            # Yosys, then TD if it is configured
    python3 tools/gw_build.py --no-td    # Yosys only
    python3 tools/gw_build.py --commit HASH   # in a git archive copy: the commit it was made from
    python3 tools/gw_build.py --top fh_bus_top   # stage 2's image: every traced ball an input but the bus's data
    python3 tools/gw_build.py --seed 2   # TD's place seed 2 only, instead of trying 0-3 until timing is met

TD runs where the environment says, and nowhere else:
    FREEHDS_TD_DIR    TD's folder on the build host (the one holding bin/td.sh)
    FREEHDS_TD_HOST   ssh name of the build host; "localhost" for this machine
Yosys comes from PATH, $OSS_CAD_SUITE/bin or SDKs/oss-cad-suite beside the Repos folder. Reports go to build/gateware/
(another top's to build/gateware/<top>/). A bitstream is written only with gateware/constraints/pins.adc, and only
for a top that drives no more than the groups its bench stage allows (TOPS: fh_top never, as it drives all of them;
owner, 2026-12-19; gateware/constraints/README.md). A smaller top
takes its ports' lines of pins.adc, checked the same way. Stage 2's top gives each ball it only listens to the weak
pull of the level stock's gateware gives it (--levels, made by tools/re/fabric/stocklevels.py), and refuses without.

TD places with seed 0 first and, if only the timing failed, again with seeds 1, 2 and 3, keeping the first build that
meets it. A routed build that misses timing or fails another check keeps its timing report as route-seed<n>.timing
beside the other reports, until the next run. The seed goes into BUILD's bits 3-1 (a seed-0 build's BUILD is the
commit's alone), so the scope's BUILD and --commit --seed rebuild that bitstream exactly.
"""
import argparse
import collections
import concurrent.futures
import csv
import json
import os
import pathlib
import re
import shlex
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
GW = ROOT / "gateware"
BUILD = ROOT / "build" / "gateware"
OUT = BUILD
# EG4X20BG256 (DS303): what the figures are measured against
LUTS, REGS, M9K, M32K = 19600, 19600, 64, 16
SLICES = 4900       # of each kind, MSLICE and LSLICE; a slice holds two LUTs and two registers of one enable and reset
FIT = 0.90          # the owner's limit (2026-12-20; 0.75 before); timing at 125 MHz decides (docs/gateware-plan.md)
TD_TIMEOUT = 1800
SEEDS = (0, 1, 2, 3)    # TD's place seeds tried in turn: one build's slack moves +-0.4 ns with placement
# Block RAMs whose start contents nothing needs (frame store, the MCU-loaded generator table), panel balls and
# T13 that can't float during loading (outputs in stock's image too), SYN-5025 (no net named; the pin map build has
# it too); TMST-7700 in td_checks
TD_EXPECTED = re.compile(r'SYN-5025 |SYN-6562 WARNING: The init value of "core/(store|dds/bit_\[\d+\]\$mem)|'
                         r'TMST-7700 |'
                         r'SYN-6021 CRITICAL-WARNING: .*"(lcd_(hsync|rgb\[(0|1|11|12|13|14|15)\])|meter\[0\])"')
TD_VERSION = "Release_2026.2_SP1"
# Each port's register that must sit in its pad (route.area's column), by name: the bus, the ADC, the panel, the DAC
PADS = {"bus_a": "IREG", "bus_ne": "IREG", "bus_noe": "IREG", "bus_nwe": "IREG", "bus_d": "IREG;OREG",
        "adc_a": "DDRX1", "adc_b": "DDRX1", "adc_clk_a": "DDRX1", "adc_clk_b": "DDRX1", "dac_clk": "DDRX1",
        "dac_d": "OREG", "lcd_clk": "OREG", "lcd_hsync": "OREG", "lcd_vsync": "OREG", "lcd_de": "OREG",
        "lcd_rgb": "OREG", "lcd_reset": "OREG", "lcd_cs": "OREG", "lcd_scl": "OREG", "lcd_sda": "OREG"}
PAD_COUNT = {"bus_a": 8, "bus_d": 16, "adc_a": 8, "adc_b": 8, "dac_d": 14, "lcd_rgb": 16}
MUST_STAY = ("EG_PHY_PLL", "EG_LOGIC_MBOOT")
# The tops: their timing constraints, which ports may drive a ball (None: any that stock drives), whether the balls
# it only listens to take stock's levels as pulls (but the bus's and the clock's, which keep pins.adc's), and the ports
# its logic uses (None: all); the others only hold a ball's pull. "stage": the bench stage whose groups it drives; only
# with one does a build write a bitstream (an image drives the groups that passed and the one under test, no other)
PANEL = ("lcd_clk", "lcd_hsync", "lcd_vsync", "lcd_de", "lcd_rgb", "lcd_reset", "lcd_cs", "lcd_scl", "lcd_sda",
         "backlight")
SOUND = ("buzzer", "probe_comp", "meter")     # stage 3's second image
ADC = ("adc_clk_a", "adc_clk_b")               # stage 4's first
FRONT = ("fe_gain", "fe_dc", "fe_bwl", "fe_pos")     # stage 4's second: the relays (fe_att) stay shut
RELAYS = ("fe_att",)                          # stage 5, with:
ROUTE = ("adc_route",)                        # J4, G3: what the ADC's halves listen to
GEN = ("dac_d", "dac_clk", "gen_off", "gen_range", "gen_offset")     # stage 7, in the same image
TOPS = {"fh_top": {"sdc": "constraints/timing.sdc", "drive": None, "pulls": False, "uses": None, "stage": None},
        "fh_bus_top": {"sdc": "constraints/timing_bus.sdc", "drive": ("bus_d",), "pulls": True, "stage": 2,
                       "uses": ("bus_a", "bus_d", "bus_ne", "bus_noe", "bus_nwe", "clk_10m", "adc_a", "adc_b")},
        "fh_bench_top": {"sdc": "constraints/timing_bench.sdc",
                         "drive": ("bus_d", *PANEL, *SOUND, *ADC, *FRONT, *RELAYS, *ROUTE, *GEN),
                         "pulls": True, "stage": 5,
                         "uses": ("bus_a", "bus_d", "bus_ne", "bus_noe", "bus_nwe", "clk_10m", "adc_a", "adc_b",
                                  *PANEL, *SOUND, *ADC, *FRONT, *RELAYS, *ROUTE, *GEN)}}
TOP = "fh_top"
NORMAL = (3, 2)     # rtl/fh_regs.vh's own FH_HIRES_ORDERS and FH_I2C: any other form is a trial, never a bitstream
ORDERS, I2C = NORMAL
OWN_PULL = ("bus_a", "bus_d", "bus_ne", "bus_noe", "bus_nwe", "clk_10m")
LEVELS = ROOT / "out/fabric/stock-levels.csv"
REF_SHA = "1dc9e1ecdb9c3d46814ec2c7bfb5fd6d077f6924db2ef7db631b8184500695b6"  # stock's V8, gw_bench.py's reference
MAKE_LEVELS = ("python3 tools/re/fabric/stocklevels.py out/pinmap/fpga-V8.bin out/fabric/fabric-map.json "
               "(docs/gateware-bench.md)")
PIN_TEXT = ""       # the pin file the build used: td_checks holds TD's pad report against its pulls
PIN_NAME = ""
# Stock's pads as tools/re/fpgaio.py reads V8's image (2026-12-19): each setting's candidates, as its bits allow
# (tests/test_gw_pins.py compares them with the image when out/pinmap/ has it). The faster: converter clocks, DAC data
_IN = {"standard": {"LVCMOS33", "LVCMOS18", "LVCMOS25", "LVTTL33"}, "drive": None, "slew": None,
       "pull": "PULLUP"}
_OUT = {"standard": {"LVCMOS33", "LVTTL33"}, "drive": {"8"}, "slew": {"SLOW"}, "pull": "NONE"}
STOCK_IO = {"in": _IN, "out": _OUT, "inout": dict(_OUT, pull="PULLUP")}
STOCK_IO_BALL = dict.fromkeys("H3 F1 E7 A10 B10 A9 C9 A8 B8 A7 C7 A6 B6 A5 B5 A4 C4".split(),
                              dict(_OUT, standard={"LVCMOS33", "LVCMOS18", "LVTTL33"}, drive={"8", "4"},
                                   slew={"FAST", "MED"}))
# SPI1's four lines, PROGRAMN, INITN, DONE and JTAG: never a port (gateware/constraints/README.md)
CONFIG_BALLS = ("T3", "R11", "T10", "P10", "T2", "R3", "P13", "C12", "A15", "C14", "E14")
AREA_WAY = {"INPUT": "in", "OUTPUT": "out", "INOUT": "inout"}
IMAGE_WAY = {"in": "in", "out": "out", "inout": "in/out"}
LAST = {}           # what td_report read of the build under way
# The record each build leaves beside its outputs (not in git): its keys and their types; None where TD didn't say
SUMMARY = "summary.json"
FIGURES = {"luts": int, "slices": int, "registers": int, "eram9k": int, "eram32k": int, "multipliers": int,
           "setup_slack_ns": float, "hold_slack_ns": float, "fmax_mhz": float, "io_faults": int}
OUTCOMES = ("met", "timing", "failed", "not run")


def build_id(commit):
    """28 bits of the commit, then 1 in the lowest bit when gateware/ has uncommitted changes; bits 3-1 take the
    place seed (with_seed)."""
    if commit:
        return int(commit[:7], 16) << 4

    def git(*a):
        return subprocess.run(["git", "-C", str(ROOT), *a], capture_output=True, text=True, check=True).stdout.strip()
    if not (ROOT / ".git").exists():
        sys.exit("not a git work tree: give the commit with --commit")
    dirty = bool(git("status", "--porcelain", "--", "gateware"))
    return int(git("rev-parse", "HEAD")[:7], 16) << 4 | dirty


def with_seed(ident, seed):
    """BUILD for a place seed: in bits 3-1, beside the commit and the dirty bit."""
    return ident & ~0xE | seed << 1


def trial():
    """Forms for simulation and TD's numbers only: never a bitstream."""
    return (ORDERS, I2C) != NORMAL


def stage(ident, seed=0):
    """A clean copy of what the tools read, with the generated files."""
    work = OUT / "work"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    shutil.copytree(GW / "rtl", work / "rtl")
    shutil.copytree(GW / "constraints", work / "constraints")
    shutil.copy(GW / "build.tcl", work)
    real = work / "constraints/pins.adc"
    if not real.exists():
        pins, text = "pins-traced.adc", pin_file()
    elif TOP == "fh_top":
        pins, text = "constraints/pins.adc", real.read_text()
    else:
        pins, text = f"pins-{TOP}.adc", own_lines(real.read_text())
    bad = check_pins(text)
    if not bad and TOPS[TOP]["pulls"]:
        text, bad = with_pulls(text, read_levels(LEVELS))
        n = collections.Counter(pin_pulls(text).values())
        print(f"pulls from {LEVELS.name} ({LEVELS.read_text().splitlines()[0].lstrip('# ')}): "
              + ", ".join(f"{c} {k}" for k, c in sorted(n.items())))
    if bad:
        sys.exit("pin file refused:\n  " + "\n  ".join(bad))
    global PIN_TEXT, PIN_NAME
    PIN_TEXT, PIN_NAME = text, pins
    if pins != "constraints/pins.adc":
        (work / pins).write_text(text)
    (work / "rtl/build_id.vh").write_text(f"`define FH_BUILD_ID 32'h{ident:08X}\n")
    regs = work / "rtl/fh_regs.vh"
    if trial():
        i2c = f"FH_I2C 2'd{I2C}" if I2C else "FH_NO_I2C"
        regs.write_text(f"`define FH_HIRES_ORDERS 3'd{ORDERS}\n`define {i2c}\n" + regs.read_text())
    files = [p.relative_to(work).as_posix() for p in sorted(work.glob("rtl/**/*.v")) ]
    # build.tcl takes these; it writes a bitstream only with pins.adc there and a stage's top
    (work / "sources.tcl").write_text(f"set top {TOP}\nset pin_file {pins}\nset sdc {TOPS[TOP]['sdc']}\n"
                                      f"set seed {seed}\nset loadable {int(TOPS[TOP]['stage'] is not None and not trial())}\n"
                                      "set sources {" + " ".join(files) + "}\n")
    return work, files


def own_lines(text):
    """The lines of a pin file for this top's ports: the bus's image takes them from the full one, which has a port on
    every ball of balls.csv (tests/test_gw_pins.py), so none is left out."""
    want = {p.split("[")[0] for p in ports()}
    return "".join(line for line in text.splitlines(True) if "set_pin_assignment" not in line or
                   (m := re.match(r"^\s*set_pin_assignment\s*\{\s*(\w+)", line)) and m[1] in want)


def read_levels(path):
    """{ball: row} of stocklevels.py's file: what stock's gateware gives each ball it uses."""
    path = pathlib.Path(path)
    if not path.exists():
        sys.exit(f"{TOP} needs stock's level on each ball, and {path} isn't there: make it with\n  {MAKE_LEVELS}")
    text = path.read_text().splitlines()
    if not text or not text[0].startswith("#") or REF_SHA not in text[0]:
        sys.exit(f"{path}: not made from stock's V8 image ({REF_SHA[:16]}...); make it again with\n  {MAKE_LEVELS}")
    lines = [line for line in text if not line.startswith("#")]
    rows = {r["ball"]: r for r in csv.DictReader(lines)}
    if not rows or any(set(r) != {"ball", "signal", "stock", "pull", "level", "how", "high", "note"}
                       for r in rows.values()):
        sys.exit(f"{path}: not stocklevels.py's columns; make it again with\n  {MAKE_LEVELS}")
    return rows


def stock_pull(row):
    """The weak pull that holds a ball where stock's gateware holds it, or None. A ball stock reads keeps stock's own
    pull, and so does one stock leaves floating: it floats as under stock (with stock's NONE)."""
    if row["stock"] in ("in", "inout") or row["level"] == "float":
        return row["pull"] if row["pull"] in ("PULLUP", "PULLDOWN", "NONE", "KEEPER") else None
    return {"0": "PULLDOWN", "1": "PULLUP"}.get(row["level"])


def with_pulls(text, levels):
    """(pin file, faults): each port the top only listens to, but the bus's and the clock's, gets the pull of stock's
    level on its ball, and no ball stock holds otherwise is left to the pull-up TD gives balls the design doesn't
    use."""
    out, bad, seen = [], [], set()
    for line in text.splitlines(True):
        m = re.match(r"^\s*set_pin_assignment\s*\{\s*(\S+)\s*\}\s*\{([^}]*)\}", line)
        if not m:
            out.append(line)
            continue
        port, attrs = m[1], dict(re.findall(r"(\w+)\s*=\s*([\w.]+)", m[2]))
        ball = attrs.get("LOCATION")
        seen.add(ball)
        if port.split("[")[0] in (*OWN_PULL, *(TOPS[TOP]["drive"] or ())):
            out.append(line)
            continue
        row = levels.get(ball)
        pull = stock_pull(row) if row else None
        if pull is None:
            bad.append(f"{port} on {ball}: " + (f"no pull for stock's level {row['level']!r} ({row['how']})" if row
                                               else "stock's levels file doesn't have this ball"))
            continue
        out.append(f"set_pin_assignment {{ {port} }} {{ LOCATION = {ball}; "
                   f"IOSTANDARD = {attrs.get('IOSTANDARD', 'LVCMOS33')}; PULLTYPE = {pull}; }}\n")
    for ball, row in sorted(levels.items()):
        if ball not in seen and stock_pull(row) != "PULLUP":
            bad.append(f"{ball} ({row['signal'] or 'not in balls.csv'}): stock gives it {row['level']} "
                       f"({row['stock']}), but no port of {TOP} is on it, so TD's pull-up would hold it")
    return "".join(out), bad


def pin_pulls(text):
    """{port: PULLTYPE} of a pin file."""
    return dict(re.findall(r"^\s*set_pin_assignment\s*\{\s*(\S+)\s*\}\s*\{[^}]*?PULLTYPE\s*=\s*(\w+)", text, re.M))


def pad_pulls(area):
    """{port: PullType} of route.area's detailed IO report."""
    return {p + i: pull for p, i, pull in
            re.findall(r"^\s+([a-z_0-9]+)(\[\d+\])?\s+(?:INPUT|OUTPUT|INOUT)\s+\w+\s+\w+\s+\w+\s+\S+\s+(\w+)\s",
                       area, re.M)}


def check_pulls(want, got):
    """Every port's pad has the pull its pin file asked for."""
    bad = [f"{p}: pull {got.get(p, 'missing: no pad')} in route.area, not {w}" for p, w in sorted(want.items())
           if got.get(p) != w]
    return bad or ([] if want else ["the pin file asks for no pull at all"])


def area_pads(area):
    """{port: {way, ball, standard, drive, pull, reg}} of route.area's detailed IO report."""
    row = r"^\s+([a-z_0-9]+)(\[\d+\])?\s+(INPUT|OUTPUT|INOUT)\s+(\w+)\s+(\w+)\s+\w+\s+(\S+)\s+(\w+)\s+(\S+)\s+\S+\s*$"
    return {p + i: dict(way=AREA_WAY[way], ball=ball, standard=std, drive=drive, pull=pull, reg=reg)
            for p, i, way, ball, std, drive, pull, reg in re.findall(row, area, re.M)}


def pin_attrs(text):
    """{port: {setting: value}} of a pin file."""
    return {m[1]: dict(re.findall(r"(\w+)\s*=\s*([\w.]+)", m[2]))
            for m in re.finditer(r"^\s*set_pin_assignment\s*\{\s*(\S+)\s*\}\s*\{([^}]*)\}", text, re.M)}


def stock_io(ball, way):
    """Stock's settings for a ball used this way: the ball's own where fpgaio reads them so, else its direction's."""
    if ball in STOCK_IO_BALL and {r["ball"]: r["direction"] for r in traced()}.get(ball) == way:
        return STOCK_IO_BALL[ball]
    return STOCK_IO[way]


def io_checks(area, pin_text):
    """What in route.area (and the pin file's slew, which it doesn't report) differs from stock's I/O: each port on
    its traced ball in stock's direction (an input where a top only listens), with stock's standard, drive and pull
    (a top that takes stock's levels as pulls: check_pulls), no ball outside balls.csv, none of configuration or
    JTAG."""
    stock = {r["ball"]: r for r in traced()}
    pads, want, attrs, drive = area_pads(area), ports(), pin_attrs(pin_text), TOPS[TOP]["drive"]
    bad = [f"{p}: no pad in route.area" for p in want if p not in pads]
    for port, pad in sorted(pads.items()):
        ball, way, row = pad["ball"], pad["way"], stock.get(pad["ball"])
        listens = drive is not None and want.get(port) == way == "in"
        if port not in want:
            bad.append(f"{port}: a pad in route.area, but no port of {TOP}")
        if ball in CONFIG_BALLS:
            bad.append(f"{port} on {ball}: a configuration or JTAG ball")
        if row is None:
            bad.append(f"{port} on {ball}: a ball stock doesn't use (not in balls.csv)")
            continue
        if row["signal"] != port:
            bad.append(f"{port} on {ball}: stock's {row['signal']}")
        if way != row["direction"] and not listens:
            bad.append(f"{port} on {ball}: {way} after routing, stock's is {row['direction']}")
        io = stock_io(ball, way)
        if pad["standard"] not in io["standard"]:
            bad.append(f"{port} on {ball}: {pad['standard']}, stock's {'/'.join(sorted(io['standard']))}")
        if io["drive"] and pad["drive"] not in io["drive"]:
            bad.append(f"{port} on {ball}: drive {pad['drive']}, stock's {'/'.join(sorted(io['drive']))}")
        if (not TOPS[TOP]["pulls"] or way == "out") and pad["pull"] != io["pull"]:
            bad.append(f"{port} on {ball}: pull {pad['pull']}, stock's {io['pull']}")
        slew = attrs.get(port, {}).get("SLEWRATE")
        if io["slew"] and slew not in io["slew"]:
            bad.append(f"{port} on {ball}: slew {slew or 'not set'} in the pin file, stock's "
                       + "/".join(sorted(io["slew"])))
    return bad


def image_io(balls, pin_text):
    """What in the bitstream read back (fpgaio.decode) differs from stock's I/O on the pin file's balls: the
    direction, and standard, drive and slew where fpgaio reads candidates. bit_checks covers pulls and unused balls."""
    want, bad = ports(), []
    for port, attrs in sorted(pin_attrs(pin_text).items()):
        ball, way = attrs.get("LOCATION"), want.get(port)
        r = balls.get(ball)
        if r is None or way is None:
            bad.append(f"{port} on {ball}: " + ("no such port" if r else "a ball fpgaio doesn't know"))
            continue
        if r["direction"] != IMAGE_WAY[way]:
            bad.append(f"{port} on {ball}: {r['direction']} in the bitstream, not {IMAGE_WAY[way]}")
        io = stock_io(ball, way)
        bad += [f"{port} on {ball}: {key} {'/'.join(r[key]) or 'none'} in the bitstream, stock's "
                + "/".join(sorted(io[key])) for key in ("standard", "drive", "slew")
                if io[key] and not set(r[key]) & io[key]]
    return bad


def ports():
    """{port bit: direction} of the top being built."""
    text = re.sub(r"//.*", "", (GW / f"rtl/{TOP}.v").read_text())
    found = {}
    ports = text.split(");")[0]
    for way, width, name in re.findall(r"^\s*(input|output|inout)\s+(?:\[(\d+):0\]\s+)?(\w+)", ports, re.M):
        found.update({f"{name}[{i}]" if width else name: way.replace("put", "") for i in range(int(width or 0) + 1)})
    return found


def traced():
    """Rows of balls.csv: what stock does with each ball."""
    return list(csv.DictReader((GW / "constraints/balls.csv").read_text().splitlines()))


def pin_file():
    """The traced balls for today's ports, electrically as stock sets them."""
    ball = {r["signal"]: r["ball"] for r in traced()}
    out = ""
    for port, way in ports().items():
        fast = port.startswith(("adc_clk", "dac_"))
        slew = "FAST;" if fast else "SLOW;"
        how = {"in": " PULLTYPE = PULLUP;", "inout": " PULLTYPE = PULLUP; DRIVESTRENGTH = 8; SLEWRATE = SLOW;",
               "out": " PULLTYPE = NONE; DRIVESTRENGTH = 8; SLEWRATE = " + slew}[way]
        if port not in ball:
            sys.exit(f"{port}: no ball of that name in gateware/constraints/balls.csv")
        out += f"set_pin_assignment {{ {port} }} {{ LOCATION = {ball[port]}; IOSTANDARD = LVCMOS33;{how} }}\n"
    return out


def check_pins(text):
    """What is wrong with a pin file: each port bit on one ball, each ball used the way stock uses it, and for that
    signal."""
    stock = {r["ball"]: (r["direction"], r["signal"]) for r in traced()}
    given = re.findall(r"^\s*set_pin_assignment\s*\{\s*(\S+)\s*\}\s*\{[^}]*?LOCATION\s*=\s*(\w+)", text, re.M)
    want, bad = ports(), []
    for what, names in (("port", [p for p, _ in given]), ("ball", [b for _, b in given])):
        bad += [f"{what} {n} twice" for n in sorted({n for n in names if names.count(n) > 1})]
    bad += [f"{p}: no ball, so TD would choose one" for p in want if p not in dict(given)]
    drive = TOPS[TOP]["drive"]
    for port, ball in given:
        listens = drive is not None and want.get(port) == "in"     # an input drives nothing, on any ball of its signal
        if port not in want:
            bad.append(f"{port}: no such port")
        elif stock.get(ball) != (want[port], port) and not (listens and stock.get(ball, ("", ""))[1] == port):
            bad.append(f"{port} ({want[port]}) on {ball}, where stock has {' '.join(stock.get(ball, ('nothing',)))}")
    if drive is not None:
        bad += [f"{p}: {TOP} drives only {', '.join(drive)}" for p, way in want.items()
                if way != "in" and p.split("[")[0] not in drive]
    if len(given) != text.count("set_pin_assignment"):
        bad.append("a line that isn't understood")
    return bad + bus_pulls(text)


def bus_pulls(text):
    """Every top's bus lines pulled up: NE and NOE low unasked would let us drive the bus."""
    bad = []
    for m in re.finditer(r"^\s*set_pin_assignment\s*\{\s*(\S+)\s*\}\s*\{([^}]*)\}", text, re.M):
        pull = dict(re.findall(r"(\w+)\s*=\s*([\w.]+)", m[2])).get("PULLTYPE", "TD default")
        if m[1].split("[")[0] in OWN_PULL and m[1] != "clk_10m" and pull != "PULLUP":
            bad.append(f"{m[1]}: the bus is pulled up, not {pull}")
    return bad


def yosys(work, files):
    exe = None
    for place in (os.environ.get("OSS_CAD_SUITE"), ROOT.parent.parent / "SDKs" / "oss-cad-suite"):
        if place and (pathlib.Path(place) / "bin/yosys").exists():
            exe = str(pathlib.Path(place) / "bin/yosys")
            break
    exe = exe or shutil.which("yosys") or sys.exit("yosys not found: put it on PATH or set OSS_CAD_SUITE")
    # Yosys's own black box of the PLL lacks load_reg, which TD's primitive has: use one with it
    (work / "pll_bb.v").write_text(pll_black_box())
    script = (f"read_verilog -lib +/anlogic/cells_sim.v +/anlogic/eagle_bb.v; read_verilog -lib -overwrite pll_bb.v; "
              f"read_verilog -Irtl {' '.join(files)}; hierarchy -check -top {TOP}; "
              f"synth_anlogic -top {TOP} -run flatten:; check -assert; tee -o stat.txt stat")
    r = subprocess.run([exe, "-l", "yosys.log", "-p", script], cwd=work, capture_output=True, text=True, timeout=900)
    log = work / "yosys.log"
    if log.exists():
        shutil.copy(log, OUT)
    if r.returncode:
        sys.exit(f"Yosys failed, see {OUT / 'yosys.log'}:\n" + (r.stdout + r.stderr)[-2000:])
    warn = sorted({w for w in re.findall(r"^Warning: .*", log.read_text(), re.M)})
    cells = dict(_cells((work / "stat.txt").read_text()))
    # The chip has 4-input LUTs: a LUT5 is two of them and a multiplexer, a LUT6 four
    luts = sum(n * {"AL_MAP_LUT5": 2, "AL_MAP_LUT6": 4}.get(c, 1) for c, n in cells.items()
               if c.startswith("AL_MAP_LUT")) + cells.get("AL_MAP_ADDER", 0)
    gone = [c for c in MUST_STAY if not cells.get(c)]
    regs = cells.get("AL_MAP_SEQ", 0)
    brams = {c: n for c, n in cells.items() if "BRAM" in c}
    print(f"Yosys: {luts} LUTs incl. {cells.get('AL_MAP_ADDER', 0)} adder bits ({luts / LUTS:.1%} of {LUTS}), "
          f"{regs} registers ({regs / REGS:.1%}), block RAM {brams or 'none'}")
    for w in warn:
        print("  " + w)
    if gone:
        print(f"  synthesis removed {', '.join(gone)}")
    if luts > FIT * LUTS:
        print(f"  over {FIT:.0%} of the LUTs: timing at 125 MHz gets hard")
    return not warn and not gone


def _cells(text):
    """(cell, count) pairs of `stat`, whichever way round this Yosys prints them."""
    found = []
    for line in text.splitlines():
        words = line.split()
        name = [w for w in words if re.fullmatch(r"(AL_|EG_)\w+", w)]
        count = [w for w in words if w.isdigit()]
        if len(name) == 1 and count:
            found.append((name[0], int(count[0])))
    return found


def pll_black_box():
    """The port list of sim/models/eg_phy_pll.v, without its body."""
    text = (GW / "sim/models/eg_phy_pll.v").read_text()
    head = text[text.index("module EG_PHY_PLL"):]
    return "(* blackbox *)\n" + head[:head.index(");") + 2] + "\nendmodule\n"


def td_run(work, host, folder):
    """Run build.tcl in work, here or on the build host (which gets a copy and gives it back). The finished process."""
    local = host in ("localhost", "127.0.0.1")
    tool = f"{folder.rstrip('/')}/bin/td.sh"
    if local:
        cmd = [tool, "-b", "build.tcl", "-log", "td.log"]
        r = subprocess.run(cmd, cwd=work, capture_output=True, text=True, timeout=TD_TIMEOUT)
    else:
        made = subprocess.run(["ssh", host, "mktemp -d"], capture_output=True, text=True, timeout=60)
        remote = made.stdout.strip()
        if made.returncode or not remote.startswith("/"):
            sys.exit(f"build host: {made.stderr.strip() or 'no temporary folder'}")
        q = shlex.quote(remote)
        try:
            subprocess.run(["rsync", "-a", f"{work}/", f"{host}:{remote}/"], check=True, timeout=300)
            cmd = f"cd {q} && timeout {TD_TIMEOUT} {shlex.quote(tool)} -b build.tcl -log td.log"
            r = subprocess.run(["ssh", host, cmd],
                               capture_output=True, text=True, timeout=TD_TIMEOUT + 60)
            subprocess.run(["rsync", "-a", f"{host}:{remote}/", f"{work}/"], check=True, timeout=300)
        finally:
            subprocess.run(["ssh", host, f"rm -rf {q}"], timeout=60)
    return r


def td(work, host, folder):
    """(outcome, worst setup slack or None): "met", "timing" when only the timing failed (another seed may meet
    it), or "failed"."""
    r = td_run(work, host, folder)
    log = r.stdout + r.stderr
    (OUT / "td.log").write_text(log)
    for name in ("rtl.area", "gate.area", "route.area", "route.timing", "check.timing", "exception.timing",
                 f"{TOP}.bit", f"{TOP}.bin"):
        (OUT / name).unlink(missing_ok=True)
        if (work / name).exists():
            shutil.copy(work / name, OUT)
    if r.returncode or "FREEHDS: build finished" not in log or not (OUT / "route.timing").exists():
        print(f"TD failed, see {OUT / 'td.log'}")
        print("\n".join(line for line in log.splitlines() if "ERROR" in line.upper())[-2000:])
        LAST.update(slices=slices(log))
        if LAST["slices"]:
            print(slices_line(LAST["slices"]))
        drop_bitstream(work)
        return "failed", None
    met, warn, slack = td_report(log)
    ok = met and not warn
    if ok and (OUT / f"{TOP}.bin").exists():
        bad = bit_checks(OUT / f"{TOP}.bin", PIN_TEXT, TOPS[TOP]["drive"])
        bad += image_io(read_image(OUT / f"{TOP}.bin"), PIN_TEXT)
        if TOPS[TOP]["drive"]:
            drives = driver_faults(OUT / f"{TOP}.bin")
            bad += drives
            print("TD: what the bitstream can drive (tools/re/fabric/drivers.py): " + (f"{len(drives)} faults" if drives
                  else "the 16 data balls only while NE and NOE are low" + ("" if TOPS[TOP]["drive"] == ("bus_d",) else
                  ", and the open groups' outputs")))
        for w in bad:
            print("  " + w)
        print(f"TD: the bitstream read back: {len(bad) or 'no'} ball{'s' if len(bad) != 1 else ''} differ from the pin "
              "file's pulls, stock's directions, standards, drives and slews, or an unused ball's pull-up")
        LAST["io_faults"] += len(bad)
        ok = not bad
    if not ok:
        drop_bitstream(work)
    return ("met" if ok else "timing" if not met and not warn else "failed"), slack


def bit_checks(image, pin_text, drive):
    """The bitstream read back by tools/re/fpgaio.py: each ball with the pin file's pull, an unused one with the
    pull-up, and only the balls of ports in drive (names without index; None: any) in/out. Also for the pin mapping's
    image."""
    return bit_checks_balls(read_image(image), pin_text, drive)


def bit_checks_balls(balls, pin_text, drive):
    """bit_checks on fpgaio.decode's reading."""
    lines =re.findall(r"^\s*set_pin_assignment\s*\{\s*(\S+)\s*\}\s*\{[^}]*?LOCATION\s*=\s*(\w+);[^}]*?"
                       r"PULLTYPE\s*=\s*(\w+)", pin_text, re.M)
    want = {ball: (port, pull) for port, ball, pull in lines}
    bad = []
    for ball, r in sorted(balls.items()):
        port, pull = want.get(ball, (None, "PULLUP"))
        if port is None and r["direction"] != "unused":
            bad.append(f"{ball}: {r['direction']}, though the pin file doesn't name it")
        if r["pull"] != pull:
            bad.append(f"{ball} ({port or 'unused'}): pull {r['pull']} in the bitstream, not {pull}")
        if port and drive is not None and r["direction"] != "in" and port.split("[")[0] not in drive:
            bad.append(f"{ball} ({port}): {r['direction']} in the bitstream, where only {', '.join(drive)} may drive")
    return bad


def driver_faults(image):
    """tools/re/fabric/drivers.py on a bitstream: what it may drive beside the bus's data is its top's."""
    sys.path.insert(0, str(ROOT / "tools/re/fabric"))
    import drivers
    if not drivers.MAP.exists():
        return [f"{drivers.MAP} missing: what the image can drive isn't proven (docs/development.md)"]
    return drivers.faults(str(image), out=drivers.signal_balls(TOPS[TOP]["drive"]))


def read_image(image):
    """{ball: settings} of a bitstream, by tools/re/fpgaio.py."""
    sys.path.insert(0, str(ROOT / "tools/re"))
    import fpgaio
    return fpgaio.decode(fpgaio.read_bits(str(image))[0], fpgaio.load_db())


def drop_bitstream(work):
    """A build that failed its timing or checks leaves no bitstream that could be taken for a good one: neither the
    copy in OUT nor TD's own in the work folder, which the last seed tried leaves behind."""
    for folder in (OUT, work):
        for name in (f"{TOP}.bit", f"{TOP}.bin"):
            if (folder / name).exists():
                (folder / name).unlink()
                print(f"TD: {folder.name}/{name} removed: the build failed")


def slices(log):
    """The slices TD packed the design into, the larger kind's count of SLICES (so also of a build it couldn't place),
    or None. They run out before the LUTs: registers of different enables and resets share none."""
    found = re.findall(r"(\d+) mslices, (\d+) lslices", log)
    return max(map(int, found[-1])) if found else None


def slices_line(n):
    """What to print of them, with the warning past FIT."""
    if not n:
        return "TD: no slice count in its log"
    return (f"TD: {n} of {SLICES} slices of a kind ({n / SLICES:.1%})"
            + (f": over {FIT:.0%}, little room is left" if n > FIT * SLICES else ""))


def td_report(log):
    area, timing = (OUT / "route.area").read_text(), (OUT / "route.timing").read_text()

    def used(name):
        return int(re.search(rf"^\s*#{name}\s+(\d+)", area, re.M)[1])
    print(f"TD: {used('lut')} LUTs ({used('lut') / LUTS:.1%}), {used('reg')} registers ({used('reg') / REGS:.1%}), "
          f"{used('bram9k')} of {M9K} ERAM9K, {used('bram32k')} of {M32K} ERAM32K, {used('dsp')} multipliers")
    print(slices_line(slices(log)))
    setup = float(re.search(r"SWNS:\s*(-?[\d.]+)ns", timing)[1])
    hold = float(re.search(r"HWNS:\s*(-?[\d.]+)ns", timing)[1])
    fmax = re.search(r"^Fmax\s*:\s*([\d.]+)MHz", timing, re.M)[1]
    met = setup >= 0 and hold >= 0
    print(f"TD: {fmax} MHz after routing, worst slack {setup} ns setup, {hold} ns hold: timing "
          + ("met at 125 MHz" if met else "NOT MET"))
    io = io_checks(area, PIN_TEXT)
    print(f"TD: I/O after routing ({PIN_NAME}): {len(area_pads(area))} pads against stock's balls, directions, "
          f"standards, drives, pulls and slews, none on configuration or JTAG balls: {len(io) or 'none'} differ")
    LAST.update(luts=used("lut"), slices=slices(log), registers=used("reg"), eram9k=used("bram9k"),
                eram32k=used("bram32k"), multipliers=used("dsp"), setup_slack_ns=setup, hold_slack_ns=hold,
                fmax_mhz=float(fmax), io_faults=len(io))
    warn = sorted({w for w in re.findall(r"\b[A-Z]+-\d+ (?:CRITICAL-)?WARNING: .*", log)
                   if not TD_EXPECTED.search(w) and not held_port(w)})
    warn += td_checks(log, used) + io
    for w in warn:
        print("  " + w[:200])
    print("TD: bitstream " + (f"{OUT / (TOP + '.bin')}" if (OUT / f"{TOP}.bin").exists() else
                              "not written: " + ("a trial (--orders, --i2c)" if trial() else "no pin map" if TOPS[TOP]["stage"] else
                              f"{TOP} drives every group, more than any stage allows")
                              + " (gateware/constraints/README.md)"))
    return met, warn, setup


def held_port(warning):
    """TD's "no load" on a port that only holds its ball's pull: by design, so not a fault."""
    m = re.match(rf'SYN-5014 WARNING: Port "(\w+)(\[\d+\])?" in model {TOP} is either unconnected or has no load',
                 warning)
    uses = TOPS[TOP]["uses"]
    return bool(m and uses is not None and m[1] in {p.split("[")[0] for p in ports()} and m[1] not in uses)


def td_checks(log, used):
    """What TD gets wrong without an error: ignored constraints, registers left out of the pads, a lost cell."""
    bad = []
    if TD_VERSION not in log:
        bad.append(f"not TD {TD_VERSION}: the result may differ")
    rows = re.findall(r"^\s+(\d+)\s+(\d+)\s+(\d+)\s+(\d+)\s+(set_\w+ .*)$", (OUT / "check.timing").read_text(), re.M)
    if not rows:
        bad.append("check.timing lists no max delay: its format or timing.sdc changed")
    bad += [f"{lost} of {total} paths ignored: {what.strip()}" for total, _, _, lost, what in rows if int(lost)]
    for what, n in re.findall(r"^4\. checking (invalid constraint)\((\d+)\)", (OUT / "check.timing").read_text(), re.M):
        if int(n):
            bad.append(f"{n} {what}s in timing.sdc")
    area = (OUT / "route.area").read_text()
    rows = re.findall(r"^\s+([a-z_0-9]+)(\[\d+\])?\s+(?:INPUT|OUTPUT|INOUT)\s.*?\s(\S+)\s+\S+\s*$", area, re.M)
    mine = {p.split("[")[0] for p in ports()}
    drive = TOPS[TOP]["drive"]
    if drive is not None:   # what the pads really are after routing, not only what the top declares
        bad += [f"{p}{i} is an {way} pad: {TOP} drives only {', '.join(drive)}" for p, i, way in
                re.findall(r"^\s+([a-z_0-9]+)(\[\d+\])?\s+(OUTPUT|INOUT)\s", area, re.M) if p not in drive]
    uses = TOPS[TOP]["uses"]
    for port, want in PADS.items():
        if port not in mine or uses is not None and port not in uses:
            continue
        got = [(f"{p}{i}", r) for p, i, r in rows if p == port]
        if len(got) != PAD_COUNT.get(port, 1):
            bad.append(f"{port}: {len(got)} pads in route.area, not {PAD_COUNT.get(port, 1)}")
        bad += [f"{p} has {r}, not {want}: its register left the pad" for p, r in got if r != want]
    # The PLL's step clock is its own output 0, which only local routing reaches: adc_phase.v holds its inputs still
    check = (OUT / "check.timing").read_text()
    local = re.search(r"^2\.4 There (?:is|are) (\d+) local clocks?\..*?\n\n(.*?)\n\n", check, re.M | re.S)
    if local and int(local[1]) and local[2].split() != ["pll/pll.clkc[0]"]:
        bad.append("local clocks: " + " ".join(local[2].split()))
    severe = re.findall(r"TMST-7700 CRITICAL-WARNING: (\d+) SEVERE", log)
    if len(severe) != log.count("TMST-7700"):
        bad.append("a TMST-7700 line in a form not known here")
    if not re.search(r"^2\.4 There (?:is|are) \d+ local clocks?\.", check, re.M):
        bad.append("check.timing has no section 2.4 (local clocks): its format changed")
    if severe and (severe != ["1"] or not local or local[2].split() != ["pll/pll.clkc[0]"]):
        bad.append(f"{severe[0]} severe timing constraint issues besides the step clock (check.timing)")
    bad += check_pulls(pin_pulls(PIN_TEXT), pad_pulls(area))
    if not re.search(r"^FREEHDS: rebootn reaches: .*config_inst", log, re.M):
        bad.append("the reload cell is gone after routing")
    return bad


def commit_of(commit):
    """The full commit, or --commit's as given."""
    if commit:
        return commit
    return subprocess.run(["git", "-C", str(ROOT), "rev-parse", "HEAD"], capture_output=True, text=True,
                          check=True).stdout.strip()


def summary(ident, commit, tried, figures, bitstream):
    """The record of a build: the kept seed's figures ({seed: td_report's}), every seed tried, the build's ID."""
    seed, outcome, _ = tried[-1]
    got = figures.get(seed, {})
    return {"format": 1, "top": TOP, "build": f"{with_seed(ident, seed):08X}", "commit": commit,
            "dirty": bool(ident & 1), "seed": seed, "outcome": outcome,
            "tried": [{"seed": s, "outcome": o, "setup_slack_ns": v} for s, o, v in tried],
            **{k: got.get(k) for k in FIGURES}, "bitstream": bitstream, "td": TD_VERSION if got else None}


def check_summary(rec):
    """What is wrong with a summary's form: its keys, their types, and a met build's figures all there."""
    keys = ["format", "top", "build", "commit", "dirty", "seed", "outcome", "tried", *FIGURES, "bitstream", "td"]
    if not isinstance(rec, dict) or list(rec) != keys:
        return [f"keys {list(rec) if isinstance(rec, dict) else type(rec).__name__}, not {keys}"]
    bad = [f"{k}: {rec[k]!r}" for k, ok in (
        ("format", rec["format"] == 1), ("top", rec["top"] in TOPS),
        ("build", isinstance(rec["build"], str) and re.fullmatch(r"[0-9A-F]{8}", rec["build"])),
        ("commit", isinstance(rec["commit"], str) and re.fullmatch(r"[0-9a-f]{7,40}", rec["commit"])),
        ("dirty", isinstance(rec["dirty"], bool)), ("seed", rec["seed"] in range(8)),
        ("outcome", rec["outcome"] in OUTCOMES), ("bitstream", isinstance(rec["bitstream"], bool)),
        ("td", rec["td"] in (None, TD_VERSION))) if not ok]
    if bad:
        return bad
    if int(rec["build"], 16) != int(rec["commit"][:7], 16) << 4 | rec["seed"] << 1 | rec["dirty"]:
        bad.append(f"build {rec['build']}: not commit {rec['commit'][:7]}, seed {rec['seed']}, dirty {rec['dirty']}")
    for k, kind in FIGURES.items():
        v = rec[k]
        if v is None and rec["outcome"] == "met" or v is not None and (type(v) is not kind and not
                                                                     (kind is float and type(v) is int)):
            bad.append(f"{k}: {v!r}")
    tried = rec["tried"]
    if not isinstance(tried, list) or not tried or any(
            not isinstance(x, dict) or set(x) != {"seed", "outcome", "setup_slack_ns"} or x["outcome"] not in OUTCOMES
            for x in tried) or (tried[-1]["seed"], tried[-1]["outcome"]) != (rec["seed"], rec["outcome"]):
        bad.append(f"tried: {tried!r}")
    return bad


def write_summary(rec):
    bad = check_summary(rec)
    if bad:
        sys.exit("summary not written, its form is wrong: " + "; ".join(bad))
    (OUT / SUMMARY).write_text(json.dumps(rec, indent=1) + "\n")
    print(f"summary: {OUT / SUMMARY}")


def sweep(seeds, attempt):
    """[(seed, outcome, slack)] of attempt(seed) over seeds in turn, up to the first that meets timing; a failure that
    isn't the timing's ends it too, as another placement won't mend it."""
    tried = []
    for seed in seeds:
        outcome, slack = attempt(seed)
        tried.append((seed, outcome, slack))
        if outcome != "timing":
            break
    return tried


def main():
    global TOP, OUT, LEVELS, ORDERS, I2C
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--no-td", action="store_true", help="Yosys only")
    ap.add_argument("--commit", help="the commit of a copy without .git")
    ap.add_argument("--top", choices=sorted(TOPS), default="fh_top",
                    help="fh_bus_top: stage 2's image, fh_bench_top: stage 3's on "
                    "(docs/gateware-bench.md); reports in build/gateware/<top>/")
    ap.add_argument("--levels", default=str(LEVELS), help="a stage's top: stock's level on each ball (stocklevels.py)")
    ap.add_argument("--seed", type=int, choices=range(8), metavar="0-7",
                    help=f"TD's place seed, this one only (default: {', '.join(map(str, SEEDS))} until one meets)")
    ap.add_argument("--orders", type=int, choices=(1, 3, 5, 7), default=NORMAL[0],
                    help="high resolution's filters: 3 the sum and CIC2, or a trial without a bitstream: 1 the sum alone, "
                    "5 CIC3 in CIC2's place, 7 all (docs/gateware-cic.md)")
    ap.add_argument("--i2c", type=int, choices=(0, 1, 2), default=NORMAL[1],
                    help="serial triggers: 2 UART and I2C, or a trial without a bitstream: 1 without the data byte before, "
                    "0 UART alone (docs/gateware-i2c.md)")
    a = ap.parse_args()
    ORDERS, I2C = a.orders, a.i2c
    TOP, LEVELS = a.top, pathlib.Path(a.levels)
    OUT = BUILD if TOP == "fh_top" else BUILD / TOP
    OUT.mkdir(parents=True, exist_ok=True)
    ident = build_id(a.commit)
    host, folder = os.environ.get("FREEHDS_TD_HOST"), os.environ.get("FREEHDS_TD_DIR")
    use_td = bool(host and folder) and not a.no_td
    seeds = SEEDS if a.seed is None else (a.seed,)
    synth, figures = [], {}
    commit = commit_of(a.commit)
    (OUT / SUMMARY).unlink(missing_ok=True)
    for old in OUT.glob("route-seed*.timing"):
        old.unlink()

    def attempt(seed):
        ident_s = with_seed(ident, seed)
        print(f"build {ident_s:08X}, place seed {seed}" + (" (uncommitted changes)" if ident & 1 else ""))
        work, files = stage(ident_s, seed)
        LAST.clear()
        if synth:
            got = td(work, host, folder)
        else:
            with concurrent.futures.ThreadPoolExecutor() as pool:   # neither reads what the other writes
                placed = pool.submit(td, work, host, folder)
                synth.append(yosys(work, files))
                got = placed.result()
        figures[seed] = dict(LAST)
        if got[0] != "met" and (OUT / "route.timing").exists():      # the next seed writes over it
            shutil.copy(OUT / "route.timing", OUT / f"route-seed{seed}.timing")
        return got

    if not use_td:
        ident_s = with_seed(ident, seeds[0])
        print(f"build {ident_s:08X}" + (" (uncommitted changes)" if ident & 1 else ""))
        ok = yosys(*stage(ident_s, seeds[0]))
        if not a.no_td:
            print("TD: not run (FREEHDS_TD_HOST and FREEHDS_TD_DIR not set), so no timing")
        write_summary(summary(ident, commit, [(seeds[0], "not run", None)], {}, False))
        return not ok
    tried = sweep(seeds, attempt)
    seed, outcome, _ = tried[-1]
    write_summary(summary(ident, commit, tried, figures, (OUT / f"{TOP}.bin").exists()))
    slacks = ", ".join(f"seed {s} {'failed' if v is None else f'{v:+.3f} ns'}" for s, _, v in tried)
    if outcome == "met":
        print(f"TD: timing met with place seed {seed} ({slacks}); its outputs are in {OUT}; rebuild it with "
              f"--commit {ident >> 4:07x} --seed {seed}" + (", but gateware/ had uncommitted changes" if ident & 1
                                                            else ""))
    else:
        print(f"TD: no build met timing and its checks ({slacks}); {OUT} has place seed {seed}'s")
    return not (outcome == "met" and synth[0])


if __name__ == "__main__":
    sys.exit(main())
