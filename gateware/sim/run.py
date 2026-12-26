#!/usr/bin/env python3
"""Lint and simulate the gateware: one command, non-zero exit on any failure. Standard library only.

    python3 gateware/sim/run.py [--no-lint] [--sim verilator] [--quick] [acq|adc|bus|capture|count|frame|gen|...]

Needs iverilog, vvp and verilator: on PATH, or in $OSS_CAD_SUITE/bin, or in SDKs/oss-cad-suite beside the Repos folder.
Outputs go to build/gateware-sim/ (frame.png: the picture that came out of the pixel stream, panel.png: the one the
panel's model showed). With --sim verilator each bench is built once per change of its sources, into
build/gateware-sim/verilator/.
"""
import argparse
import concurrent.futures
import hashlib
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import zlib

import acq_model
import avg_model
import cic_model
import gen_model
import ref_model
import start_model
import trace_model

GW = pathlib.Path(__file__).resolve().parent.parent
ROOT = GW.parent
OUT = ROOT / "build" / "gateware-sim"
BUILD_ID = 0x1234567E
TIMEOUT = 2400                              # panel on Icarus: 920 s beside a TD build, over 1,200 s at a load of 20
TRACE_PICTURES = 20        # tb_trace: random records drawn and compared pixel by pixel
CURVE_PICTURES = 24        # and with TRACE_INTERP set
QUICK_PICTURES = 16        # the fewest that hold every format zoomed in and out, case 12's cancelled pass and roll's
                           # three views (before the ring's first wrap, just after, many wraps later)
QUICK_CURVES = 13          # the fewest with every kind trace_report wants of those
AVERAGE_RUNS = 120         # tb_avg: runs of captures averaged, a setting each
SEGMENT_RUNS = 60          # tb_seg: runs of segments, 20 in three with passes under way
QUICK_CAPTURES = 300       # tb_acq: 9-11 refused over seeds 1-3, where acq_report wants more than 5 of each kind


ORDERS = 3                 # high resolution's filters the design is built with (rtl/fh_regs.vh), --orders
I2C = 2                    # serial triggers with I2C, --i2c


def tool(name):
    """Full path of a tool from OSS CAD Suite, or exit."""
    for place in (os.environ.get("OSS_CAD_SUITE"), ROOT.parent.parent / "SDKs" / "oss-cad-suite"):
        if place and (pathlib.Path(place) / "bin" / name).exists():
            return str(pathlib.Path(place) / "bin" / name)
    found = shutil.which(name)
    if not found:
        sys.exit(f"{name} not found: put it on PATH or set OSS_CAD_SUITE")
    return found


def sources():
    return sorted(str(p) for p in (GW / "rtl").glob("*.v")), sorted(str(p) for p in (GW / "rtl/vendor").glob("*.v"))


def bench_files(name):
    """Everything a bench is built from, in the order the simulators take it."""
    rtl, vendor = sources()
    models = sorted(str(p) for p in (GW / "sim/models").glob("*.v"))
    shared = [str(GW / "sim/tb/tb_top.v")] if name == "benchtop" else []
    return [str(GW / f"sim/tb/tb_{name}.v"), *shared, str(GW / "sim/tb/mcu_bus.v"), *rtl, *vendor, *models]


def run(cmd, bench=None, **kw):
    """A tool's run; a timeout is a failure that keeps what it printed (where it hung), never an exception, and is
    marked timed_out. bench: what the tool works on, named in the timeout's message."""
    try:
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=TIMEOUT, **kw)
        r.timed_out = False
        return r
    except subprocess.TimeoutExpired as e:
        out = e.output.decode(errors="replace") if isinstance(e.output, bytes) else (e.output or "")
        tail = "".join(out.splitlines(True)[-20:])
        who = pathlib.Path(cmd[0]).name + (f" on {bench}" if bench else "")
        r = subprocess.CompletedProcess(cmd, -9, tail + f"{who}: no end after {TIMEOUT} s\n")
        r.timed_out = True
        return r


# Lint and style warnings are the design's lint's job (-Wall there); the benches' delays come from variables.
# C++ at Verilator's -Os: -O2 ran panel 3 % faster and took 2 s longer to build (2026-12-18)
VL_FLAGS = ["--binary", "--timing", "--timescale", "1ns/1ps", "-Wno-lint", "-Wno-style", "-Wno-ZERODLY"]


# Benches that stay on Icarus under --sim verilator, and why (two states only: no z in a register)
ICARUS_ONLY = {"benchtop": "it checks that the shut groups' balls float",
               "bus": "its pad's delay is a register that holds z, so Verilator's reads never wait for it"}


def i2c_form(define, name=""):
    """The define of the I2C form; I2C's own bench always has it."""
    form = I2C or (2 if name == "i2c" else 0)
    return [f"{define}FH_I2C={form}" if form else f"{define}FH_NO_I2C"]


def vl_build(name, jobs):
    """(binary or None, text): the bench built by Verilator, or the one built before from the same sources."""
    files = bench_files(name) + sorted(str(p) for p in (GW / "rtl").glob("*.vh")) + [str(OUT / "build_id.vh")]
    version = run([tool("verilator"), "--version"])
    if version.returncode:                      # else its error text would key the build
        return None, version.stdout + "verilator --version FAILED\n"
    flags = [*VL_FLAGS, f"+define+FH_HIRES_ORDERS={ORDERS}", *i2c_form("+define+", name)]
    key = hashlib.sha256(version.stdout.encode() + "\0".join(flags).encode())
    for f in files:
        key.update(f"\0{os.path.relpath(f, ROOT)}\0".encode() + pathlib.Path(f).read_bytes())
    home = OUT / "verilator"
    done = home / f"{name}-{key.hexdigest()[:16]}"
    if (done / f"Vtb_{name}").exists():
        return done / f"Vtb_{name}", ""
    tmp = home / f"{done.name}.tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    home.mkdir(exist_ok=True)
    r = run([tool("verilator"), *flags, "-j", str(jobs), "-I" + str(GW / "rtl"), "-I" + str(OUT), "--top-module",
             f"tb_{name}", "-Mdir", str(tmp), *bench_files(name)], bench=f"tb_{name}")
    if r.timed_out:                             # its last lines and the timeout, not only the % lines among them
        return None, r.stdout
    if r.returncode or "%Warning" in r.stdout:
        return None, "".join(line + "\n" for line in r.stdout.splitlines() if line.startswith("%")) or r.stdout
    for old in home.glob(f"{name}-*"):         # one build per bench: the last
        if old != tmp:
            shutil.rmtree(old, ignore_errors=True)
    tmp.rename(done)
    return done / f"Vtb_{name}", ""


# seconds alone, 2026-12-17: the longest start first
SLOW = {"panel": 900, "frame": 75, "acq": 60, "top": 47, "bus": 40, "count": 34, "capture": 32, "trace": 600,
        "front": 28, "gen": 90, "freq": 45, "bustop": 20, "benchtop": 47, "acfilter": 146, "ref": 60, "start": 185, "uart": 185, "i2c": 120,
        "persist": 600, "live": 600, "curve": 140}


TOPS = ("fh_top", "fh_bus_top", "fh_bench_top")     # the full image, stage 2's, the later stages' (tools/gw_build.py)


def lint():
    """Verilator on the design with the primitives' models, each top; every warning is an error."""
    rtl, vendor = sources()
    models = sorted(str(p) for p in (GW / "sim/models").glob("*.v"))
    waiver = OUT / "models.vlt"                 # the models are simulation code, not design: only they are waived
    waiver.write_text("`verilator_config\n" + "".join(f'lint_off -file "{m}"\n' for m in models))
    ok = True
    for top in TOPS:
        r = run([tool("verilator"), "--lint-only", "--timing", "--timescale", "1ns/1ps", "-Wall",
                 f"+define+FH_HIRES_ORDERS={ORDERS}", *i2c_form("+define+"),
                 "-I" + str(GW / "rtl"), "-I" + str(OUT), "--top-module", top, str(waiver), *rtl, *vendor, *models],
                bench=top)
        clean = r.returncode == 0 and "%Warning" not in r.stdout
        ok = ok and clean
        print(f"lint {top}: clean" if clean else r.stdout + f"lint {top}: FAILED")
    return ok


def test_picture(pal=None):
    """A frame as the firmware sends it and the RGB565 pixels it must become: all 16 values, nothing symmetric."""
    pal = pal or [0x3A0C, 0x10A3, 0xFF20, 0x6E3E, 0x07E0, 0xCE9B, 0xF8E0, 0x4A69, 0x2187, 0x7431, 0xFBE4, 0x17DE,
                  0xB9F7]
    px = [[0] * 320 for _ in range(240)]
    for y in range(240):
        for x in range(320):
            if y < 40:
                v = x // 20                                     # the 16 values side by side
            elif x < 4 or y >= 236:
                v = 1 if (x + y) % 2 else 2                     # one-pixel checks at two borders
            elif (x - 90) ** 2 + (y - 130) ** 2 < 60 ** 2:
                v = 5 if x > 90 else 7
            elif 180 < x < 300 and y - 60 > (x - 180):
                v = 3 + (x + 3 * y) // 16 % 13
            else:
                v = 0
            px[y][x] = v
    words = [px[y][x] << 4 | px[y][x + 1] | px[y][x + 2] << 12 | px[y][x + 3] << 8
             for y in range(240) for x in range(0, 320, 4)]
    rgb = [0xFFFF if v == 1 else 0 if v < 3 else pal[v - 3] for row in px for v in row]
    return pal, words, rgb


def write_png(path, rgb565, w=320, h=240):
    rows = b""
    for y in range(h):
        rows += b"\0"
        for p in rgb565[y * w:(y + 1) * w]:
            r, g, b = p >> 11, p >> 5 & 63, p & 31
            rows += bytes((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def loader_writes():
    """The resident loader's register writes before its first frame, from src/lcd.c: [(index, value)], and the
    palette."""
    text = (ROOT / "src/lcd.c").read_text()
    pal = [int(v, 16) for v in re.findall(r"0x\w+", re.search(r"palette\[14\] = \{(.*?)\};", text, re.S)[1])]
    pairs = re.findall(r"\{0x(\w\w), 0x(\w\w)\}", re.search(r"panel_setup\[\]\[2\] = \{(.*?)\};", text, re.S)[1])
    duty = int(re.search(r"#else\s*#define BOOT_DUTY (\d+)", text)[1])
    assert len(pal) == 14 and len(pairs) == 48, "src/lcd.c reads differently"
    writes = [(0xAD, duty), (0x03, 1), *((0xC0 + i, c) for i, c in enumerate(pal))]
    return writes + [(0xFC, int(r + v, 16)) for r, v in pairs], pal


def simulate(name, captures, seed, sim="icarus", jobs=1, pictures=TRACE_PICTURES, quick=False):
    """(passed, text to print)"""
    if sim == "verilator" and name in ICARUS_ONLY:
        ok, text = simulate(name, captures, seed, "icarus", jobs, pictures, quick)
        return ok, f"{name}: on Icarus: {ICARUS_ONLY[name]}\n" + text
    if sim == "verilator":
        binary, text = vl_build(name, jobs)
        if binary is None:
            return False, text + f"{name}: Verilator's build FAILED\n"
        # registers start random, not 0, so a missing reset can't pass as Icarus's x would fail it
        cmd = [str(binary), "+verilator+quiet", "+verilator+rand+reset+2", "+verilator+seed+7"]
    else:
        vvp = OUT / f"{name}.vvp"
        r = run([tool("iverilog"), "-g2012", "-Wall", "-Wno-timescale", "-o", str(vvp), "-s", f"tb_{name}",
                 f"-DFH_HIRES_ORDERS={ORDERS}", *i2c_form("-D", name),
                 "-I" + str(GW / "rtl"), "-I" + str(OUT), *bench_files(name)], bench=f"tb_{name}")
        if r.returncode or r.stdout.strip():           # a warning fails too
            return False, r.stdout
        cmd = [tool("vvp"), "-n", str(vvp)]
    args = []
    if name == "frame":
        pal, words, rgb = test_picture()
        (OUT / "frame.hex").write_text("".join(f"{w:04x}\n" for w in words))
        (OUT / "palette.hex").write_text("".join(f"{c:04x}\n" for c in pal))
        (OUT / "pixels.hex").unlink(missing_ok=True)
        args = [f"+frame={OUT}/frame.hex", f"+palette={OUT}/palette.hex", f"+out={OUT}/pixels.hex"]
    if name == "panel":
        writes, pal = loader_writes()
        _, words, rgb = test_picture(pal[:13])
        for file, lines in (("panel.writes", [f"{i:02x}{v:04x}" for i, v in writes] + ["ffffff"] * (128 - len(writes))),
                            ("panel.frame", [f"{w:04x}" for w in words]), ("panel.want", [f"{c:04x}" for c in rgb])):
            (OUT / file).write_text("\n".join(lines) + "\n")
        (OUT / "panel.hex").unlink(missing_ok=True)
        args = [f"+writes={OUT}/panel.writes", f"+frame={OUT}/panel.frame", f"+want={OUT}/panel.want",
                f"+out={OUT}/panel.hex"]
    if name == "trace":
        pics = trace_model.make(pictures, seed, QUICK_CURVES if quick else CURVE_PICTURES)
        (OUT / "trace.txt").write_text("".join(trace_model.text(c) + "\n" for c in pics))
        (OUT / "trace.out").unlink(missing_ok=True)
        (OUT / "trace.meas").unlink(missing_ok=True)
        args = [f"+cases={OUT}/trace.txt", f"+out={OUT}/trace.out", f"+meas={OUT}/trace.meas"]
    if name == "ref":
        ref_base, ref_cases = ref_model.make(seed)
        (OUT / "ref.txt").write_text(ref_model.record_text(ref_base) + "\n"
                                     + "".join(ref_model.text(ref_base, c) + "\n" for c in ref_cases))
        (OUT / "ref.out").unlink(missing_ok=True)
        args = [f"+cases={OUT}/ref.txt", f"+out={OUT}/ref.out"]
    if name == "gen":
        script, caps = gen_model.make(seed)
        (OUT / "gen.txt").write_text("\n".join(script) + "\n")
        (OUT / "gen.out").unlink(missing_ok=True)
        args = [f"+cases={OUT}/gen.txt", f"+out={OUT}/gen.out"]
    if name == "acq":
        cases = acq_model.make(captures, seed)
        (OUT / "acq.txt").write_text("".join(acq_model.text(c) + "\n" for c in cases))
        (OUT / "acq.out").unlink(missing_ok=True)
        # About one capture in six reads the record kept from the last: ask for one in ten
        args = [f"+cases={OUT}/acq.txt", f"+out={OUT}/acq.out", f"+kept={captures // 10}"]
    if name == "avg":
        avg_runs = avg_model.make(AVERAGE_RUNS, seed)
        (OUT / "avg.txt").write_text("".join(avg_model.text(r) + "\n" for r in avg_runs))
        (OUT / "avg.out").unlink(missing_ok=True)
        args = [f"+cases={OUT}/avg.txt", f"+out={OUT}/avg.out"]
    if name == "seg":
        seg_runs = acq_model.segments(SEGMENT_RUNS // 2 if quick else SEGMENT_RUNS, seed)
        (OUT / "seg.txt").write_text("".join(acq_model.segment_text(c) + "\n" for c in seg_runs))
        (OUT / "seg.out").unlink(missing_ok=True)
        args = [f"+cases={OUT}/seg.txt", f"+out={OUT}/seg.out"]
    if name == "cic":
        cic_runs = cic_model.cases(seed, sim == "verilator" and not quick, ORDERS)
        (OUT / "cic.txt").write_text("".join(cic_model.text(c) + "\n" for c in cic_runs))
        (OUT / "cic.out").unlink(missing_ok=True)
        args = [f"+cases={OUT}/cic.txt", f"+out={OUT}/cic.out"]
    if name == "start":
        (OUT / "start.regs").write_text("".join(f"{i:02x}\n" for i in start_model.plan()[0]))
        args = [f"+regs={OUT}/start.regs"]
    if name in ("acfilter", "i2c", "live", "mean", "persist") and (quick or sim == "icarus"):  # whole, Icarus takes 20-40 minutes
        args = ["+short"]
    r = run([*cmd, *args], bench=f"tb_{name}")
    text = r.stdout
    ok = r.returncode == 0 and f"PASS {name}" in r.stdout and "FAIL" not in r.stdout
    if name == "frame" and ok:
        got = [int(line, 16) for line in (OUT / "pixels.hex").read_text().split()]
        write_png(OUT / "frame.png", got)
        ok = got == rgb
        text += f"picture: {'as drawn' if ok else 'DIFFERS from the one drawn'}, {OUT / 'frame.png'}\n"
    if name == "panel" and ok:
        write_png(OUT / "panel.png", [int(line, 16) for line in (OUT / "panel.hex").read_text().split()])
    if name == "acq" and ok:
        ok, more = acq_report(cases, (OUT / "acq.out").read_text().splitlines())
        text += more
    if name == "avg" and ok:
        ok, more = avg_model.report(avg_runs, (OUT / "avg.out").read_text().splitlines())
        text += more
    if name == "cic" and ok:
        ok, more = cic_model.report(cic_runs, (OUT / "cic.out").read_text().splitlines())
        text += more
    if name == "seg" and ok:
        ok, more = acq_model.segment_report(seg_runs, (OUT / "seg.out").read_text().splitlines())
        text += more
    if name == "gen" and ok:
        ok, more = gen_model.report(caps, (OUT / "gen.out").read_text().splitlines())
        text += more
    if name == "ref" and ok:
        ok, more = ref_model.report(ref_base, ref_cases, (OUT / "ref.out").read_text().splitlines())
        text += more
    if name == "start" and ok:
        start_model.FEATURES_LESS = (0 if I2C else 0x2000) | (0 if ORDERS & 2 else 0x4000)
        ok, more = start_model.report(r.stdout.splitlines())
        text = "".join(line + "\n" for line in text.splitlines() if not line.startswith(("reg ", "pad "))) + more
    if name == "trace" and ok:
        ok, more = trace_report(pics, (OUT / "trace.out").read_text().splitlines(),
                                (OUT / "trace.meas").read_text().splitlines())
        text += more
    return ok, text


def trace_report(pics, lines, meas):
    """Each picture pixel by pixel against the model's, and its measurements and screen points."""
    wrong = []
    for i, (c, want) in enumerate(zip(pics, trace_model.pictures(pics))):
        got = lines[i * 240:(i + 1) * 240]
        bad = [(x, y) for y in range(240) for x in range(320) if y >= len(got) or got[y][x:x + 1] != want[y][x]]
        if bad:
            wrong.append(f"  picture {i}: {len(bad)} pixels differ, the first at x {bad[0][0]}, y {bad[0][1]}; "
                         + str({k: v for k, v in c.items() if k != "rec"}) + "\n")
    drawn = {c["fmt"] for c in pics if not c["cancel"]}
    rolls = {c["roll"] for c in pics} >= {"before", "after", "later"}
    asked = [c for c in pics if c["sinc"] and not c["cancel"]]
    curves = [c for c in asked if trace_model.curved(c)]
    cover = (drawn == set(trace_model.FORMATS) and any(c["cancel"] for c in pics) and rolls
             and {c["fmt"] for c in curves} == set(trace_model.CURVED) and any(c["cancel"] and c["sinc"] for c in pics)
             and len(asked) - len(curves) >= 4)         # those that must stay lines
    bad = trace_model.meas_report(pics, meas)
    text = (f"pictures: {len(pics)}, {len(wrong)} differ"
            + f", {len(curves)} with the curve"
            + ("" if cover else "; a format, a cancelled pass, a roll view or a kind with TRACE_INTERP missing")
            + f"; measurements and points: {len(bad)} wrong\n" + "".join(wrong[:8]) + "".join(bad[:8]))
    return not wrong and not bad and cover and len(lines) == 240 * len(pics), text


def acq_report(cases, lines):
    """Every capture against the model, and how many of each kind there were: a check that checks nothing fails."""
    wrong = [(i, why) for i, (c, line) in enumerate(zip(cases, lines)) if (why := acq_model.check(c, line))]
    status = [int(line.split()[1], 16) for line in lines]
    rolled = [int(line.split()[5], 16) << 16 | int(line.split()[6], 16) for c, line in zip(cases, lines)
              if c["roll"] and not acq_model.refused(c)]
    kinds = {"triggered": sum(s & 16 > 0 for s in status), "forced or timed": sum(s & 24 == 8 for s in status),
             "refused": sum(s & 32 > 0 for s in status), "stopped or waiting": sum(s & 40 == 0 for s in status),
             "rolled within the ring": sum(n < acq_model.SIZE for n in rolled),
             "rolled past its end": sum(n >= acq_model.SIZE for n in rolled)}
    text = "captures: " + ", ".join(f"{n} {k}" for k, n in kinds.items()) + f"; {len(wrong)} wrong\n"
    for i, why in wrong[:12]:
        c = {k: v for k, v in cases[i].items() if k not in "ab"}
        text += f"  {i}: {why}; {c}\n"
    return len(lines) == len(cases) and not wrong and all(n > 5 for n in kinds.values()), text


def main():
    global ORDERS, I2C
    tests = sorted(p.stem[3:] for p in (GW / "sim/tb").glob("tb_*.v"))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("tests", nargs="*", help=f"any of {', '.join(tests)} (default: all)")
    ap.add_argument("--no-lint", action="store_true")
    ap.add_argument("--captures", type=int,
                    help="random captures for acq (default 1000, and half as many Nth-edge ones)")
    ap.add_argument("--quick", action="store_true",
                    help=f"fewer cases: acq {QUICK_CAPTURES} captures, trace {QUICK_PICTURES} pictures and "
                         f"{QUICK_CURVES} with the curve, acfilter, i2c, live, mean and persist short (as under Icarus)")
    ap.add_argument("--seed", type=int, default=1, help="what makes them random (default 1)")
    ap.add_argument("--sim", choices=("icarus", "verilator"), default="icarus",
                    help="the simulator (default icarus); Verilator's builds are kept in build/gateware-sim/verilator/")
    ap.add_argument("--orders", type=int, choices=(1, 3, 5, 7), default=ORDERS,
                    help="high resolution's filters in the design: 3 the sum and CIC2 (the image's), or a trial form: "
                         "1 the sum alone, 5 CIC3 in CIC2's place, 7 all")
    ap.add_argument("--i2c", type=int, choices=(0, 1, 2), default=I2C,
                    help="serial triggers: 2 UART and I2C (the image's), or a trial form: 1 without the data byte "
                         "before, 0 UART alone")
    a = ap.parse_args()
    ORDERS = acq_model.ORDERS = a.orders
    I2C = a.i2c
    if set(a.tests) - set(tests):
        ap.error(f"unknown test; there are {', '.join(tests)}")
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "build_id.vh").write_text(f"`define FH_BUILD_ID 32'h{BUILD_ID:08X}\n")
    names = a.tests or tests
    captures = a.captures or (QUICK_CAPTURES if a.quick else 1000)
    pictures = QUICK_PICTURES if a.quick else TRACE_PICTURES
    cores = os.cpu_count() or 4
    # Longest first, on every core: the panel test alone takes about 15 minutes on Icarus
    with concurrent.futures.ThreadPoolExecutor(cores) as pool:
        linted = None if a.no_lint else pool.submit(lint)
        jobs = {n: pool.submit(simulate, n, captures, a.seed, a.sim, max(1, cores // len(names)), pictures, a.quick)
                for n in sorted(names, key=lambda n: -SLOW.get(n, 0))}
        failed = [] if linted is None or linted.result() else ["lint"]
        for name in names:
            ok, text = jobs[name].result()
            print(text, end="")
            if not ok:
                failed.append(name)
    print("gateware: " + ("FAILED: " + ", ".join(failed) if failed else "all passed"))
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
