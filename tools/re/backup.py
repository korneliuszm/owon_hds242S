#!/usr/bin/env python3
"""The one backup over SWD, before anything is written: the whole scope into one folder.

    python3 tools/re/backup.py [--out DIR]       # default out/backup/<the MCU's unique ID>/
    python3 tools/re/backup.py --check DIR       # the files against their list

Reads everything twice and compares: the MCU's flash (512 KB, or 1 MB: as its MCU says), its option
bytes, the data flash (8 MB) and the FPGA's configuration flash (2 MB), then writes SHA256SUMS. Reads only; a file already there is never replaced. Takes about
15 minutes at 500 kHz. The scope must be on; it starts again after each SPI flash. If those
can't be read, the MCU's part alone is kept in out/backup/<ID>-mcu-<CRC>/ (whatever --out says). Afterwards: docs/gateware.md "When
the hardware arrives".
"""
import argparse
import hashlib
import re
import shlex
import struct
import subprocess
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import mcuflash  # noqa: E402
import spiflash  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
FLASH = 0x08000000
BOARDS = {b.flash_top - FLASH: b for b in mcuflash.BOARDS}  # by the length of their flash
RAM_END = {mcuflash.B512K: 0x20010000, mcuflash.B1M: 0x20018000}  # stock's stack may reach it
OPTIONS, OPTIONS_LEN = 0x1FFFF800, 16
UNIQUE = 0x1FFFF7E8
FPGA_START = bytes.fromhex("cc55aa33f000000600014c35")
FILES = {"gd32f303-flash-a.bin": tuple(BOARDS), "gd32f303-optbytes.bin": (OPTIONS_LEN,), "dataflash.bin": (0x800000,),
         "fpgaflash.bin": (0x200000,)}
SUMS = "SHA256SUMS"


def openocd(args, script: str) -> str:
    try:
        p = subprocess.run(["openocd", "-f", args.interface, "-c", script], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=900)
    except (subprocess.TimeoutExpired, KeyboardInterrupt):  # OpenOCD was killed with the core halted
        ran = mcuflash.let_go(args.interface, args.speed)
        raise SystemExit("FAIL: stopped before the end; the scope " + ("runs again" if ran else "may be halted: switch it off and on"))
    if p.returncode:
        if re.search(mcuflash.WRONG_CHIP, p.stdout):
            print(p.stdout)
            mcuflash.not_wrong_chip(p.stdout)
        raise SystemExit(p.stdout + "\nFAIL: OpenOCD (scope on? probe wired? docs/hardware/README.md)")
    return p.stdout


def faults(files: dict[str, bytes]) -> list[str]:
    """What is wrong with the contents: an empty list for a backup worth keeping."""
    out = [f"{n}: {len(files[n])} bytes instead of {' or '.join(map(str, sizes))}" for n, sizes in FILES.items()
           if len(files[n]) not in sizes]
    if out:
        return out
    flash, fpga = files["gd32f303-flash-a.bin"], files["fpgaflash.bin"]
    board = BOARDS[len(flash)]
    for base, what in ((0, "bootloader"), (board.stage0_base - FLASH, "app")):
        sp, reset = struct.unpack_from("<2I", flash, base)
        if not 0x20000000 < sp <= RAM_END[board] or not FLASH + base <= reset < board.flash_top:
            out.append(f"gd32f303-flash-a.bin: no vector table at the {what}'s place")
    record = flash[board.rec_model - FLASH:][:16].split(b"\0")[0]
    if not re.match(mcuflash.MODEL_RE.encode(), record):
        out.append(f"gd32f303-flash-a.bin: the record names {record!r}, not a model FreeHDS runs on (docs/models.md)")
    if not fpga.lstrip(b"\xff").startswith(FPGA_START):
        out.append("fpgaflash.bin: does not start with an EG4X20 image")
    golden = fpga[0xD0000:0x190000].lstrip(b"\xff")  # blank, or the golden image once ours has been installed
    if golden and not golden.startswith(FPGA_START):
        out.append("fpgaflash.bin: 0xD0000-0x18FFFF holds something else than an EG4X20 image, so there is no room for the golden one")
    if not files["dataflash.bin"].strip(b"\xff"):
        out.append("dataflash.bin: blank")
    return out


def problems(folder: Path) -> list[str]:
    """Why FOLDER is not a complete backup as it was read, empty if it is."""
    if missing := [n for n in (SUMS, *FILES) if not (folder / n).is_file()]:
        return [f"{n}: missing" for n in missing]
    try:
        want = dict(reversed(line.split("  ", 1)) for line in (folder / SUMS).read_text().splitlines())
    except (ValueError, OSError):  # not our list (UnicodeDecodeError is a ValueError)
        return [f"{SUMS}: unreadable"]
    bad = [n for n in FILES if hashlib.sha256((folder / n).read_bytes()).hexdigest() != want.get(n)]
    return bad + faults({n: (folder / n).read_bytes() for n in FILES})


def check(folder: Path) -> int:
    bad = problems(folder)
    print("\n".join(bad) if bad else f"{folder}: complete and as it was read")
    return bool(bad)


def keep_mcu(uid: str, files: dict[str, bytes]):
    """The rest could not be read (an unfinished write has no firmware to start again): the MCU's part, which holds the
    calibration, kept in a folder of its own, which no search takes for a backup, and how to install with it."""
    flash = files["gd32f303-flash-a.bin"]
    out = ROOT / "out" / "backup" / f"{uid}-mcu-{zlib.crc32(flash):08x}"
    out.mkdir(parents=True, exist_ok=True)
    for name, data in files.items():
        if name in ("gd32f303-flash-a.bin", "gd32f303-optbytes.bin"):
            (out / name).write_bytes(data)
    image = "install-1mb.bin" if BOARDS.get(len(flash)) is mcuflash.B1M else "install.bin"
    print(f"The backup is not complete. The MCU's flash alone, with the bootloader and the calibration, is kept in {out}\n"
          "If this scope is in an unfinished write, finish it with that:\n"
          f"  python3 tools/re/mcuflash.py write-app build/{image} --backup {shlex.quote(str(out / 'gd32f303-flash-a.bin'))}")


def backup(args) -> int:
    tmp = ROOT / "out" / "backup" / "reading"
    tmp.mkdir(parents=True, exist_ok=True)
    print("MCU flash and option bytes, twice ...", flush=True)
    script = mcuflash.connect(args.speed) + f'reading {{\nhalt\necho "UID [read_memory {UNIQUE:#x} 32 3]"\n'
    for k in "ab":
        script += (f"feed\ndump_image {{{tmp}/flash-{k}}} {FLASH:#x} [expr {{$board_end - {FLASH:#x}}}]\n"  # as right_chip found
                   f"dump_image {{{tmp}/opt-{k}}} {OPTIONS:#x} {OPTIONS_LEN:#x}\n")
    uid = re.search(r"UID ((?:0x[0-9a-f]+ ?){3})", openocd(args, script + "}\nlet_go\nshutdown\n"))
    if not uid:
        raise SystemExit("FAIL: no unique ID")
    unit = "".join(f"{int(w, 16):08x}" for w in uid[1].split())
    files = {}
    for name, stem in (("gd32f303-flash-a.bin", "flash"), ("gd32f303-optbytes.bin", "opt")):
        a, b = ((tmp / f"{stem}-{k}").read_bytes() for k in "ab")
        if a != b:
            raise SystemExit(f"FAIL: the two readings of {name} differ")
        files[name] = a
    spiflash.OUT = tmp
    for bus in ("spi1", "spi0"):  # the small one first
        print(f"{spiflash.BUSES[bus]['name']}, twice ...", flush=True)
        if spiflash.dump(args, spiflash.BUSES[bus]):
            keep_mcu(unit, files)
            return 1
        name = f"{spiflash.BUSES[bus]['name']}.bin"
        files[name] = (tmp / name).read_bytes()
    out = Path(args.out) if args.out else ROOT / "out" / "backup" / unit
    out.mkdir(parents=True, exist_ok=True)
    for name, data in files.items():
        if (out / name).exists() and (out / name).read_bytes() != data:
            raise SystemExit(f"FAIL: {out / name} is there and differs: not replaced. What was read is in {tmp}")
        (out / name).write_bytes(data)
    (out / SUMS).write_text("".join(f"{hashlib.sha256(d).hexdigest()}  {n}\n" for n, d in files.items()))
    if check(out):
        print("FAIL: do not install anything yet")
        return 1
    print(f"PASS. Copy {out} to a second place now. Next: docs/gateware.md, When the hardware arrives")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out")
    ap.add_argument("--check", metavar="DIR")
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg", help="OpenOCD interface config")
    ap.add_argument("--speed", type=int, default=500, help="SWD clock in kHz")
    a = ap.parse_args()
    return check(Path(a.check)) if a.check else backup(a)


if __name__ == "__main__":
    sys.exit(main())
