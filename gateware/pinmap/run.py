#!/usr/bin/env python3
"""Check the pin mapping (docs/gateware-pinmap.md): lint, the MCU's code (src/pinmap.c) against the gateware.

    python3 gateware/pinmap/run.py [--td]     # --td: also place and route (FREEHDS_TD_*, see tools/gw_build.py)
    python3 gateware/pinmap/run.py --bitstream   # and write out/pinmap/pinmap.bin and .bit, if every check passed

Needs verilator (as gateware/sim/run.py), a C++ compiler, and stock's level on each ball (--levels, default
out/fabric/stock-levels.csv from tools/re/fabric/stocklevels.py): each ball gets it as a weak pull, in the simulated
board and the pin file, and the build checks it in TD's pad report and the bitstream read back. Reports: build/pinmap/.
"""
import argparse
import concurrent.futures
import hashlib
import importlib.util
import os
import pathlib
import re
import shutil
import subprocess
import sys

import balls

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
OUT = ROOT / "build" / "pinmap"
# TD's remarks that are right as they are: NE and NOE switch the drivers of balls that are inputs of the same choice (a
# loop only on paper: a data ball is never NE or NOE), net names lost to the pads, and the pull-only port's lack of load
EXPECTED = re.compile(r"SYN-5025|SYN-5033 .*\(28\)|SYN-5054 .*'bus\[|"
                      r"SYN-5014 WARNING: Port \"held(\[\d+\])?\" in model pinmap_top is either unconnected or has no load")
# scenario, seed, oscillator MHz (203 to 377 by DS300)
CASES = [("plain", 1, 290), ("plain", 2, 203), ("plain", 3, 377), ("plain", 4, 251.3), ("again", 5, 290), ("copy", 6, 340),
         ("moved", 7, 290), ("dead", 8, 290), ("missing", 9, 290), ("stock", 10, 290), ("other", 11, 290), ("slow", 12, 290),
         ("slow", 13, 377), ("slow", 14, 203), ("reload", 15, 290), ("alone", 16, 203), ("alone", 17, 377)]


def load(path):
    sys.path.insert(0, str(path.parent))        # its own neighbours
    spec = importlib.util.spec_from_file_location(path.stem, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def run(cmd, **kw):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=900, **kw)
    return r.returncode, r.stdout


def simulate(verilator, pull):
    rtl = str(HERE / "rtl/pinmap_core.v")
    flags = ["-Wall", "-Wextra", "-Werror", "-O2"]
    rc, text = run(["cc", *flags, "-c", str(ROOT / "src/pinmap.c"), "-o", str(OUT / "pinmap.o")])
    if rc:
        return False, text
    rc, text = run([verilator, "--cc", "--exe", "--build", "-O3", "-Wall", "-GIDLE_BITS=20", "-GALONE_BITS=25", f"-GN={len(balls.balls())}",
                    "-CFLAGS", "-O2", "--Mdir", str(OUT / "obj"), "-o", "cosim", rtl, str(HERE / "sim/cosim.cpp"),
                    str(OUT / "pinmap.o")])
    if rc or "%Warning" in text:
        return False, text
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        done = list(pool.map(lambda c: run([str(OUT / "obj/cosim"), *map(str, c), balls.rests(pull),
                                            str(OUT / f"{c[0]}-{c[1]}.bin")]), CASES))
    return all(rc == 0 and "PASS" in t for rc, t in done), "".join(t for _, t in done)


def td(bitstream, pull, levels):
    gw = load(ROOT / "tools/gw_build.py")
    host, folder = os.environ.get("FREEHDS_TD_HOST"), os.environ.get("FREEHDS_TD_DIR")
    if not host or not folder:
        return False, "TD: FREEHDS_TD_HOST and FREEHDS_TD_DIR not set\n"
    work = OUT / "td"
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir()
    shutil.copytree(HERE / "rtl", work / "rtl")
    shutil.copy(ROOT / "gateware/rtl/vendor/fpga_reboot.v", work / "rtl")
    for f in ("build.tcl", "timing.sdc"):
        shutil.copy(HERE / f, work)
    pins = balls.pin_file(pull, levels)
    (work / "pins.adc").write_text(pins)
    if bitstream:
        with open(work / "build.tcl", "a") as f:
            f.write("bitgen -bit pinmap.bit -bin pinmap.bin -no_date_info\nputs \"FREEHDS: bitstream written\"\n")
    r = gw.td_run(work, host, folder)
    log = r.stdout + r.stderr
    (OUT / "td.log").write_text(log)
    if r.returncode or "FREEHDS: build finished" not in log:
        return False, "\n".join(x for x in log.splitlines() if "ERROR" in x)[-2000:] + f"\nTD failed: {OUT / 'td.log'}\n"
    area, timing = (work / "route.area").read_text(), (work / "route.timing").read_text()
    used = {n: int(re.search(rf"^\s*#{n}\s+(\d+)", area, re.M)[1]) for n in ("lut", "reg")}
    slack = [float(re.search(rf"{n}:\s*(-?[\d.]+)ns", timing)[1]) for n in ("SWNS", "HWNS")]
    check = (work / "check.timing").read_text()
    rows = re.findall(r"^([1-9])\. (checking .*)\((\d+)\) \(", check, re.M)
    # the pull-only port's pad dangles by design: only it may
    dummy = re.search(r"^3\. checking dummy nodes\..*?\n\n(.*?)\n\n", check, re.M | re.S)
    held = dummy and re.findall(r"^\t(\S+)$", dummy[1], re.M)
    ok_dummy = str(len(held)) if held and all(re.fullmatch(r"held\w*\.ipad", n) for n in held) else "0"
    lost = [f"{what}: {n}" for i, what, n in rows if int(n) and not (i == "3" and n == ok_dummy)]
    lost = lost or ([] if len(rows) == 9 else ["check.timing changed"])
    warn = sorted(w for w in set(re.findall(r"\b[A-Z]+-\d+ (?:CRITICAL-)?WARNING: .*", log)) if not EXPECTED.search(w))
    warn += lost
    warn += gw.check_pulls(gw.pin_pulls(pins), gw.pad_pulls(area))
    read = gw.bit_checks(work / "pinmap.bin", pins, ("bus",)) if bitstream else []
    warn += read
    text = "".join(f"  {w[:200]}\n" for w in warn)
    text += (f"TD: {used['lut']} LUTs, {used['reg']} registers, worst slack {slack[0]} ns setup, {slack[1]} ns hold at the "
             f"fastest oscillator\n")
    if bitstream:
        n = f"{len(read) or 'no'} ball{'s' if len(read) != 1 else ''}"
        text += f"TD: the bitstream read back: {n} differ from the pin file's pulls, and only the bus balls may drive\n"
    if "EG_LOGIC_MBOOT" not in (work / "route.area").read_text() and "mboot" not in log.lower():
        text += "  the reload cell is gone\n"
        warn.append("mboot")
    return min(slack) >= 0 and not warn, text


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--td", action="store_true")
    ap.add_argument("--bitstream", action="store_true")
    ap.add_argument("--levels", default=str(ROOT / "out/fabric/stock-levels.csv"),
                    help="stock's level on each ball (tools/re/fabric/stocklevels.py)")
    a = ap.parse_args()
    gw = load(ROOT / "tools/gw_build.py")
    gw.TOP = "pinmap_top"
    if a.bitstream:   # no image stays from an earlier build once this one is asked for: it is kept only if all passes
        for p in (OUT / "td/pinmap.bin", OUT / "td/pinmap.bit", ROOT / "out/pinmap/pinmap.bin",
                  ROOT / "out/pinmap/pinmap.bit"):
            p.unlink(missing_ok=True)
    levels = gw.read_levels(a.levels)
    pull, bad = balls.pulls(levels)
    if bad:
        sys.exit("pulls refused:\n  " + "\n  ".join(bad))
    print(f"pulls from {pathlib.Path(a.levels).name}: " + ", ".join(f"{pull.count(p)} {p}" for p in sorted(set(pull)))
          + f"; held for its pull only: {' '.join(balls.held(levels))}")
    OUT.mkdir(parents=True, exist_ok=True)
    verilator = load(ROOT / "gateware/sim/run.py").tool("verilator")
    jobs = [("simulation", lambda: simulate(verilator, pull))] + ([("TD", lambda: td(a.bitstream, pull, levels))]
                                                                   if a.td or a.bitstream else [])
    failed = []
    with concurrent.futures.ThreadPoolExecutor() as pool:
        for (name, _), (ok, text) in zip(jobs, pool.map(lambda j: j[1](), jobs)):
            print(text, end="")
            if not ok:
                failed.append(name)
    made = OUT / "td/pinmap.bin"
    if a.bitstream and not failed:
        final = ROOT / "out/pinmap/pinmap.bin"
        final.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy(made, final)
        shutil.copy(made.with_suffix(".bit"), final.with_suffix(".bit"))   # for JTAG: docs/gateware.md "If the screen stays dark"
        print(f"{final}: {final.stat().st_size} bytes, SHA-256 {hashlib.sha256(final.read_bytes()).hexdigest()}")
    elif a.bitstream:   # TD's own copy of an image that failed a check goes too
        made.unlink(missing_ok=True)
        made.with_suffix(".bit").unlink(missing_ok=True)
    print("pinmap: " + ("FAILED: " + ", ".join(failed) if failed else "all passed"))
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
