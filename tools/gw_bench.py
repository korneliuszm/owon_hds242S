#!/usr/bin/env python3
"""Checks for the gateware's stages on the scope (docs/gateware-bench.md): what would otherwise be compared by eye.

    python3 tools/gw_bench.py files                          # this machine has the tools and the files not in git
    python3 tools/gw_bench.py image out/backup/<id>/fpgaflash.bin [--numbers]   # stage 1: the unit's FPGA image
    python3 tools/gw_bench.py map out/pinmap/result-1.csv [...]    # stage 1: the pin mapping against the traced bus
    .venv/bin/python tools/gw_bench.py bus [--count N]       # stage 2: the firmware's bus test, our gateware only
    .venv/bin/python tools/gw_bench.py port                  # stage 2: the ADC port's count and raw balls, the same
    .venv/bin/python tools/gw_bench.py adc codes|phase OUT.json [--ch 1 2]   # stage 4: the ADC, our gateware only
    .venv/bin/python tools/gw_bench.py sweep OUT.json [--gen] [--dry-run]    # stages 1, 5, 7: readings over SCPI
    .venv/bin/python tools/gw_bench.py after7 trims|zero|image|shut|fault    # after stage 7 (the runbook's section)
    python3 tools/gw_bench.py compare BASE.json NEW.json     # stages 5, 7: against stage 1's readings
    .venv/bin/python tools/gw_bench.py trgout                # session 3, first: trigger out on Gen Out and the terminal

Verdicts: SAME (exit 0), ASK (exit 2: show the owner before going on), STOP (exit 1: the runbook says what not to do
next). files, image, map and compare are offline. bus, port, adc and sweep talk to the scope over USB (or --ble): they
write no flash, never select a meter current path, and touch the generator only with --gen; settings are put back.
"""
import argparse
import contextlib
import csv
import datetime
import difflib
import hashlib
import json
import math
import random
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path[:0] = [str(HERE / "re"), str(HERE / "host")]
import fpgaio  # noqa: E402
import memdepth  # noqa: E402

OUT = ROOT / "out" / "bench"
BALLS = ROOT / "gateware/constraints/balls.csv"
# Stock's V8 image, the reference (owner, 2026-12-19): the 2 MB flash of an HDS25S or HDS242S on V8, so a unit's own
# backup is it when the SHA-256 agrees; the file is needed only to compare another image
REFERENCE = ROOT / "out/pinmap/fpga-V8.bin"
REF_SHA = "1dc9e1ecdb9c3d46814ec2c7bfb5fd6d077f6924db2ef7db631b8184500695b6"
MAP = ROOT / "out/fabric/fabric-map.json"
# Not in git; their SHA-256 as recorded in docs/development.md "On another machine"
FILES = {"out/pinmap/pinmap.bin": "9ad32426e9606a266cc1cdcb74670e95ff27d1bd6af1b90b822a4379b9a81f0d",
         "out/fabric/fabric-map.json": "04f77a3f60798d8a4f4d3cabef76544ee8e2567732209f54b293179e2a9f6506",
         "out/pinmap/pinmap.bit": "bb5b63ed45528a91ed901836b71fb25b1e3c2138f4b6979f8b42c5ca7fe5185f"}
SPI_CONFIG = ("cso_b", "cclk", "mosi", "miso")   # SPI1's balls: undriven, or the MCU can't reach the flash
SAME, STOP, ASK = 0, 1, 2
VDIV = [0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10]   # the scope's ten ranges at probe 1x
COUPLINGS = ("DC", "AC", "GND")
CLIP = 120          # record counts (25 a division) from the middle: at the ADC's edge
GEN_CASES = [("SIN", 1e3, 1.0, 0.0), ("SIN", 1e3, 2.0, 0.0), ("SIN", 1e3, 3.5, 0.0), ("SIN", 1e3, 1.0, -1.0),
             ("SIN", 1e3, 1.0, 1.0), ("SIN", 100.0, 2.0, 0.0), ("SIN", 1e5, 2.0, 0.0), ("SIN", 1e6, 2.0, 0.0),
             ("SQU", 1e3, 2.0, 0.0)]   # shape, Hz, Vpp at High-Z, offset V: all within CH1 at 0.5 V/div


def say(verdict: int, text: str) -> int:
    print(f"{('SAME', 'STOP', 'ASK')[verdict]}: {text}")
    return verdict


def worst(*v: int) -> int:
    return STOP if STOP in v else ASK if ASK in v else SAME


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def traced() -> list[dict]:
    """gateware/constraints/balls.csv: what stock does with each ball, as traced (V8 and V6.1.0 alike)."""
    with BALLS.open() as f:
        return list(csv.DictReader(f))


# --- files ---------------------------------------------------------------------------------------------------------

def files(_a) -> int:
    v = SAME
    for rel, want in FILES.items():
        p = ROOT / rel
        got = sha256(p) if p.exists() else None
        if got != want:
            optional = rel.endswith(".bit")   # only the JTAG rescue needs it
            v = worst(v, ASK if optional else STOP)
            print(f"{'missing' if got is None else 'DIFFERS'}: {rel}" + (" (JTAG rescue only)" if optional else ""))
        else:
            print(f"ok: {rel}")
    for tool, need in (("openocd", True), ("openFPGALoader", False), ("arm-none-eabi-gcc", True)):
        if not shutil.which(tool):
            v = worst(v, STOP if need else ASK)
            print(f"missing: {tool} on PATH" + ("" if need else " (JTAG rescue only)"))
    if shutil.which("arm-none-eabi-gcc"):
        ver = subprocess.run(["arm-none-eabi-gcc", "--version"], capture_output=True, text=True).stdout.split("\n")[0]
        if "15.3" not in ver:
            v = worst(v, STOP)
            print(f"DIFFERS: {ver} (CMakeLists.txt takes only Arm GNU Toolchain 15.3.Rel2)")
    py = ROOT / ".venv/bin/python"
    if not py.exists() or subprocess.run([str(py), "-c", "import usb, numpy, bleak"], capture_output=True).returncode:
        v = worst(v, STOP)
        print("missing: .venv with tools/requirements.txt (uv venv && uv pip install -r tools/requirements.txt)")
    for img in ("build/install.bin", "build/app.bin"):
        if not (ROOT / img).exists():
            v = worst(v, STOP)
            print(f"missing: {img} (cmake -S . -B build && cmake --build build --parallel)")
    backups = sorted(ROOT.glob("out/backup/*/fpgaflash.bin"))
    print(f"backups here: {len(backups)}" + (" (gateware.py then needs --backup)" if len(backups) > 1 else ""))
    git = subprocess.run(["git", "-C", str(ROOT), "status", "--porcelain", "--branch"], capture_output=True, text=True)
    head, *changed = git.stdout.splitlines() or ["?"]
    print(f"git: {head.lstrip('# ')}" + (f", {len(changed)} files changed" if changed else ", clean"))
    return say(v, "all there" if v == SAME else "see above")


# --- image ---------------------------------------------------------------------------------------------------------

def io_rows(path: Path) -> dict[str, list[str]]:
    db = fpgaio.load_db()
    bits, _ = fpgaio.read_bits(str(path))
    return {r[0]: r for r in fpgaio.rows(fpgaio.decode(bits, db), db)}


def check_balls(unit: dict[str, list[str]], table: list[dict], refused: dict) -> list[str]:
    """Every traced ball used the same way, nothing else used but SPI1's balls, and those undriven."""
    way = {"inout": "in/out", "in": "in", "out": "out"}
    want = {r["ball"]: way[r["direction"]] for r in table}
    spi = {b for b, names in refused.items() if names[0] in SPI_CONFIG}
    bad = [f"{b}: traced {d} ({next(r['signal'] for r in table if r['ball'] == b)}), this image "
           f"{unit[b][3] if b in unit else 'unused'}" for b, d in want.items() if b not in unit or unit[b][3] != d]
    bad += [f"{b}: used ({r[3]}) though the traced table has nothing there" for b, r in unit.items()
            if b not in want and b not in spi and r[3] != "unused"]
    bad += [f"{b}: SPI1 ball {refused[b][0]} is {unit[b][3]}" for b in spi
            if b in unit and unit[b][3] not in ("in", "unused")]
    return bad


def check_columns(unit: dict, ref: dict) -> list[str]:
    """fpgaio's other columns (standard, drive, slew, pull, registers, data, notes) against the reference's."""
    names = fpgaio.HEAD
    out = []
    for b in sorted(set(unit) | set(ref), key=fpgaio.ball_order):
        u, r = unit.get(b), ref.get(b)
        if not u or not r:
            out.append(f"{b}: {'only in this image' if u else 'only in the reference'}")
            continue
        out += [f"{b} {names[i]}: reference {r[i]!r}, this image {u[i]!r}" for i in range(3, 11) if u[i] != r[i]]
    return out


def norm(text: str) -> str:
    """Cell places, clock numbers and counts differ between builds of the same logic."""
    text = re.sub(r"x\d+y\d+_\d+\.\d+", "cell", text)
    text = re.sub(r"gclk\d+", "gclk", text)
    return re.sub(r"\b\d+ (cells|regs|neighbours)", r"n \1", text)


def trace_rows(text: str) -> dict[str, str]:
    """trace.py's ball lines ("%-4s %-7s %-10s %s"), normalised."""
    rows = {}
    for line in text.splitlines():
        m = re.match(r"([A-T]\d{1,2}) +(in/out|out) ", line)
        if m:
            rest = line[13:]
            regs, src = ("", rest.strip()) if rest.startswith(" ") else rest.split(" ", 1)
            rows[m[1]] = f"{m[2]} {regs} {norm(src.strip())}"
    return rows


def check_trace(text: str, table: list[dict]) -> list[str]:
    """The bus as trace.py reads it, against the traced table's bus balls."""
    sig = {r["signal"]: r["ball"] for r in table}
    out = []
    m = re.search(r"address, bit 0 first: ([A-T0-9 ]+); strobes, the same in every write: (.*)", text)
    addr = " ".join(sig[f"bus_a[{i}]"] for i in range(8))
    if not m or m[1].strip() != addr:
        out.append(f"address order {m[1] if m else '?'}, traced {addr}")
    if not m or m[2].split() != [f"{sig['bus_ne']}=0", f"{sig['bus_nwe']}=0"]:
        out.append(f"write strobes {m[2] if m else '?'}, traced {sig['bus_ne']} and {sig['bus_nwe']} low")
    m = re.search(r"data balls drive at (\S+) (\S+),", text)
    if not m or [m[1], m[2]] != [f"{sig['bus_ne']}=0", f"{sig['bus_noe']}=0"]:
        out.append(f"read strobes {m.group(1, 2) if m else '?'}, traced {sig['bus_ne']} and {sig['bus_noe']} low")
    m = re.search(r"data as in V6.1.0, bit 0 first: ([A-T0-9 ]+);.* (\d+) don't", text)
    data = " ".join(sig[f"bus_d[{i}]"] for i in range(16))
    if not m or m[1].strip() != data or m[2] != "0":
        out.append("data order not confirmed by the carry chains")
    return out


def run_tool(script: str, image: Path, *extra: str) -> tuple[int, str]:
    p = subprocess.run([sys.executable, str(HERE / "re/fabric" / script), str(image), str(MAP), *extra],
                       capture_output=True, text=True, timeout=1200)
    return p.returncode, p.stdout + p.stderr


def image(a) -> int:
    img, out = Path(a.image), Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    db, table = fpgaio.load_db(), traced()
    unit = io_rows(img)
    print(f"{img}: SHA-256 {sha256(img)}; {sum(r[3] != 'unused' for r in unit.values())} balls used")
    bad = check_balls(unit, table, db["refused"])
    v = say(STOP, "balls or directions differ from the traced table:\n  " + "\n  ".join(bad)) if bad else \
        say(SAME, f"every ball and direction as traced ({len(table)} balls, SPI1 undriven)")
    same = sha256(img) == REF_SHA
    ref = REFERENCE if REFERENCE.exists() and not same else None
    if ref and sha256(ref) != REF_SHA:
        return worst(v, say(STOP, f"{REFERENCE.relative_to(ROOT)} isn't stock's V8 image ({REF_SHA[:8]}...)"))
    if same:
        say(SAME, "this is stock's V8 image byte for byte, the reference itself: settings, sources, numbers and levels")
    elif ref:
        cols = check_columns(unit, io_rows(ref))
        v = worst(v, say(ASK, "I/O settings differ from V8's:\n  " + "\n  ".join(cols)) if cols else
                  say(SAME, "every ball's I/O settings as V8's"))
    else:
        v = worst(v, say(ASK, f"{REFERENCE.relative_to(ROOT)} missing: only balls and directions were compared"))
    if not MAP.exists():
        return worst(v, say(STOP, f"{MAP.relative_to(ROOT)} missing: trace.py can't run"))
    rc, text = run_tool("trace.py", img)
    (out / "unit-trace.txt").write_text(text)
    bus = check_trace(text, table) + ([f"trace.py stopped: {text.strip().splitlines()[-1]}"] if rc else [])
    v = worst(v, say(STOP, "the bus differs:\n  " + "\n  ".join(bus)) if bus else
              say(SAME, "bus: address order, strobes and data order as traced"))
    if ref:
        rc_r, text_r = run_tool("trace.py", ref)
        (out / "reference-trace.txt").write_text(text_r)
        u, r = trace_rows(text), trace_rows(text_r)
        diff = [f"{b}: V8    {r.get(b, '-')}\n      this  {u.get(b, '-')}" for b in sorted(set(u) | set(r),
                key=fpgaio.ball_order) if u.get(b) != r.get(b)]
        v = worst(v, say(ASK, f"{len(diff)} outputs have other sources than V8's:\n  " + "\n  ".join(diff)) if diff
                  else say(SAME, f"all {len(u)} outputs have V8's sources"))
    if a.numbers and not ref and not same:
        v = worst(v, say(STOP, "--numbers needs the reference image (out/pinmap/fpga-V8.bin): the numbers and "
                               "levels checks didn't run"))
    if a.numbers and ref:
        for script in ("stocknums.py", "stockfront.py", "stockgen.py"):
            (rc_u, tu), (_, tr) = run_tool(script, img), run_tool(script, ref)
            (out / f"unit-{script[:-3]}.txt").write_text(tu)
            d = list(difflib.unified_diff(norm(tr).splitlines(), norm(tu).splitlines(), "V8", "this image",
                                          lineterm="", n=0))
            v = worst(v, say(ASK, f"{script}: differs from V8's\n" + "\n".join(d[:60])) if d or rc_u else
                      say(SAME, f"{script}: as V8's"))
    if a.numbers and ref:   # stage 2's pulls are V8's levels: this image must give them
        v = worst(v, levels_check(img, ref, out))
    print(f"outputs in {out} (not for git: they describe Owon's image)")
    return v


def read_lv(p: Path) -> dict[str, tuple[str, str]]:
    """{ball: (level, how)} of a stocklevels.py file."""
    rows = csv.DictReader(line for line in p.read_text().splitlines() if not line.startswith("#"))
    return {r["ball"]: (r["level"], r["how"]) for r in rows}


def levels_check(img: Path, ref: Path, out: Path) -> str:
    """Each ball's level and how it is held, this image against V8 (both made here: nothing copied)."""
    got = {}
    for name, image_ in (("unit", img), ("reference", ref)):
        made = out / f"{name}-levels.csv"
        rc, _ = run_tool("stocklevels.py", image_, "--out", str(made))
        if rc or not made.exists():
            return say(STOP, f"stocklevels.py on the {name} image failed")
        got[name] = read_lv(made)
    u, r = got["unit"], got["reference"]
    d = [f"{b}: V8 {r.get(b, '-')}, this {u.get(b, '-')}" for b in sorted(set(u) | set(r)) if u.get(b) != r.get(b)]
    return (say(STOP, "levels after configuration differ from V8's (the bus image takes V8's as its pulls; T13's way "
                "of driving decides meter_out.v): load nothing of ours; the owner and the build host decide:\n  "
                + "\n  ".join(d)) if d
            else say(SAME, "every ball's level after configuration, and how it is held, as V8's"))


# --- map -----------------------------------------------------------------------------------------------------------

def bus_lines(table: list[dict]) -> dict[str, str]:
    sig = {r["signal"]: r["ball"] for r in table}
    lines = {f"D{i}": sig[f"bus_d[{i}]"] for i in range(16)} | {f"A{16 + i}": sig[f"bus_a[{i}]"] for i in range(8)}
    return lines | {"NE": sig["bus_ne"], "NOE": sig["bus_noe"], "NWE": sig["bus_nwe"]}


def check_map(paths: list[Path], table: list[dict]) -> int:
    want, runs, v = bus_lines(table), [], SAME
    for p in paths:
        with p.open() as f:
            rows = {r["line"]: r for r in csv.DictReader(f)}
        runs.append({k: r["ball"] for k, r in rows.items()})
        bad = [f"{k}: found {rows[k]['ball'] if k in rows else 'nothing'}, traced {b}" for k, b in want.items()
               if k not in rows or rows[k]["ball"] != b]
        notes = [f"{k}: {r['note']}" for k, r in rows.items() if r["note"]]
        v = worst(v, say(STOP, f"{p}: the mapping differs from the trace:\n  " + "\n  ".join(bad)) if bad else
                  say(SAME, f"{p}: all 27 bus lines on the traced balls"))
        if notes:
            v = worst(v, say(ASK, f"{p}: notes\n  " + "\n  ".join(notes)))
    if any(r != runs[0] for r in runs[1:]):
        v = worst(v, say(STOP, "the runs disagree with each other"))
    return v


# --- the scope -----------------------------------------------------------------------------------------------------

class Dry:
    """--dry-run: prints what would be sent, answers as an idle scope on stock's gateware would."""
    def __init__(self):
        self.sent = []

    def write(self, cmd):
        self.sent.append(cmd)
        print(f"  > {cmd}")

    def query(self, cmd):
        self.sent.append(cmd)
        print(f"  ? {cmd}")
        return {"*IDN?": "FreeHDS,HDS25S,dry,dry", ":SYST:GATE:INFO?": "C84015,stock,0,851968,786432,160",
                ":SYST:ERR?": "0,\"No error\"", "OUTP?": "0"}.get(cmd, "<as found>")

    def measure(self, ch, item):
        self.query(f":MEASure:CHANnel{ch}:{item}?")
        return float("nan")

    def counts(self, ch):
        self.query(f"WAV:DATA? (CH{ch})")
        return {}, [0]

    def close(self):
        pass


def connect(a):
    if a.dry_run:
        return Dry()
    import hds25s
    return hds25s.HDS25S(ble=a.ble) if a.ble else hds25s.HDS25S()


def lost() -> tuple:
    """What a link raises that went away or brought no reply; the library only where it is used (it needs .venv)."""
    import hds25s
    return OSError, hds25s.HDS25SError


def open_firmware(s) -> str:
    idn = s.query("*IDN?")
    if not idn.startswith("FreeHDS,"):
        raise SystemExit(f"STOP: {idn!r} is not FreeHDS's main image")
    return idn


def ours(s) -> int | None:
    """None when FreeHDS's gateware runs, else the STOP verdict, printed."""
    open_firmware(s)
    running = s.query(":SYST:GATE:INFO?").split(",")[1]
    ids = [int(s.query(f":DEBug:FPGA? {r}")) for r in (0x00, 0x04, 0x49)]
    if running != "freehds" or ids != [0x4648, 0x4453, 1]:
        return say(STOP, f"refused: gateware {running}, ID0/ID1/READY {[f'{x:04X}' for x in ids]}: "
                         "these registers are ours only under FreeHDS's gateware")
    return None


BUS_CHUNK = 1_000_000   # accesses a :DEBug:FPGA:BUS? (the firmware takes up to 2,000,000, about 0.3 s)


def bus(a, s=None) -> int:
    """The firmware's bus test (:DEBug:FPGA:BUS?, src/fpga_bench.c) at full speed."""
    s = s or connect(a)
    try:
        v = ours(s)
        if v is not None:
            return v
        rd = lambda r: int(s.query(f":DEBug:FPGA? {r}"))  # noqa: E731
        print(f"VERSION {rd(0x05):04X}, BUILD {rd(0x07):04X}{rd(0x06):04X}, STATUS {rd(0x08):04X}")
        total, errors, ms, first, seed = 0, 0, 0, None, a.seed
        while total < a.count:
            n = min(a.count - total, BUS_CHUNK)
            got, wrong, t, at, reg, want, read = (int(x) for x in s.query(f":DEBug:FPGA:BUS? {n},{seed}").split(","))
            if wrong and first is None:
                first = (total + at, reg, want, read)
            total, errors, ms, seed = total + got, errors + wrong, ms + t, seed + 1
        rate = f" ({total * 1000 / ms:,.0f} a second)" if ms else ""
        print(f"{total:,} bus accesses in {ms} ms{rate}; {errors} wrong")
        if first:
            print(f"the first: access {first[0]:,}, register {first[1]:02X} read {first[3]:04X} for {first[2]:04X} "
                  f"(bits {first[2] ^ first[3]:04X})")
        return say(STOP, "the bus loses data") if errors else say(SAME, f"no access in {total:,} failed")
    finally:
        s.close()


def port(a, s=None) -> int:
    """Stage 2's second run: the ADC port read live, our gateware only."""
    s = s or connect(a)
    try:
        v = ours(s)
        return v if v is not None else adc_port(s, lambda r: int(s.query(f":DEBug:FPGA? {r}")))
    finally:
        s.close()


LOOK_S = 20     # stage 3's first run: how long the owner looks at the picture


def stage3(a, *args, **kw) -> int:
    """Stage 3's first run (docs/gateware-bench.md rule 5): stage 2's, with the picture on for a while."""
    return stage2(a, *args, stage=3, **kw)


def stage4(a, *args, **kw) -> int:
    """Stage 4's first run: the IDs, SCRATCH over USB (the bus test refuses an open hardware group) and the codes of
    the moment from both halves of the clocked ADC."""
    return stage2(a, *args, stage=4, **kw)


def scratch(a, s) -> int:
    """Random words written to SCRATCH and read back, the ADC's clocks running."""
    rng, wrong, n = random.Random(a.seed), 0, min(a.live, 50)      # each write takes a line of the scope's log
    try:
        for _ in range(n):
            w = rng.randrange(0xB000)      # below B007, the reload word
            s.write(f":DEBug:FPGA 9,{w}")
            wrong += int(s.query(":DEBug:FPGA? 9")) != w
    finally:
        s.close()
    return say(STOP, f"SCRATCH: {wrong} of {n} words read back wrong") if wrong else \
        say(SAME, f"SCRATCH: {n} words written and read back")


def adc_live(a, s) -> int:
    """Both halves' codes through ADC_LIVE with the clocks on: alive when they change. A still half is clipped only at
    127 or -128; FF or 00 is what the balls read with no ADC driving them (stage 2)."""
    try:
        rd = lambda r: int(s.query(f":DEBug:FPGA? {r}"))  # noqa: E731
        clock, word = rd(0x50), [rd(0x52) for _ in range(a.live)]
    finally:
        s.close()
    if not clock & 1:
        return say(STOP, "the ADC's clocks are off (ADC_CLOCK bit 0): this firmware doesn't open the ADC's group")
    v = SAME
    for name, shift in (("A", 0), ("B", 8)):
        code = [(x >> shift & 255 ^ 128) - 128 for x in word]
        print(f"ADC half {name}: {min(code)} to {max(code)}, mean {mean(code):.1f}, "
              f"{len(set(code))} codes in {len(code)}")
        if len(set(code)) == 1:
            v = worst(v, say(ASK, f"half {name} stands at {code[0]}: clipped, its position line at one end?")
                      if code[0] in (127, -128) else
                      say(STOP, f"half {name} stands at {code[0]}, no clipped code: no clock, or its outputs are off"))
    return v if v != SAME else say(SAME, "both halves of the ADC give changing codes")


def stage2(a, open_=None, reload_=None, sleep=time.sleep, now=time.monotonic, stage=2) -> int:
    """A stage's first run of our image: waits for the scope, its IDs, the bus test, the ADC port (stage 2) or the
    picture for LOOK_S (stage 3), then golden again, whatever happened."""
    version = {2: 0x8001, 3: 1, 4: 1}[stage]
    open_, reload_ = open_ or (lambda: connect(a)), reload_ or golden
    print("waiting for the scope: switch it on now", flush=True)
    running, end = None, now() + 90
    while running is None:
        try:
            running = runs(open_)
        except (*lost(), IndexError, SystemExit) as e:     # the loader, half a reply, or one read as the identity
            if now() > end:
                return say(STOP, f"no scope on USB after 90 s ({e}): switch it off")
            sleep(0.3)
    start = now()
    if running == "stock":
        return say(STOP, "stock's gateware runs, not ours: nothing was tested (golden, or the primary slot is stock's)")
    v = STOP
    try:
        with contextlib.closing(open_()) as s:
            ids = {n: int(s.query(f":DEBug:FPGA? {r}"))
                   for n, r in (("ID0", 0), ("ID1", 4), ("VERSION", 5), ("READY", 0x49), ("STATUS", 8))}
        print(", ".join(f"{k} {x:04X}" for k, x in ids.items()))
        good = [*ids.values()][:4] == [0x4648, 0x4453, version, 1] and ids["STATUS"] & 1
        v = say(SAME, f"stage {stage}'s image answers, its PLL locked") if good else \
            say(STOP, f"not stage {stage}'s image: ID0 4648, ID1 4453, VERSION {version:04X}, READY 1, STATUS bit 0 "
                      "expected")
        if good:
            v = scratch(a, open_()) if stage == 4 else bus(a, open_())
            if stage == 2:
                v = worst(v, port(a, open_()))
            elif stage == 4:
                v = worst(v, adc_live(a, open_()))
            else:
                print(f"LOOK AT THE SCREEN for {LOOK_S} s: a still picture in the right colours?", flush=True)
                sleep(LOOK_S)
    except (*lost(), ValueError, IndexError, SystemExit, KeyboardInterrupt) as e:
        v = say(STOP, f"the run broke off: {e or type(e).__name__}")
    finally:
        back = reload_(a, open_, sleep, now)
        print(f"our image ran {now() - start:.0f} s after USB came up")
    if back != "stock":
        return say(STOP, f"golden did not come back (running: {back}). SWITCH THE SCOPE OFF, then on, "
                         "and gateware.py restore")
    return worst(v, say(SAME, "stock's gateware runs again"))


def runs(open_) -> str:
    """Which gateware runs, over a link closed again whatever happens (the library locks the scope while it is open)."""
    with contextlib.closing(open_()) as s:
        open_firmware(s)
        return s.query(":SYST:GATE:INFO?").split(",")[1]


def golden(a, open_, sleep, now) -> str:
    """The FPGA loads stock's golden copy; what runs afterwards. The firmware starts over, so the link may break. Asked
    again for as long as ours still answers: one lost link must not leave it running."""
    end, got = now() + 30, "nothing answers"
    while now() < end:
        try:
            with contextlib.closing(open_()) as s:
                s.write(":SYST:GATE:REL GOLD")
        except lost():
            pass
        for _ in range(8):          # it is back within about 5 s; until then nothing answers
            sleep(1.0)
            try:
                got = runs(open_)
            except (*lost(), IndexError, SystemExit):
                continue
            if got == "stock":
                return got
            break
    return got


def adc_port(s, rd) -> int:
    """ADC_LIVE (52): the port's own count (ADC_DATA bit 1; the MXT2088 has no test pattern), then the balls raw."""
    was = rd(0x51)
    try:
        s.write(f":DEBug:FPGA 81,{was | 2}")
        count = [rd(0x52) for _ in range(6)]
        s.write(f":DEBug:FPGA 81,{was & ~2}")
        raw = [rd(0x52) for _ in range(3)]
    finally:
        s.write(f":DEBug:FPGA 81,{was}")
    print("ADC port, raw (A, B): " + ", ".join(f"{x & 255:02X} {x >> 8:02X}" for x in raw) +
          " (stage 2's image runs no ADC clock: whatever the ADC holds)")
    moving = all((b - a) & 0xFFFF for a, b in zip(count, count[1:]))
    return say(SAME, "the ADC port's count moves through ADC_LIVE") if moving else \
        say(STOP, "the ADC port's count stands still: " + " ".join(f"{x:04X}" for x in count))


# --- relay (stage 5) -----------------------------------------------------------------------------------------------

RELAY_KEYS = ("TIM:SCAL", "TIM:OFFS", "TRIG:EDGE:SOUR", "TRIG:EDGE:SLOP", "TRIG:EDGE:LEV", "TRIG:SWE")


def relay(a, s=None, sleep=time.sleep) -> int:
    """One attenuator relay, under either gateware: the 1 kHz square through a 10X probe reads the same at 200 mV/div
    (relay off), 500 (on) and 200 again. Two range changes in all, so the owner counts two clicks. --now only reads."""
    s = s or connect(a)
    ch = a.ch
    try:
        open_firmware(s)
        print(f"gateware {s.query(':SYST:GATE:INFO?').split(',')[1]}, CH{ch}")
        here = float(s.query(f"CHAN{ch}:SCAL?")) / float(s.query(f"CHAN{ch}:PROB?"))
        if not a.now and here > 0.201:
            return say(STOP, f"CH{ch} is at {here:g} V/div (probe 1x): set 200 mV/div first, or the start clicks too")
        keys_ = [*RELAY_KEYS] + [f"CHAN{ch}:{k}" for k in ("DISP", "PROB", "SCAL", "OFFS", "COUP")]
        with s.kept(*keys_):
            for c in ("SYST:MODE SCOP", f"CHAN{ch}:DISP 1", "RUN", "TIM:SCAL 0.0002", "TIM:OFFS 0",
                      f"TRIG:EDGE:SOUR CHAN{ch}", "TRIG:EDGE:SLOP POS", "TRIG:SWE AUTO"):
                s.write(c)
            if a.now:
                sleep(1.0)
                print(f"CH{ch} at {here:g} V/div: amplitude {s.measure(ch, 'VAMP'):.4g} V, "
                      f"pk-pk {s.measure(ch, 'PKPK'):.4g} V")
                return SAME
            for c in ("PROB 1", "SCAL 0.2", "OFFS 0", "COUP DC"):
                s.write(f"CHAN{ch}:{c}")
            s.write("TRIG:EDGE:LEV 0.15")
            got = []
            for v in (0.2, 0.5, 0.2):
                if got:
                    print(f"to {v:g} V/div now: listen for one click", flush=True)
                s.write(f"CHAN{ch}:SCAL {v:g}")
                sleep(5.0)
                got.append(s.measure(ch, "VAMP"))
                print(f"CH{ch} {v:g} V/div: amplitude {got[-1]:.4g} V")
            err = s.query(":SYST:ERR?")
            if not err.startswith("0"):
                return say(STOP, f"the scope refused a setting, so nothing is judged: {err}")
    finally:
        s.close()
    if not 0.2 <= got[0] <= 0.5:
        return say(STOP, "no square of about 0.33 V at 200 mV/div: the probe at 10X on the compensation output?")
    # Wide: ours reads noise peaks too, 16 counts of signal at 500 mV/div; a relay left behind is off by about ten
    if not (0.5 * got[0] < got[1] < 2 * got[0] and near(got[2], got[0], 0.15 * got[0])):
        return say(STOP, "the amplitude changes with the range: the relay didn't follow, or not back")
    return say(SAME, "the same amplitude in both ranges and back; the owner's two clicks complete it")


# --- genoff (stage 7) ----------------------------------------------------------------------------------------------

LOOP = OUT / "loopback.json"    # genoff saw its sine on CH1: when, and 56's code with the output off (for after7 shut)
LOOP_S = 1800
FEATURES = 3                    # FEATURES (0F) of the image "After stage 7" is for: GEN_ZERO, RESET_KEY
GEN_NOMINAL = 0x1B0B            # GEN_ZERO from configuration on (FH_GEN_ZERO)


def fpga(s, r: int) -> int:
    return int(s.query(f":DEBug:FPGA? {r}"))


def genoff(a, s=None, sleep=time.sleep) -> int:
    """Gen Out on CH1: the level with the output off, a 2 Vpp sine, off again. Off must be about 0 V: near +3.5 V the
    generator's off state isn't stock's (56 not at its 0 V code)."""
    s = s or connect(a)
    v, off, zero = SAME, [], None
    LOOP.unlink(missing_ok=True)
    try:
        open_firmware(s)
        if not a.any_off and ours(s) is not None:
            return STOP
        print(f"gateware {s.query(':SYST:GATE:INFO?').split(',')[1]}")
        with s.kept(*keys(True), "OUTP"):
            gen_set(s)
            for on in (False, True, False):
                s.write(f"OUTP {'ON' if on else 'OFF'}")
                sleep(2.0)
                aver, pk = (median(lambda: s.measure(1, x)) for x in ("AVER", "PKPK"))
                print(f"output {'on ' if on else 'off'}: mean {aver:+.3f} V, pk-pk {pk:.3f} V")
                if on:
                    f = median(lambda: s.measure(1, "FREQ"))
                    print(f"            {f:.5g} Hz")
                    if not (1.6 <= pk <= 2.5 and near(f, 1000, 5)):
                        v = worst(v, say(STOP, "no 2 Vpp sine of 1 kHz on CH1: Gen Out connected, the probe at 1X?"))
                else:
                    off.append((aver, pk))
                    zero = None if a.any_off else fpga(s, 0x56)
                    if zero is not None and fpga(s, 0x0F) & 1 and fpga(s, 0x57) != zero:
                        v = worst(v, say(STOP, f"GEN_ZERO is {fpga(s, 0x57):04X}, 56 at 0 V {zero:04X}: the image "
                                               "didn't take this unit's code"))
                    if abs(aver) > 1 and not a.any_off:
                        return say(STOP, f"Gen Out stands at {aver:+.1f} V with the output off: its off state failed")
            err = s.query(":SYST:ERR?")
            if not err.startswith("0"):
                v = worst(v, say(STOP, f"the scope refused a setting: {err}"))
    finally:
        s.close()
    if v == SAME and zero is not None:
        LOOP.parent.mkdir(parents=True, exist_ok=True)
        LOOP.write_text(json.dumps({"time": time.time(), "zero": zero}))
    if v == SAME and not all(abs(m) <= 0.25 and p <= 0.3 for m, p in off):
        v = say(ASK, "off isn't quiet at 0 V within 0.25 V")
    return v if v != SAME else say(SAME, "off is 0 V, on plays the sine, and off is 0 V again")


# --- after7 (after stage 7: Gen Out while shut, self calibration, the fault recovery) --------------------------------

RECOVERED = re.compile(r"ok,(\d+)$")


def trims(s) -> dict:
    """The trims as stored for the gateware that runs: each range's zero CH1, zero CH2, 5A and B3, then D0."""
    ranges = [[int(x) for x in r.split(",")[:3]] for r in s.query(":SYSTem:TRIM:RESults?").split(";")]
    for r, row in enumerate(ranges):
        row.append(int(s.query(f":DEBug:ILV? {r}").split(",")[0]))
    return {"ranges": ranges, "D0": int(s.query(":DEBug:ILV:D0?"))}


def gen_set(s) -> None:
    for c in ("SYST:MODE SCOP", "RUN", "OUTP OFF", "OUTP:LOAD INF", "SOUR:FUNC SIN", "SOUR:FREQ 1000", "SOUR:VOLT 2",
              "SOUR:VOLT:OFFS 0", "CHAN1:DISP 1", "CHAN1:PROB 1", "CHAN1:SCAL 1", "CHAN1:OFFS 0", "CHAN1:COUP DC",
              "TIM:SCAL 0.0002", "TIM:OFFS 0", "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:SLOP POS", "TRIG:EDGE:LEV 0",
              "TRIG:SWE AUTO"):
        s.write(c)


def trims_stock(a, s, sleep) -> int:
    """Under stock's gateware: its trims to a file the first time, then compared with it."""
    if s.query(":SYST:GATE:INFO?").split(",")[1] == "freehds":
        return say(STOP, "our gateware runs: this step is for stock's")
    now, path = trims(s), Path(a.file)
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(now))
        return say(SAME, f"stock's trims noted in {path}")
    return say(SAME, "stock's trims are as they were") if json.loads(path.read_text()) == now else \
        say(STOP, f"stock's trims changed: {path} has {json.loads(path.read_text())}, now {now}")


def shut_level(a, s, sleep) -> int:
    """Gen Out on CH1 with the generator's group shut: a build without it (BENCH_GROUPS=0x0E). An open input reads 0 V
    too, so genoff must have seen its sine through the same connection just before."""
    try:
        seen = json.loads(LOOP.read_text())
    except (OSError, ValueError):
        seen = {"time": 0}
    if not 0 <= time.time() - seen["time"] <= LOOP_S:
        return say(STOP, "nothing shows that Gen Out is on CH1: genoff with the release build first, the probe then left alone")
    if fpga(s, 0x0D) & 0x10:
        return say(STOP, "the generator's group is open: this needs the BENCH_GROUPS=0x0E build")
    want = GEN_NOMINAL if a.nominal else seen["zero"]
    got = fpga(s, 0x56), fpga(s, 0x57)
    if got != (want, want):
        return say(STOP, f"56 and 57 read {got[0]:04X} and {got[1]:04X}, not {want:04X}, "
                         f"{'the nominal code' if a.nominal else 'the code the release build gave'}")
    with s.kept(*keys(True), "OUTP"):
        gen_set(s)
        sleep(2.0)
        aver = median(lambda: s.measure(1, "AVER"))
        print(f"Gen Out, its group shut: {aver:+.3f} V at {want:04X}, {'nominal' if a.nominal else "this unit's own"}")
        if abs(aver) > 1:
            return say(STOP, "not 0 V: the shut state failed")
        if abs(aver) > 0.1:
            return say(ASK, "over 0.1 V from 0")
    return say(SAME, "Gen Out stands at 0 V with its group shut")


def calibrate(a, s, sleep) -> int:
    """One step of self calibration under our gateware, its trims shown and judged."""
    s.write("SYST:CAL:ZERO HARD" if a.what == "zero" else ":SYSTem:TRIM:RUN IMAGe")
    for _ in range(300):
        sleep(1.0)
        _, state, result = s.query("SYST:CAL:STAT?").split(",")[:3]
        if state == "IDLE":
            break
    print(s.query(":SYSTem:TRIM:MESSage?"))
    if state != "IDLE" or result != "COMPLETE":
        return say(STOP, f"the {a.what} step ended {state}, {result}")
    v = SAME
    for r, row in enumerate(s.query(":SYSTem:TRIM:RESults?").split(";")):
        f = [int(x) for x in row.split(",")]
        print(f"{VDIV[r]:5g} V/div: zero {f[0]:5d} {f[1]:5d}, gain of half B {f[2]:3d}, image {f[7] / 10:.1f} -> "
              f"{f[8] / 10:.1f} dB, flags {f[9]}")
        if a.what == "image" and f[9] & 2 and (f[9] & 8 or f[8] > -500):
            v = ASK
    return say(v, "a range is at its trim's limit or its image stays above -50 dB" if v else "every range found its trim")


def fault(a, s, sleep) -> int:
    """Our reset, then the lock, with a sine playing: the firmware sets all up again, the output off."""
    def recovered() -> int | None:
        m = RECOVERED.match(s.query(":DEBug:GATEware:FAULt?"))
        return int(m[1]) if m else None

    if recovered():
        sleep(61.0)         # recoveries within a minute count as one row, and the firmware gives up after three
    regs = (0x0D, 0x12, 0x50, 0x53, 0x57, 0x60, 0x61, 0x62, 0x63, 0x64, 0x65)
    with s.kept(*keys(True), "OUTP"):
        gen_set(s)
        for kind in ("RESet", "LOCK"):
            n = recovered()
            if n is None:
                return say(STOP, f"the recovery is not ready: {s.query(':DEBug:GATEware:FAULt?')}")
            s.write("OUTP ON")
            sleep(2.0)
            was, pk = [fpga(s, r) for r in regs], median(lambda: s.measure(1, "PKPK"))
            s.write(f":DEBug:GATEware:FAULt {kind}")
            sleep(3.0)
            now, after = [fpga(s, r) for r in regs], s.query(":DEBug:GATEware:FAULt?")
            off, aver = s.query("OUTP?"), median(lambda: s.measure(1, "AVER"))
            print(f"{kind}: {after}, output {off}, mean {aver:+.3f} V, the sine was {pk:.2f} Vpp")
            if after != f"ok,{n + 1}" or off != "0":
                return say(STOP, "not recovered, or the output came back by itself")
            if now != was:
                return say(STOP, "registers differ: " + ", ".join(
                    f"{r:02X} {x:04X} -> {y:04X}" for r, x, y in zip(regs, was, now) if x != y))
            if abs(aver) > 0.25 or not 1.6 <= pk <= 2.5:
                return say(STOP, "no 2 Vpp sine before, or not 0 V after: Gen Out on CH1, the probe at 1X?")
            s.write("OUTP ON")
            sleep(2.0)
            again = median(lambda: s.measure(1, "PKPK"))
            s.write("OUTP OFF")
            if not near(again, pk, 0.05 * pk):
                return say(STOP, f"the sine after it reads {again:.2f} Vpp")
        err = s.query(":SYST:ERR?")
        if not err.startswith("0"):
            return say(STOP, f"the scope refused a setting: {err}")
    print("OWNER: one look at the scope now: the picture stands still, its colours right, the grid and the trace there")
    return say(SAME, "recovered twice, the output off at 0 V, then the same sine; the owner's look completes it")


def after7(a, s=None, sleep=time.sleep) -> int:
    s = s or connect(a)
    try:
        open_firmware(s)
        if a.what == "trims":
            return trims_stock(a, s, sleep)
        v = ours(s)
        if v is None and fpga(s, 0x0F) & FEATURES != FEATURES:
            v = say(STOP, f"FEATURES reads {fpga(s, 0x0F):04X}: an older image than these checks are for")
        return v if v is not None else \
            {"shut": shut_level, "zero": calibrate, "image": calibrate, "fault": fault}[a.what](a, s, sleep)
    finally:
        s.close()


# --- trgout (session 3: trigger out, before anything else may hang on Gen Out) --------------------------------------

TRG_LOW = -0.3          # V: below this, or so far over the level chosen, a logic input may be harmed (the usual
TRG_OVER = 0.3          # absolute maximum is 0.3 V past its supplies): the output goes off and the run ends
TRG_DIP = 0.1           # V past the noise seen with the output off: the ramp is too fast for 56's filter
TRG_TAU = 0.2           # s, RAMP_TAU_MS in src/gen.c: the slowest filter behind 56 that its ramp holds for
TRG_LEAD = 0.125        # RAMP_LEAD there: how far the idle may stand above 0 V on the way, in parts of the level
TRG_UP, TRG_DOWN = 4.0, 1.2     # s, the ramps' longest: 1.6 until the generator's offset has gone, then 1.9; 0.7
TRG_LEVELS = (1.8, 2.5, 3.3)
# The terminal (bench, 2026-12-20): the board inverts E4 and lets the terminal go high late and slowly (about 1.35 us after
# E4 falls, then 1.5 us to 63 % into a 1X probe). Its falling edge is the sharp one: NEG pulses come at once, W + that long
TRG_RELEASE = 3e-6      # s: the most a low pulse may outlast its width, or a high one come late
TRG_KEYS = [f"CHAN{c}:{x}" for c in (1, 2) for x in ("DISP", "PROB", "SCAL", "OFFS", "COUP", "BWL")] + \
    ["TIM:SCAL", "TIM:OFFS", "TRIG:MODE", "TRIG:EDGE:SOUR", "TRIG:EDGE:SLOP", "TRIG:EDGE:LEV", "TRIG:COUP", "TRIG:HOLD",
     "TRIG:SWE", "ACQ:MODE", "ACQ:TYPE", "ACQ:MDEP", "ACQ:ROLL", "WAV:SOUR", "WAV:POIN", "WAV:STAR", "WAV:STOP",
     "SOUR:FUNC", "SOUR:FREQ", "SOUR:VOLT", "SOUR:VOLT:OFFS", "OUTP:LOAD", "OUTP"]


class Over(Exception):
    """Gen Out or the terminal outside what a logic input stands."""


def crossings(t: list[float], v: list[float], level: float, rising: bool) -> list[float]:
    """Every crossing of LEVEL, interpolated."""
    out = []
    for k in range(1, len(v)):
        a, b = v[k - 1] - level, v[k] - level
        if a < 0 <= b if rising else a >= 0 > b:
            out.append(t[k - 1] + a / (a - b) * (t[k] - t[k - 1]))
    return out


def cross(t: list[float], v: list[float], level: float, rising: bool, after: float) -> float | None:
    """The first crossing of LEVEL past the time AFTER, interpolated."""
    for k in range(1, len(v)):
        a, b = v[k - 1] - level, v[k] - level
        if t[k] >= after and (a < 0 <= b if rising else a >= 0 > b):
            return t[k - 1] + a / (a - b) * (t[k] - t[k - 1])
    return None


class TrigOut:
    def __init__(self, s, sleep):
        self.s, self.sleep, self.v = s, sleep, SAME
        self.quiet = (0.0, 0.0)     # the extremes with the output off: CH1's own noise and error

    def set(self, *cmds):
        for c in cmds:
            self.s.write(c)

    def judge(self, ok: bool, text: str, bad=STOP) -> bool:
        print(f"{'ok  ' if ok else '?   ' if bad == ASK else 'FAIL'} {text}")
        self.v = worst(self.v, SAME if ok else bad)
        return ok

    def record(self, ch: int):
        pre, raw = self.s.record(ch)
        return ([pre["xorig"] + k * pre["xinc"] for k in range(len(raw))],
                [(float(x) - pre["yorg"] - pre["yref"]) * pre["yinc"] for x in raw])

    def within(self, what: str, low: float, high: float, level: float):
        if low < TRG_LOW or high > level + TRG_OVER:
            self.set("OUTP OFF")
            raise Over(f"{what}: {low:+.2f} to {high:+.2f} V, the level chosen {level:g} V")

    # Rolling needs no trigger, so no pulse comes, and peak detect keeps the extremes of every 8 ns sample
    def rolling(self, *cmds, wait=0.1) -> tuple[float, list[float], list[float]]:
        """CH1 over the COMMANDS and WAIT seconds after them, 16 divisions: (seconds a pair, lowest, highest)."""
        scale = next(x for x in (0.05, 0.1, 0.2, 0.5) if 16 * x >= wait + 0.5)
        self.set("ACQ:TYPE PEAK", "ACQ:ROLL FORC", f"TIM:SCAL {scale:g}", "TRIG:SWE AUTO", "RUN")
        self.sleep(16 * scale - wait + 0.2)     # a whole record at the end
        self.set(*cmds)
        self.s.query("OUTP?")       # the commands are taken; a ramp goes on by itself
        self.sleep(wait)
        self.set("STOP")
        self.sleep(0.2)
        t, v = self.record(1)
        n = len(v) // 2
        pairs = [v[2 * k:2 * k + 2] for k in range(n)]
        return (t[-1] - t[0]) / n, [min(p) for p in pairs], [max(p) for p in pairs]

    def ramp(self, on: bool, level: float, inverted: bool):
        _, lo, hi = self.rolling(f"OUTP {'ON' if on else 'OFF'}", wait=TRG_UP if on else TRG_DOWN)
        what = f"{level:g} V{', inverted' if inverted else ''}, {'coming on' if on else 'going off'}"
        self.within(what, min(lo), max(hi), level)
        if self.s.query("OUTP?") != str(int(on)):
            return self.judge(False, f"{what}: the output didn't follow")
        dip = self.quiet[0] - min(lo)
        self.judge(dip <= TRG_DIP,
                   f"{what}: {min(lo):+.2f} V at the lowest, {min(self.quiet[0], 0):+.2f} with it off", ASK)
        if not inverted:
            up, most = max(hi) - self.quiet[1], level * TRG_LEAD
            self.judge(up <= most + TRG_DIP, f"  the idle goes up to {max(hi):+.2f} V, {most:.2f} expected at most", ASK)

    def filter(self) -> bool:
        """How fast 56 acts, by a step of the generator's own offset: the ramps hold for a first-order TRG_TAU."""
        self.set("SOUR:FUNC SIN", "SOUR:FREQ 1000", "SOUR:VOLT 0.02", "SOUR:VOLT:OFFS 0", "OUTP ON")
        self.sleep(1.5)
        dt, lo, hi = self.rolling("SOUR:VOLT:OFFS 1", wait=1.0)
        self.set("OUTP OFF", "SOUR:VOLT:OFFS 0")
        v = [(a + b) / 2 for a, b in zip(lo, hi)]
        n = max(1, len(v) // 50)
        a, b = mean(v[:n]), mean(v[-n:])
        if not 0.5 < b - a < 1.5:
            return self.judge(False, f"GEN_OFFSET's filter: an offset of 1 V moved CH1 by {b - a:+.2f} V")
        at = [next(k for k, x in enumerate(v) if x - a > f * (b - a)) for f in (0.1, 0.9)]
        tau, over = (at[1] - at[0]) * dt / math.log(9), (max(v) - b) / (b - a)
        self.judge(over <= 0.1, f"GEN_OFFSET's filter overshoots by {100 * over:.0f} %", ASK)
        return self.judge(tau <= TRG_TAU / 2, f"GEN_OFFSET's filter: {1e3 * tau:.1f} ms, the ramps hold for up to "
                                              f"{1e3 * TRG_TAU:.0f} (RAMP_TAU_MS in src/gen.c)")

    def forced(self, ch=1):
        """A record of a forced trigger: one pulse, whatever the output does."""
        n = fpga(self.s, 0x19)
        self.set("TRIG:FORC")
        for _ in range(20):
            self.sleep(0.05)
            if fpga(self.s, 0x19) != n:
                return self.record(ch)
        return None

    def shape(self, t, v, high: float, inverted: bool):
        """The first pulse from 0.5 us before t = 0 on: its start, width, 10 to 90 % time, the idle and the top."""
        a = cross(t, v, high / 2, not inverted, -0.5e-6)
        if a is None:
            return None
        # its end only once it got 3/4 there: noise on the terminal's slow rise crosses the middle more than once
        there = next((k for k, x in zip(t, v) if k > a and (x < 0.25 * high if inverted else x > 0.75 * high)), None)
        b = there is not None and cross(t, v, high / 2, inverted, there)
        if not b:
            return None
        idle = middle([x for k, x in zip(t, v) if k < a - 0.3e-6] or [v[0]])
        body = [x for k, x in zip(t, v) if a + 0.3 * (b - a) < k < b - 0.1 * (b - a)]
        top = middle(body) if body else max(v, key=lambda x: abs(x - idle))
        # 10 % as last passed before the middle (the terminal's rise starts microseconds before it), 90 % after that
        lo = [x for x in crossings(t, v, idle + 0.1 * (top - idle), not inverted) if x <= a]
        hi = lo and cross(t, v, idle + 0.9 * (top - idle), not inverted, lo[-1])
        return a, b - a, (hi - lo[-1] if hi else float("nan")), idle, top

    def pulse(self, level: float, inverted: bool) -> bool:
        what, width = f"{level:g} V{', inverted' if inverted else ''}", 5e-6
        self.set("ACQ:TYPE NORM", "ACQ:ROLL ON", "TIM:SCAL 2e-6", "TRIG:EDGE:SOUR CHAN1",
                 f"TRIG:EDGE:LEV {level / 2:g}", "TRIG:SWE NORM", "RUN")
        self.sleep(0.3)
        got = self.forced()
        p = got and self.shape(*got, level, inverted)
        if not p:
            return self.judge(False, f"{what}: no pulse on CH1 for a forced trigger. Gen Out on CH1, the probe at 1X?")
        at, wide, edge, idle, top = p
        self.within(what, min(idle, top), max(idle, top), level)
        low, high = (top, idle) if inverted else (idle, top)
        self.judge(abs(high - level) <= 0.1 + 0.05 * level and abs(low) <= 0.1 + 0.05 * level,
                   f"{what}: a pulse from {idle:+.2f} to {top:+.2f} V, 10 to 90 % in {1e9 * edge:.0f} ns, "
                   f"{1e9 * at:.0f} ns after the force", ASK)
        self.judge(abs(wide / width - 1) <= 0.03, f"  {1e6 * wide:.3f} us wide, {1e6 * width:g} asked")
        v = got[1]
        self.judge(min(v) >= TRG_LOW and max(v) <= level + TRG_OVER,
                   f"  its edges reach {min(v):+.2f} and {max(v):+.2f} V (with a 1X probe's own ringing)", ASK)
        return True

    def refused(self, what: str, cmd: str):
        self.set(cmd)
        e = self.s.query(":SYST:ERR?")
        self.judge(e.startswith("-221"), f"refused, {what}: {cmd} -> {e}")

    def gen_out(self) -> bool:
        if not self.filter():
            return False
        for level in TRG_LEVELS:
            for inverted in (False, True):
                self.set(f"TRIG:OUTP:LEV {level:g}", f"TRIG:OUTP:POL {'NEG' if inverted else 'POS'}",
                         "TRIG:OUTP:WIDT 5e-6", "TRIG:OUTP GEN")
                e = self.s.query(":SYST:ERR?")
                if not e.startswith("0") or self.s.query("OUTP?") != "0":
                    return self.judge(False, f"choosing Gen Out at {level:g} V: {e}, output {self.s.query('OUTP?')}")
                self.ramp(True, level, inverted)
                if not self.pulse(level, inverted):
                    return False
                if level == TRG_LEVELS[0] and not inverted:
                    self.refused("the pulse on", "TRIG:OUTP:LEV 3.3")
                    self.refused("the pulse on", "TRIG:OUTP:POL NEG")
                self.ramp(False, level, inverted)
                self.off(f"{level:g} V, off")
                self.set("TRIG:OUTP OFF")
        self.set("TRIG:OUTP:POL POS", "TRIG:OUTP GEN")
        self.refused("Gen Out lent to the pulse", "TRIG:EDGE:SOUR WGEN")
        self.set("TRIG:OUTP OFF", "TRIG:EDGE:SOUR WGEN")
        self.refused("the generator as the source", "TRIG:OUTP GEN")
        self.set("TRIG:EDGE:SOUR CHAN1", "SOUR:FUNC SIN", "SOUR:FREQ 1000", "SOUR:VOLT 1", "SOUR:VOLT:OFFS 1",
                 "OUTP ON")
        self.refused("the generator on", "TRIG:OUTP GEN")
        self.set("OUTP OFF")
        return True

    def off(self, what: str) -> float:
        _, lo, hi = self.rolling("OUTP OFF")
        level = mean([(a + b) / 2 for a, b in zip(lo, hi)])
        self.within(what, min(lo), max(hi), 0.3)
        self.judge(abs(level) <= 0.25, f"{what}: {level:+.3f} V, {min(lo):+.2f} to {max(hi):+.2f}")
        self.quiet = (min(lo), max(hi))
        return level

    def square(self) -> tuple[float, float]:
        """CH2's frequency and pk-pk, as the terminal's 1 kHz should read."""
        self.set("TRIG:EDGE:SOUR CHAN2", "TRIG:EDGE:LEV 1.5", "TRIG:SWE AUTO", "ACQ:TYPE NORM", "ACQ:ROLL ON",
                 "TIM:SCAL 5e-4", "RUN")
        self.sleep(1.0)
        return median(lambda: self.s.measure(2, "FREQ")), median(lambda: self.s.measure(2, "PKPK"))

    def triggered(self, ch: int):
        """A new record of a trigger on the other channel; None, said, when none comes in a second."""
        n = fpga(self.s, 0x19)
        for _ in range(20):
            self.sleep(0.05)
            if fpga(self.s, 0x19) != n:
                return self.record(ch)
        print(f"     no new record in 1 s (RECORDS {n}, ACQ_STATUS {fpga(self.s, 0x1A):04X}, the scope "
              f"{self.s.query('TRIG:STAT?')}, sweep {self.s.query('TRIG:SWE?')})")
        if hasattr(self.s, "query_raw"):    # whether the firmware stopped, paused or never restarted the capture
            lines = self.s.query_raw(":DEBug:LOG?").decode("utf-8", "replace").strip().splitlines()
            print("\n".join(f"     log: {x}" for x in lines[-12:]))
        return None

    def missed(self, name: str, got, level: float):
        """A record without the pulse looked for: where its highs are, and the record kept for reading."""
        t, v = got
        hi = [k for k, x in zip(t, v) if x > level / 2]
        print(f"     {name}: {len(v)} values, {1e6 * t[0]:+.2f} to {1e6 * t[-1]:+.2f} us, {min(v):+.2f} to {max(v):+.2f} V; "
              + (f"above {level / 2:g} V from {1e6 * hi[0]:+.3f} to {1e6 * hi[-1]:+.3f} us ({len(hi)} values)" if hi
                 else f"never above {level / 2:g} V"))
        OUT.mkdir(parents=True, exist_ok=True)
        f = OUT / f"trgout-{re.sub(r'[^a-z]+', '-', name.lower()).strip('-')}.csv"
        with open(f, "w", newline="") as h:
            csv.writer(h).writerows([("s", "V"), *zip(t, v)])
        print(f"     kept in {f}")

    def delay(self, name: str, ch: int, level: float, inverted=False):
        """From a crossing on the other channel, t = 0, to the pulse on CH."""
        at = []
        for _ in range(5):
            got = self.triggered(ch)
            p = got and self.shape(*got, level, inverted)
            if not p:
                if got:
                    self.missed(name, got, level)
                return self.judge(False, f"{name}: no pulse after the other channel's edge")
            at.append(1e9 * p[0])
        self.judge(max(at) - min(at) <= 20, f"{name}: the pulse comes {middle(at):.0f} ns after the crossing, "
                                            f"{min(at):.0f} to {max(at):.0f} (about 140 designed)", ASK)

    def terminal(self):
        f, pk = self.square()
        if not (near(f, 1000, 5) and pk > 2.5):
            return self.judge(False, f"CH2 reads {f:.5g} Hz, {pk:.2f} Vpp, not the terminal's 1 kHz: its probe at 1X "
                                     "on the compensation terminal? Nothing of the terminal, nor the delays, was checked", ASK)
        print(f"     the terminal before: {f:.5g} Hz, {pk:.2f} Vpp")
        # Its 1 kHz triggers, so Gen Out's pulse shows with a signal it has no part in
        self.set("TRIG:OUTP:LEV 3.3", "TRIG:OUTP:POL POS", "TRIG:OUTP:WIDT 1e-6", "TRIG:OUTP GEN", "OUTP ON",
                 "TIM:SCAL 1e-6", "TRIG:SWE NORM")
        self.sleep(TRG_UP)
        self.delay("Gen Out", 1, 3.3)
        self.set("OUTP OFF", "TRIG:OUTP COMP", "TRIG:OUTP:SIGN TRIG", "SOUR:FUNC PULS", "SOUR:PULS:DCYC 50",
                 "SOUR:FREQ 1000", "SOUR:VOLT 2", "SOUR:VOLT:OFFS 1", "OUTP ON", "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:LEV 1")
        self.sleep(TRG_DOWN + 0.5)      # the generator follows once the pulse is down
        self.set("TRIG:OUTP:POL NEG")   # the terminal's sharp edge
        self.sleep(0.2)
        self.delay("the terminal (its falling edge)", 2, 3.3, inverted=True)
        width = 10e-6                   # a high pulse shows only past the terminal's release, and settles
        self.set(f"TRIG:OUTP:WIDT {width:g}")
        for inverted in (False, True):
            self.set(f"TRIG:OUTP:POL {'NEG' if inverted else 'POS'}")
            self.sleep(0.2)
            got = self.triggered(2)
            p = got and self.shape(*got, 3.3, inverted)
            name = f"the terminal's pulse{', inverted' if inverted else ''}"
            if not p:
                if got:
                    self.missed(name, got, 3.3)
                self.judge(False, f"{name}: none")
                continue
            at, wide, edge, idle, top = p
            low, high = (top, idle) if inverted else (idle, top)
            self.judge(abs(high - 3.3) <= 0.3 and abs(low) <= 0.3, f"{name}: {idle:+.2f} to {top:+.2f} V, from "
                                                                      f"{1e6 * at:.2f} us, 10 to 90 % in {1e9 * edge:.0f} ns")
            if inverted:                # at once, longer by the release
                ok = -0.05e-6 <= wide - width <= TRG_RELEASE
                text = f"{1e6 * wide:.3f} us wide of {1e6 * width:g}: {1e6 * (wide - width):.2f} us more"
            else:                       # late by the release, gone at the width
                ok = at <= TRG_RELEASE and abs(at + wide - width) <= 0.5e-6
                text = f"rises {1e6 * at:.2f} us late, falls at {1e6 * (at + wide):.2f} us of {1e6 * width:g}"
            self.judge(ok, f"  {text} (the terminal's release)", ASK)
        self.set("TRIG:OUTP:POL NEG")   # a short high pulse never shows: each low one at least the release long
        for width in (1e-7, 2.4e-8, 8e-9):
            self.set(f"TRIG:OUTP:WIDT {width:g}")
            self.sleep(0.2)
            got = self.triggered(2)
            low = min((x for k, x in zip(*got) if -0.1e-6 < k < 1e-6), default=float("nan")) if got else float("nan")
            p = got and self.shape(*got, 3.3, True)
            print(f"     a low pulse of {1e9 * width:g} ns reaches {low:+.2f} V"
                  + (f", {1e6 * p[1]:.2f} us wide at half" if p else ""))
        self.set("TRIG:OUTP:POL POS", "TRIG:OUTP:WIDT 1e-6")
        # Auto: once the terminal no longer follows, Normal would keep the last record and its reading (session 4)
        self.set("TRIG:OUTP:SIGN WAVE", "SOUR:FUNC SIN", "TRIG:EDGE:SOUR CHAN2", "TRIG:EDGE:LEV 1.5", "TRIG:SWE AUTO")
        for f in (1e3, 1e5, 1e6, 5e6, 1e7):
            self.set(f"SOUR:FREQ {f:g}", f"TIM:SCAL {max(0.5 / f, 5e-8):g}")
            self.sleep(0.6)
            got, pk = median(lambda: self.s.measure(2, "FREQ")), median(lambda: self.s.measure(2, "PKPK"))
            text = f"the generator's cycle at {f:g} Hz: {got:.5g} Hz, {pk:.2f} Vpp"
            if f <= 1e5:
                self.judge(near(got, f, 0.005 * f) and pk > 2.5, text)
            else:
                print(f"     {text}")       # how far the terminal follows: to note, nothing is promised
        self.set("OUTP OFF", "TRIG:OUTP OFF")
        f, pk = self.square()
        self.judge(near(f, 1000, 5) and pk > 2.5, f"the terminal's 1 kHz is back: {f:.5g} Hz, {pk:.2f} Vpp")


def trgout(a, s=None, sleep=time.sleep) -> int:
    """Trigger out, our own CH1 on Gen Out and CH2 on the compensation terminal, both 1X.

    The scope can't wait for an edge of an output that gives a pulse only for its own triggers, so:
      - the idle, coming on and going off, is watched rolling (no trigger, so no pulse), in peak detect (no spike
        missed);
      - each pulse comes from a forced trigger, which needs no signal;
      - the delays need an edge from elsewhere: the terminal's 1 kHz for Gen Out, the generator for the terminal.
    Not to be seen this way: 50 ohm; edges faster than a 1X probe; what the output does when the scope itself goes:
    power off, the loader's hand-over, a reload, our reset and the lock (that needs another scope)."""
    s = s or connect(a)
    try:
        bad = ours(s)
        if bad is not None:
            return bad
        if not fpga(s, 0x0F) & 0x100:
            return say(STOP, "this image has no trigger out (FEATURES bit 8)")
        s.write("TRIG:OUTP OFF")
        was = {k: s.query(f"TRIG:OUTP:{k}?") for k in ("WIDT", "LEV", "POL", "SIGN")}
        run = TrigOut(s, sleep)
        with s.kept(*TRG_KEYS):
            try:
                run.set("OUTP OFF", "ACQ:MODE RTIM", "ACQ:MDEP 8000", "TIM:OFFS 0", "TRIG:MODE EDGE", "TRIG:COUP DC",
                        "TRIG:HOLD 0", "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:SLOP POS", "WAV:STAR 1", "WAV:STOP 8000",
                        "OUTP:LOAD INF",
                        *(f"CHAN{c}:{x}" for c in (1, 2)
                          for x in ("DISP 1", "PROB 1", "COUP DC", "BWL OFF", "SCAL 0.5", "OFFS -1.5")))
                e = s.query(":SYST:ERR?")
                if not e.startswith("0"):
                    return say(STOP, f"the scope refused a setting: {e}")
                run.set("CHAN2:DISP 0")     # CH1 alone while Gen Out is judged
                run.off("Gen Out before")
                if run.gen_out():
                    run.set("CHAN2:DISP 1")
                    run.terminal()
                e = s.query(":SYST:ERR?")
                run.judge(e.startswith("0"), f"no error left: {e}")
            except Over as e:
                return say(STOP, f"output off. {e}. **OWNER:** the probe off Gen Out")
            finally:
                # the output first: these ramp it down themselves; kept() needs CH2 on for a trigger on it
                run.set("OUTP OFF", "TRIG:OUTP OFF")
                sleep(TRG_DOWN)     # until then level and polarity are refused
                run.set(*(f"TRIG:OUTP:{k} {x}" for k, x in was.items()), "CHAN2:DISP 1",
                        "TRIG:EDGE:SOUR CHAN1")
    finally:
        s.close()
    return say(run.v, {SAME: "trigger out on both outputs, inside its limits, and everything back",
                       ASK: "inside the limits; the lines marked ? above", STOP: "the lines marked FAIL above"}[run.v])


# --- adc (stage 4) -------------------------------------------------------------------------------------------------

WAV_LO, WAV_HI = -120, 119   # WAV:DATA? carries counts in this range: the ends are clipped samples
VRT = (100, 101, 102, 103)   # VRT_TRIM_A, _B, VRT_OFFSET, VRT_CLIP: set to identity, so records hold the ADC's codes
VRT_IDENTITY = (1024, 1024, 0, 0x8080)
ADC_KEYS = [f"CHAN{c}:{x}" for c in (1, 2) for x in ("DISP", "PROB", "SCAL", "OFFS", "COUP")] + \
    ["TIM:SCAL", "TIM:OFFS", "TRIG:SWE", ":ACQuire:TYPE", "TRIG:EDGE:SOUR",
     "TRIG:EDGE:SLOP", "TRIG:EDGE:LEV", "ACQ:MDEP"]


def mean(x) -> float:
    return sum(x) / len(x)


def middle(x) -> float:
    v = sorted(x)
    return float(v[len(v) // 2])


def histogram(x) -> dict[int, int]:
    h: dict[int, int] = {}
    for v in x:
        h[v] = h.get(v, 0) + 1
    return h


def near_pow2(d: float) -> str:
    """ ' (near 2^n)' when a jump is about a power of two: a bit out of place."""
    if abs(d) < 1.5:
        return ""
    n = round(math.log2(abs(d)))
    return f" (near 2^{n})" if abs(abs(d) - 2 ** n) <= max(1.0, 0.2 * 2 ** n) else ""


def code_step(pos: int, x: list[int]) -> dict:
    """One position's record: its mean, spread, histogram, and the samples far from the rest (a bit gone wrong)."""
    inside = [v for v in x if WAV_LO < v < WAV_HI]
    mid = middle(inside) if inside else 0.0
    mad = middle([abs(v - mid) for v in inside]) if inside else 0.0
    far = max(8.0, 6 * 1.4826 * mad)
    return {"pos": pos, "mean": mean(x), "n": len(x), "hist": histogram(x),
            "outliers": [v - mid for v in inside if abs(v - mid) > far]}


def analyse_codes(steps: list[dict], step_counts: float) -> tuple[int, list[str]]:
    """Every code between the lowest and highest unclipped mean seen, means in order, no jump, no stray sample."""
    use = [s for s in steps if WAV_LO + 4 < s["mean"] < WAV_HI - 4]
    if len(use) < 10:
        return STOP, [f"only {len(use)} positions gave unclipped records: the position didn't move the trace"]
    sign = 1 if use[-1]["mean"] > use[0]["mean"] else -1
    lines, v = [], SAME
    seen = {c for s in steps for c in s["hist"]}
    lo, hi = min(s["mean"] for s in use), max(s["mean"] for s in use)
    want = range(max(WAV_LO + 1, math.ceil(lo)), min(WAV_HI - 1, math.floor(hi)) + 1)
    missing = [c for c in want if c not in seen]
    lines.append(f"codes {want.start} to {want.stop - 1} wanted, {len(want) - len(missing)} seen")
    if missing:
        v = worst(v, STOP)
        lines.append(f"missing codes: {missing[:24]}" + (" ..." if len(missing) > 24 else ""))
    big = max(3.0, 4 * abs(step_counts))
    back, jumps = [], []
    for a, b in zip(use, use[1:]):
        d = sign * (b["mean"] - a["mean"])
        if d < -0.5:
            back.append(f"{a['pos']} to {b['pos']}: {d:+.2f}{near_pow2(d)}")
        elif d > big:
            jumps.append(f"{a['pos']} to {b['pos']}: {d:+.2f}{near_pow2(d)}")
    if back:
        v = worst(v, STOP)
        lines.append("means falling back: " + "; ".join(back[:8]))
    if jumps:
        v = worst(v, STOP)
        lines.append(f"jumps over {big:.1f} counts: " + "; ".join(jumps[:8]))
    stray = [(s["pos"], d) for s in steps for d in s["outliers"]]
    if stray:
        v = worst(v, STOP)
        lines.append(f"{len(stray)} samples far from their record's middle: " +
                     ", ".join(f"{p}: {d:+.0f}{near_pow2(d)}" for p, d in stray[:8]))
    if lo > -100 or hi < 100:
        v = worst(v, ASK)
        lines.append(f"the means reached only {lo:+.1f} to {hi:+.1f} counts")
    lines.append(f"{len(steps)} positions, means {use[0]['mean']:+.1f} to {use[-1]['mean']:+.1f}, "
                 f"{abs(step_counts):.2f} counts a step")
    return v, lines


def square_levels(x: list[int]) -> tuple[float, float, float] | None:
    """The square's low and high level and how far a sample may stray from them; None without two levels."""
    s = sorted(x)
    p5, p95 = s[len(s) * 5 // 100], s[len(s) * 95 // 100]
    if p95 - p5 < 20:
        return None
    mid, quarter = (p5 + p95) / 2, (p95 - p5) / 4
    low, high = middle([v for v in x if v < mid]), middle([v for v in x if v >= mid])
    spread = [abs(v - low) for v in x if abs(v - low) < quarter] + [abs(v - high) for v in x if abs(v - high) < quarter]
    return low, high, max(4.0, 5 * 1.4826 * middle(spread))


def glitches(x: list[int], guard: int = 8) -> list[int] | None:
    """Samples off both levels that are not on an edge (from the last sample on the old level to the first on the
    new, plus guard samples each side, and the record's ends up to a level): where a late or early bit shows. None when
    the record has no square."""
    lv = square_levels(x)
    if lv is None:
        return None
    low, high, tol = lv
    level = [0 if abs(v - low) <= tol else 1 if abs(v - high) <= tol else None for v in x]
    masked = [False] * len(x)
    last, at = None, -1
    for i, lvl in enumerate(level):
        if lvl is None:
            continue
        if last is not None and lvl != last:
            for j in range(max(0, at + 1 - guard), min(len(x), i + guard)):
                masked[j] = True
        last, at = lvl, i
    on = [i for i, lvl in enumerate(level) if lvl is not None]
    for j in list(range(0, on[0] + guard)) + list(range(on[-1] + 1 - guard, len(x))):
        masked[min(j, len(x) - 1)] = True
    return [i for i, lvl in enumerate(level) if lvl is None and not masked[i]]


def circular_run(clean: list[bool]) -> tuple[int, int]:
    """(start, length) of the longest run of True on the circle of phases; (0, 0) for none."""
    n = len(clean)
    if all(clean):
        return 0, n
    best, start = (0, 0), None
    for i in range(2 * n):
        if clean[i % n]:
            start = i if start is None else start
            if i - start + 1 > best[1] and i - start + 1 <= n:
                best = (start % n, i - start + 1)
        else:
            start = None
    return best


def choose(table: dict, chans: list[int]) -> tuple[tuple[int, int], int, int] | None:
    """The edges (A, B) and the clean window (start, length) common to the channels in use; the widest wins."""
    best = None
    for ea in (0, 1):
        for eb in (0, 1):
            if (1 not in chans and ea) or (2 not in chans and eb):
                continue   # an unused half keeps the rising edge
            edge = {1: ea, 2: eb}
            clean = [all(table[ch][edge[ch]][p] == 0 for ch in chans) for p in range(64)]
            start, length = circular_run(clean)
            if length and (best is None or length > best[2]):
                best = ((ea, eb), start, length)
    return best


def window_points(start: int, length: int) -> list[int]:
    """The middle of the window, then halfway to each end: two records a phase can miss a rare stray at the very ends
    (2026-12-19). A full circle: three phases a third apart."""
    if length >= 64:
        return [0, 21, 42]
    mid = start + length // 2
    pts = [mid % 64, (mid - length // 4) % 64, (mid + length // 4) % 64]
    return list(dict.fromkeys(pts))


class Bench:
    """The scope set up for stage 4 and given back: settings, VRT, and every :DEBug:ADC hold."""

    def __init__(self, s, a, chans):
        self.s, self.a, self.chans = s, a, chans

    def __enter__(self):
        s = self.s
        self.was = {k: s.query(k + "?") for k in ADC_KEYS}
        self.vrt = [int(s.query(f":DEBug:FPGA? {r}")) for r in VRT]
        for c in ("SYST:MODE SCOP", "RUN", "TRIG:SWE AUTO", "CHAN1:DISP 1", "CHAN2:DISP 1", f"TIM:SCAL {self.a.tb:g}",
                  "TIM:OFFS 0", "ACQ:MDEP 8000",  # --guard counts samples at the timebase's own rate
                  ":ACQuire:TYPE NORM"):      # averages would hide a stray sample
            if c == "TRIG:SWE AUTO":  # running, ACQ:MDEP? tells the next record's length, not a shown one's
                self.was["ACQ:MDEP"] = s.query("ACQ:MDEP?")
            s.write(c)
        for ch in (1, 2):
            for c in ("PROB 1", f"SCAL {self.a.vdiv:g}", "OFFS 0", "COUP DC"):
                s.write(f"CHAN{ch}:{c}")
        for r, v in zip(VRT, VRT_IDENTITY):
            s.write(f":DEBug:FPGA {r},{v}")
        return self

    def __exit__(self, *exc):
        s = self.s
        s.write(":DEBug:ADC:END")
        for r, v in zip(VRT, self.vrt):
            s.write(f":DEBug:FPGA {r},{v}")
        whole = memdepth.depth_back(self.was)
        for c in whole:
            s.write(c)
        for k, v in sorted(self.was.items(), key=lambda kv: ":PROB" not in kv[0]):   # probes before their scales
            if not (whole and k == "ACQ:MDEP"):
                s.write(f"{k} {v}")

    def record(self, ch: int) -> list[int]:
        return [int(v) for v in self.s.counts(ch)[1]]


def adc(a, s=None, sleep=time.sleep) -> int:
    s = s or connect(a)
    rec = {"tool": f"gw_bench adc {a.what}", "when": datetime.datetime.now().isoformat(timespec="seconds"),
           "note": a.note, "channels": a.ch}
    try:
        v = ours(s)
        if v is not None:
            return v
        rec["idn"] = s.query("*IDN?").split(",")[3]
        with Bench(s, a, a.ch) as b:
            v = {"codes": adc_codes, "phase": adc_phase, "order": adc_order}[a.what](s, a, b, rec, sleep)
        err = s.query(":SYST:ERR?")
        if not err.startswith("0"):
            v = worst(v, say(STOP, f"the scope reported {err}"))
    finally:
        s.close()
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    Path(a.out).write_text(json.dumps(rec, indent=1) + "\n")
    print(f"saved {a.out}")
    return v


def adc_codes(s, a, b, rec, sleep) -> int:
    """FE_POS stepped across the ADC's range, inputs open: a record a step (docs/gateware-bench.md stage 4)."""
    v = SAME
    if a.phase is not None:
        s.write(f":DEBug:ADC:EDGE {a.edge[0]},{a.edge[1]}")
        if not set_phase(s, a.phase, sleep) or not held(s, "EDGE", a.edge):
            return say(STOP, f"phase {a.phase}: the hold didn't stand")
        rec["phase"], rec["edge"] = a.phase, a.edge
    for ch in a.ch:
        own = int(s.query(f":DEBug:ADC:POS? {ch}").split(",")[1])

        def at(p: int) -> list[int]:
            s.write(f":DEBug:ADC:POS {ch},{p}")
            sleep(a.settle)
            return b.record(ch)
        base, d = mean(at(own)), 16
        while True:   # the slope, from a step that moves the mean by 20 counts or reaches the end of the range
            p = min(30000, own + d) if own + d <= 30000 else max(0, own - d)
            m = mean(at(p))
            if abs(m - base) >= 20 or abs(m) > 100 or d >= 16384:
                break
            d *= 2
        k = (m - base) / (p - own) if p != own else 0.0
        if abs(k) < 1e-4:
            v = worst(v, say(STOP, f"CH{ch}: the position moves the trace {k:.2g} counts a step"))
            continue
        ends = sorted(round(own + (t - base) / k) for t in (WAV_LO - 2, WAV_HI + 2))
        lo, hi = max(0, ends[0]), min(30000, ends[1])
        step = max(1, round(a.per_step / abs(k)))
        print(f"CH{ch}: {k:+.3f} counts a step of FE_POS; {lo} to {hi} by {step} (the scope's {own})")
        steps = []
        for i, p in enumerate(range(lo, hi + 1, step)):
            steps.append(code_step(p, at(p)))
            if i % 50 == 0:
                print(f"  {p}: mean {steps[-1]['mean']:+.1f}")
        s.write(f":DEBug:ADC:POS {ch},{own}")      # the phase's hold stays for the next channel
        verdict, lines = analyse_codes(steps, k * step)
        for line in lines:
            print(f"CH{ch}: {line}")
        rec[f"ch{ch}"] = {"slope": k, "step": step, "steps": [{"pos": x["pos"], "mean": round(x["mean"], 3),
                          "hist": x["hist"], "outliers": x["outliers"]} for x in steps], "lines": lines}
        v = worst(v, say(verdict, f"CH{ch}: " + ("codes, order and steps as they should be" if verdict == SAME
                                                 else "see above")))
    return v


def held(s, what: str, want: list[int]) -> bool:
    """The hold still stands: the scope hasn't taken it back."""
    got = [int(x) for x in s.query(f":DEBug:ADC:{what}?").split(",")]
    return got[:len(want)] == want and got[-1] == 1


def set_phase(s, p: int, sleep) -> bool:
    s.write(f":DEBug:ADC:PHAS {p}")
    for _ in range(20):
        got = [int(x) for x in s.query(":DEBug:ADC:PHAS?").split(",")]
        if got == [p, 0, 1]:
            return True
        sleep(0.01)
    return False


def centre(s, a, b, ch: int, sleep) -> bool:
    """FE_POS held where the square's low level lies between codes -1 and 0, so its noise changes every bit."""
    def low(p: int) -> tuple[float, bool]:
        s.write(f":DEBug:ADC:POS {ch},{p}")
        sleep(a.settle)
        b.record(ch)
        x = b.record(ch)
        lv = square_levels(x)
        if lv is None:
            return float("nan"), False
        near = [v for v in x if abs(v - lv[0]) <= lv[2]]
        return mean(near), min(x.count(-1), x.count(0)) >= len(x) // 200
    p = int(s.query(f":DEBug:ADC:POS? {ch}").split(",")[1])
    at, ok = low(p)
    d = 64 if p <= 15000 else -64
    k = (low(p + d)[0] - at) / d
    if not abs(k) > 1e-3:       # nan too
        return False
    for _ in range(6):
        p = min(30000, max(0, round(p - (at + 0.5) / k)))
        at, ok = low(p)
        if ok:
            print(f"CH{ch}: FE_POS held at {p}, the low level at {at:+.1f}")
            return True
    return False


def adc_phase(s, a, b, rec, sleep) -> int:
    """ADC_PHASE 0-63 with each edge on the probe compensation square, then the long count in the window. A wrong
    moment shows where many bits change at once, so the square's low level must sit at 0 to -1 (all eight)."""
    for ch in a.ch:
        x = b.record(ch)
        lv = square_levels(x)
        if lv is None:
            return say(STOP, f"CH{ch}: no square in the record: the probe on the compensation output?")
        near0 = [sum(v == c for v in x) / len(x) for c in (-1, 0)]
        print(f"CH{ch}: levels {lv[0]:.0f} and {lv[1]:.0f}; codes -1 and 0 in {near0[0]:.0%} and {near0[1]:.0%}")
        if min(near0) < 0.005:
            if not centre(s, a, b, ch, sleep):
                return say(STOP, f"CH{ch}: the low level can't be put between codes -1 and 0: the phase isn't judged")
    if a.phase is not None:
        return adc_long(s, a, b, rec, sleep, a.edge, [a.phase])
    table = {ch: {0: [0] * 64, 1: [0] * 64} for ch in a.ch}
    for e in (0, 1):
        s.write(f":DEBug:ADC:EDGE {e},{e}")
        for p in range(64):
            if not set_phase(s, p, sleep) or not held(s, "EDGE", [e, e]):
                return say(STOP, f"phase {p}, edge {e}: the hold didn't stand (the scope took it back?)")
            sleep(a.settle)
            for ch in a.ch:          # the first record may have begun before the change: not counted
                b.record(ch)
            for _ in range(a.records):
                for ch in a.ch:
                    g = glitches(b.record(ch), a.guard)
                    if g is None:
                        return say(STOP, f"CH{ch}: no square in the record: the probe on the compensation output?")
                    table[ch][e][p] += len(g)
        print(f"edge {'falling' if e else 'rising'}: " + "; ".join(
            f"CH{ch} " + "".join("." if n == 0 else "x" for n in table[ch][e]) for ch in a.ch))
    rec["sweep"] = {str(ch): {str(e): table[ch][e] for e in (0, 1)} for ch in a.ch}
    pick = choose(table, a.ch)
    if pick is None:
        return say(STOP, "no phase is clean with any edge. If every phase is alike on both edges it is the signal, not "
                         "the clock: trim the 10X probe, or judge less of each edge's tail with --guard")
    (ea, eb), start, length = pick
    pts = window_points(start, length)
    print(f"clean window: phases {start} to {(start + length - 1) % 64} ({length} of 64), edges A "
          f"{'falling' if ea else 'rising'}, B {'falling' if eb else 'rising'}; long count at {pts}")
    rec["window"] = {"edges": [ea, eb], "start": start, "length": length, "points": pts}
    v = adc_long(s, a, b, rec, sleep, [ea, eb], pts)
    if v != SAME:
        return v
    if length >= 64:
        return say(ASK, "no phase showed a stray sample: the sweep didn't see the ADC's change, so it picks no phase")
    if length < a.min_window:
        return say(ASK, f"the clean window is {length} of 64 phases, under {a.min_window}")
    return say(SAME, f"the clean window is {length} of 64 phases")


def adc_long(s, a, b, rec, sleep, edge: list[int], pts: list[int]) -> int:
    """The long count: no sample off the square's levels at each of these phases."""
    s.write(f":DEBug:ADC:EDGE {edge[0]},{edge[1]}")
    long = {}
    for p in pts:
        if not set_phase(s, p, sleep) or not held(s, "EDGE", edge):
            return say(STOP, f"phase {p}: the hold didn't stand")
        sleep(a.settle)
        for ch in a.ch:
            b.record(ch)
        n, bad, last = 0, {ch: 0 for ch in a.ch}, time.monotonic()
        while n < a.long:
            for ch in a.ch:
                x = b.record(ch)
                g = glitches(x, a.guard)
                bad[ch] += len(x) if g is None else len(g)
            n += len(x)
            if time.monotonic() - last > 15:   # a query also keeps the holds from their idle end (60 s)
                last = time.monotonic()
                if not held(s, "PHAS", [p]) or not held(s, "EDGE", edge):
                    return say(STOP, f"phase {p}: the hold didn't stand")
                print(f"  phase {p}: {n:,} samples a channel, {sum(bad.values())} off")
        long[str(p)] = {"samples": n, "off": bad}
        print(f"phase {p}: {n:,} samples a channel, off the levels: " + ", ".join(f"CH{c} {k}" for c, k in bad.items()))
    rec["long"] = long
    if any(k for r in long.values() for k in r["off"].values()):
        return say(STOP, "samples off the levels in the long count")
    return say(SAME, f"no sample off the levels in {a.long:,} at each of {pts}")


def crossing(lane: list[int], rising: bool) -> float | None:
    """Where a half's samples first pass the middle of their two levels, in clocks; None without the edge."""
    lv = square_levels(lane)
    if lv is None:
        return None
    mid = (lv[0] + lv[1]) / 2
    for i, (x, y) in enumerate(zip(lane, lane[1:])):
        if (x < mid <= y) if rising else (x >= mid > y):
            return i + (mid - x) / (y - x)
    return None


def adc_order(s, a, b, rec, sleep) -> int:
    """CH1 alone, interleaved, at the firmware's own phase and edges: both halves must show CH1's square (G3's route),
    and half B's sample of a word must come half a clock after half A's, not before it."""
    for c in ("CHAN2:DISP 0", "TIM:SCAL 0.000001", "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:LEV 0.15"):
        s.write(c)
    clock = int(s.query(":DEBug:FPGA? 80"))
    print(f"ADC_CLOCK {clock:02X}")
    if not clock & 2:
        return say(STOP, "the scope doesn't interleave: CH2 off and 1 us/div not taken?")
    if clock & 0x30 != 0x20:
        return say(STOP, "G3 isn't high: this image or firmware doesn't route CH1 to both halves")
    v, rec["order"] = SAME, {}
    for slope in ("POS", "NEG"):
        s.write(f"TRIG:EDGE:SLOP {slope}")
        sleep(a.settle)
        b.record(1)
        lag, flat, stray, tail = [], 0, 0, 0
        for _ in range(a.edges):
            x = b.record(1)
            lanes = x[0::2], x[1::2]
            at = [crossing(lane, slope == "POS") for lane in lanes]
            for lane, edge in zip(lanes, at):
                off = glitches(lane, a.guard) or []
                # A probe's tail is small and soon after the edge; a mistimed sample falls anywhere, mostly far off
                lv = square_levels(lane) if off and edge is not None else None
                soft = [k for k in off if lv and 0 < k - edge < 400 and
                        min(abs(lane[k] - lv[0]), abs(lane[k] - lv[1])) < 0.15 * (lv[1] - lv[0])]
                tail += len(soft)
                stray -= len(soft)
                stray += len(off)
            if at[0] is not None and at[1] is None:
                flat += 1
            elif None not in at:
                lag.append(at[1] - at[0])
        if flat > a.edges // 4:
            return say(STOP, f"half B stays flat in {flat} of {a.edges} records where half A has the edge: it doesn't "
                             "listen to CH1")
        if len(lag) < max(1, a.edges // 4):
            return say(STOP, f"only {len(lag)} of {a.edges} records have an edge: the probe on CH1 and the "
                             "compensation output?")
        # b half a clock after a passes the level half a clock earlier in its own count
        late = -mean(lag)
        rec["order"][slope] = {"b_after_a_clocks": round(late, 3), "edges": len(lag), "stray": stray, "tail": tail}
        print(f"{slope}: half B samples {late * 8:+.1f} ns after half A ({len(lag)} edges), {stray} strays"
              + (f", {tail} in the edges' tails (the probe's trim)" if tail else ""))
        if stray:
            v = worst(v, say(STOP, "samples off the levels: the phase or edges don't suit interleaving"))
        if abs(late + 0.5) < 0.25:
            v = worst(v, say(STOP, "the halves are swapped: half A's sample must come a clock later (ADC_CLOCK bit 6)"))
        elif abs(late - 0.5) >= 0.25:
            v = worst(v, say(ASK, "neither 4 ns after nor 4 ns before"))
    return v if v != SAME else say(SAME, "both halves see CH1, half B 4 ns after half A")


def keys(gen: bool) -> list[str]:
    k = [f"CHAN{c}:{x}" for c in (1, 2) for x in ("DISP", "PROB", "SCAL", "OFFS", "COUP")]
    k += ["TIM:SCAL", "TIM:OFFS", "TRIG:EDGE:SOUR", "TRIG:EDGE:SLOP", "TRIG:EDGE:LEV", "TRIG:SWE"]
    return k + (["SOUR:FUNC", "SOUR:FREQ", "SOUR:VOLT", "SOUR:VOLT:OFFS", "OUTP:LOAD"] if gen else [])


def median(f, n=3) -> float:
    v = sorted(f() for _ in range(n))
    return float("nan") if any(math.isnan(x) for x in v) else v[n // 2]


def read_ch(s, ch: int) -> dict:
    out = {k: median(lambda: s.measure(ch, item)) for k, item in
           (("aver", "AVER"), ("pkpk", "PKPK"), ("freq", "FREQ"), ("max", "MAX"), ("min", "MIN"))}
    c = s.counts(ch)[1]
    peak = int(max(abs(int(x)) for x in c)) if len(c) else 0
    return out | {"peak_counts": peak, "clipped": peak >= CLIP}


def trigger_on(s, ch: int, level: float, sleep, wait: float) -> bool:
    """The trigger on the channel measured, at mid-signal (owner, 2026-12-19: every measurement): True once it holds."""
    s.write(f"TRIG:EDGE:SOUR CHAN{ch}")
    s.write(f"TRIG:EDGE:LEV {level:.4g}")
    sleep(wait)
    return sum(s.query("TRIG:STAT?") == "TD" for _ in range(5)) >= 3


def sweep(a, s=None, sleep=time.sleep) -> int:
    s = s or connect(a)
    settle = 0 if a.dry_run else a.settle
    rec = {"tool": "gw_bench sweep", "when": datetime.datetime.now().isoformat(timespec="seconds"), "note": a.note}
    try:
        rec["idn"] = open_firmware(s).split(",")[3]   # the version only: the serial stays out of the record
        rec["gateware"] = s.query(":SYST:GATE:INFO?").split(",")[1]
        if s.query("OUTP?") not in ("0", "OFF"):
            return say(STOP, "the generator's output is on: switch it off first (OUTP OFF)")
        was = {k: s.query(k + "?") for k in keys(a.gen or a.gen_only)}
        try:
            for c in ("SYST:MODE SCOP", "RUN", "TIM:SCAL 0.0002", "TIM:OFFS 0", "TRIG:SWE AUTO", "TRIG:EDGE:SOUR CHAN1",
                      "TRIG:EDGE:SLOP POS", "TRIG:EDGE:LEV 0", "CHAN1:DISP 1", "CHAN2:DISP 1", f"CHAN1:PROB {a.probe}",
                      f"CHAN2:PROB {a.probe}"):
                s.write(c)
            rec["probe"], rec["ranges"] = a.probe, []
            for v in [] if a.gen_only else VDIV:   # couplings inside a range: the attenuator moves only twice a channel
                vd = v * a.probe
                for ch in (1, 2):
                    s.write(f"CHAN{ch}:SCAL {vd:g}")
                    s.write(f"CHAN{ch}:OFFS 0")
                for coup in COUPLINGS:
                    for ch in (1, 2):
                        s.write(f"CHAN{ch}:COUP {coup}")
                    sleep(settle)
                    for ch in (1, 2):
                        hi, lo = s.measure(ch, "MAX"), s.measure(ch, "MIN")
                        # under a division it is noise, which has no level to trigger on
                        trig = trigger_on(s, ch, (hi + lo) / 2, sleep, settle) if hi - lo > vd else None
                        r = {"ch": ch, "vdiv": vd, "coupling": coup, "trig": trig} | read_ch(s, ch)
                        rec["ranges"].append(r)
                        print(f"CH{ch} {vd:g} V/div {coup:3}: mean {r['aver']:+.4g} V, pk-pk {r['pkpk']:.4g} V, "
                              f"{r['freq']:.5g} Hz" + (" (clipped)" if r["clipped"] else "")
                              + (" (no trigger)" if trig is False else ""))
            if a.gen or a.gen_only:
                rec["gen"] = gen_sweep(s, settle, sleep)
        finally:
            if a.gen or a.gen_only:
                s.write("OUTP OFF")
            for k, v in sorted(was.items(), key=lambda kv: ":PROB" not in kv[0]):   # probes before their scales
                s.write(f"{k} {v}")
        err = s.query(":SYST:ERR?")
        if not err.startswith("0"):
            return say(STOP, f"the scope refused a setting: {err}")
    finally:
        s.close()
    if not a.dry_run:
        Path(a.out).parent.mkdir(parents=True, exist_ok=True)
        Path(a.out).write_text(json.dumps(rec, indent=1) + "\n")
        print(f"saved {a.out}")
    return SAME


def gen_sweep(s, settle, sleep) -> list[dict]:
    """The generator on the loopback (Gen Out to CH1, no terminator), read by CH1."""
    for c in ("OUTP:LOAD INF", "CHAN2:DISP 0", "CHAN1:COUP DC", "CHAN1:SCAL 0.5", "CHAN1:OFFS 0"):
        s.write(c)
    rows = []
    for i, (shape, f, amp, offs) in enumerate(GEN_CASES):
        for c in (f"SOUR:FUNC {shape}", f"SOUR:FREQ {f:g}", f"SOUR:VOLT {amp:g}", f"SOUR:VOLT:OFFS {offs:g}",
                  f"TIM:SCAL {0.25 / f:g}", f"TRIG:EDGE:LEV {offs:g}"):
            s.write(c)
        if not i:
            s.write("OUTP ON")
        sleep(settle)
        # the same source and level as ever, at the signal's middle: older files compare
        r = {"shape": shape, "freq_set": f, "amp_set": amp, "offs_set": offs,
             "trig": trigger_on(s, 1, offs, sleep, 0)} | {
            k: median(lambda: s.measure(1, item)) for k, item in (("pkpk", "PKPK"), ("aver", "AVER"), ("freq", "FREQ"),
                                                                  ("vamp", "VAMP"))}
        rows.append(r)
        print(f"gen {shape} {f:g} Hz {amp:g} Vpp {offs:+g} V: pk-pk {r['pkpk']:.4g} V, mean {r['aver']:+.4g} V, "
              f"{r['freq']:.6g} Hz" + ("" if r["trig"] else " (no trigger)"))
    return rows


# --- compare -------------------------------------------------------------------------------------------------------

def near(a: float, b: float, tol: float) -> bool:
    if math.isnan(a) or math.isnan(b):
        return math.isnan(a) and math.isnan(b)
    return abs(a - b) <= tol


def compare(a) -> int:
    base, new = (json.loads(Path(p).read_text()) for p in (a.base, a.new))
    print(f"base: {base['when']} gateware {base['gateware']} ({base.get('note', '')}); "
          f"new: {new['when']} gateware {new['gateware']} ({new.get('note', '')})")
    bad, skipped = [], 0
    nr = {(r["ch"], r["vdiv"], r["coupling"]): r for r in new.get("ranges", [])}
    for r in base.get("ranges", []) if new.get("ranges") else []:     # a --gen-only run has none
        k = (r["ch"], r["vdiv"], r["coupling"])
        n = nr.get(k)
        if n is None:
            bad.append(f"CH{k[0]} {k[1]:g} V/div {k[2]}: not in the new run")
            continue
        if r["clipped"] or n["clipped"] or False in (r.get("trig"), n.get("trig")):
            skipped += 1
            continue
        div = a.tol_div * r["vdiv"]
        checks = [("mean", "aver", div), ("pk-pk", "pkpk", max(div, a.tol_pct / 100 * abs(r["pkpk"])))]
        if not math.isnan(r["pkpk"]) and r["pkpk"] > 2 * r["vdiv"]:   # a signal, not noise: its frequency counts
            checks.append(("frequency", "freq", a.tol_freq / 100 * abs(r["freq"])))
        bad += [f"CH{k[0]} {k[1]:g} V/div {k[2]} {name}: {r[key]:.4g} then {n[key]:.4g}" for name, key, tol in checks
                if not near(r[key], n[key], tol)]
    ng = {(g["shape"], g["freq_set"], g["amp_set"], g["offs_set"]): g for g in new.get("gen", [])}
    for g in base.get("gen", []):
        k = (g["shape"], g["freq_set"], g["amp_set"], g["offs_set"])
        n = ng.get(k)
        if n is None:
            bad.append(f"gen {k}: not in the new run")
            continue
        if n.get("trig") is False:
            bad.append(f"gen {k}: the scope didn't trigger on it")
            continue
        # 0.05 V is 2.5 counts at 0.5 V/div: ours counts noise peaks in pk-pk
        checks = [("pk-pk", "pkpk", max(0.05, a.tol_pct / 100 * abs(g["pkpk"]))),
                  ("mean", "aver", 0.05 + a.tol_pct / 100 * abs(g["aver"])),
                  ("frequency", "freq", a.tol_freq / 100 * abs(g["freq"]))]
        bad += [f"gen {k[0]} {k[1]:g} Hz {k[2]:g} Vpp {k[3]:+g} V {name}: {g[key]:.4g} then {n[key]:.4g}"
                for name, key, tol in checks if not near(g[key], n[key], tol)]
    if skipped:
        print(f"{skipped} range readings clipped or without a trigger in one run: not compared")
    if bad:
        return say(STOP, f"{len(bad)} readings differ:\n  " + "\n  ".join(bad))
    if new["gateware"] != "freehds":
        return say(ASK, f"as in the base run, but the new run is {new['gateware']}'s gateware, not ours")
    return say(SAME, "as in the base run")


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("files", help="tools and files not in git, with their hashes")
    p = sub.add_parser("image", help="an FPGA flash image against the traced table and stock's V8")
    p.add_argument("image")
    p.add_argument("--numbers", action="store_true", help="also stocknums, stockfront, stockgen (minutes)")
    p.add_argument("--out", default=str(OUT))
    p = sub.add_parser("map", help="pin mapping results (CSV from gateware.py map) against the traced bus")
    p.add_argument("csv", nargs="+")
    p = sub.add_parser("port", help="the ADC port's count and raw balls, our gateware only")
    p.add_argument("--ble", nargs="?", const="HDS25S", help="over the BLE bridge (its name)")
    p.set_defaults(dry_run=False)
    for name, what in (("stage2", "IDs, bus, ADC port"), ("stage3", f"IDs, bus, the picture for {LOOK_S} s"),
                       ("stage4", "IDs, bus, the ADC's codes")):
        p = sub.add_parser(name, help=f"stage {name[-1]}'s first run: {what}, then golden again")
        p.set_defaults(dry_run=False, ble=None, count=10_000_000, seed=1, live=200)
    for name, help_ in (("bus", "SCRATCH over the bus, our gateware only"), ("sweep", "readings over SCPI")):
        p = sub.add_parser(name, help=help_)
        p.add_argument("--ble", nargs="?", const="HDS25S", help="over the BLE bridge (its name)")
        p.add_argument("--dry-run", action="store_true", help="print what would be sent; no scope" if name == "sweep"
                       else argparse.SUPPRESS)
        if name == "bus":
            p.add_argument("--count", type=int, default=1_000_000, help="bus accesses (default a million)")
            p.add_argument("--seed", type=int, default=1)
        else:
            p.add_argument("out")
            p.add_argument("--gen", action="store_true", help="also the generator on the loopback (Gen Out to CH1)")
            p.add_argument("--gen-only", action="store_true", help="the generator alone, no ranges")
            p.add_argument("--probe", type=int, default=1, choices=(1, 10), help="the probe setting of both channels")
            p.add_argument("--note", default="", help="what is connected, e.g. 'inputs open'")
            p.add_argument("--settle", type=float, default=0.8, help="seconds after each change")
    p = sub.add_parser("adc", help="stage 4: the ADC's codes (inputs open) or its clock's phase (probe compensation)")
    p.add_argument("what", choices=("codes", "phase", "order"), help="order: stage 5, CH1 alone interleaved: both "
                   "halves on CH1, and in the right order")
    p.add_argument("out", help="the results, JSON")
    p.add_argument("--ble", nargs="?", const="HDS25S", help="over the BLE bridge (its name)")
    p.add_argument("--ch", type=int, nargs="+", choices=(1, 2), default=[1, 2], help="channels (default both)")
    p.add_argument("--note", default="", help="what is connected")
    p.add_argument("--vdiv", type=float, help="V/div of both channels (default 0.1)")
    p.add_argument("--tb", type=float, default=5e-4, help="s/div (default 500 us: two channels, both levels)")
    p.add_argument("--settle", type=float, default=0.3, help="seconds after each change (default 0.3)")
    p.add_argument("--phase", type=int, choices=range(64), metavar="0-63", help="codes: ADC_PHASE, held for "
                   "the run; phase: no sweep, the long count at it")
    p.add_argument("--edge", type=int, nargs=2, choices=(0, 1), default=[0, 0], help="with --phase: A's and "
                   "B's edge (1 falling)")
    p.add_argument("--per-step", type=float, default=1.0, help="codes: counts the mean moves a step (default 1)")
    p.add_argument("--records", type=int, default=2, help="phase: records a channel at each phase (default 2)")
    p.add_argument("--long", type=int, default=10_000_000, help="phase: samples a channel at each point of the "
                   "window (default 10 million)")
    p.add_argument("--edges", type=int, default=40, help="order: records on each slope (default 40)")
    p.add_argument("--guard", type=int, default=60, help="phase: samples either side of an edge not judged "
                   "(default 60: a 10X probe's overshoot)")
    p.add_argument("--min-window", type=int, default=16, help="phase: a narrower clean window is an ASK")
    p = sub.add_parser("relay", help="stage 5: one attenuator relay on and off, judged by the square's amplitude")
    p.add_argument("--ch", type=int, choices=(1, 2), default=1)
    p.add_argument("--now", action="store_true", help="only read the amplitude at the range set, changing none")
    p.set_defaults(dry_run=False, ble=None)
    p = sub.add_parser("genoff", help="stage 7: Gen Out on CH1 with the output off, on and off again")
    p.add_argument("--any-off", action="store_true", help="go on to the sine even with about +3.5 V while off")
    p.set_defaults(dry_run=False, ble=None)
    p = sub.add_parser("trgout", help="session 3: trigger out, CH1 on Gen Out, CH2 on the compensation terminal, 1X")
    p.set_defaults(dry_run=False, ble=None)
    p = sub.add_parser("after7", help="after stage 7: Gen Out while shut, self calibration, the fault recovery")
    p.add_argument("what", choices=("trims", "zero", "image", "shut", "fault"))
    p.add_argument("--file", default=str(OUT / "trims-stock.json"), help="trims: stock's, noted and compared")
    p.add_argument("--nominal", action="store_true", help="shut: after a reload, at the code from configuration on")
    p.set_defaults(dry_run=False, ble=None)
    p = sub.add_parser("compare", help="two sweep files")
    p.add_argument("base")
    p.add_argument("new")
    p.add_argument("--tol-div", type=float, default=0.2, help="mean and small pk-pk, in divisions")
    p.add_argument("--tol-pct", type=float, default=3.0, help="pk-pk, percent")
    p.add_argument("--tol-freq", type=float, default=0.5, help="frequency, percent")
    a = ap.parse_args(argv)
    if a.cmd == "bus" and a.dry_run:
        ap.error("bus has no dry run: it refuses anything but our gateware anyway")
    if a.cmd == "adc":
        a.dry_run = False
        a.vdiv = a.vdiv or 0.1
    return {"files": files, "image": image, "map": lambda a: check_map([Path(p) for p in a.csv], traced()),
            "bus": bus, "port": port, "stage2": stage2, "stage3": stage3, "stage4": stage4, "sweep": sweep,
            "compare": compare, "adc": adc, "relay": relay,
            "genoff": genoff, "after7": after7, "trgout": trgout}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
