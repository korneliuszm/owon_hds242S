#!/usr/bin/env python3
"""A COLD_RODATA file (ld/app.ld.in) that also has fast code: each of its constants that went past the fast flash must be
on the list below, else busy code may read it slowly without anyone noticing. Strings are not looked at (log lines).

    tools/check_cold_rodata.py build/app.map      # run after every link of the main image (CMakeLists.txt)
A new constant fails here: name it in HOT_PINS (ld/app.ld.in), or here if only rarely run code reads it.
"""
import re
import sys

import flash_zones

RARE = {  # file: constants only its rare code reads
    "lcd": ("panel_setup", "palette"),  # lcd_init
    "main": ("",),  # usb_start's drive configuration, at boot (unnamed: .rodata itself)
    "scope_hw_stock": ("boot_defaults",),  # stock_init
    "fpga_bench": ("names",),  # log lines of a bench hold
    "shots": ("ph", "text"),  # SHOT:STATus?, the toast after a save
    "gateware": ("auto_hw", "hw"),  # handed over by pointer: gwauto's steps and :SYSTem:GATEware:*
    "gwfault": ("text_gone", "text_again"),  # the box after a lost FPGA
    "model": ("boards",),  # at boot
    "sinc": ("sinc_coef",),  # only where no pass shows the view yet (sinc.c)
}


def missing(path: str) -> list[str]:
    """What sits past _fast_end though its file has fast code and RARE doesn't name it."""
    end = flash_zones.fast_end(path)
    secs = flash_zones.parse(path)
    # .text alone: a COLD_FILES file with one FAST poll has only .fast.text here
    busy = {obj for at, _, sec, obj in secs if at < end and sec.startswith(".text")}
    out = []
    for at, size, sec, obj in secs:
        if at < end or obj not in busy or not sec.startswith(".rodata") or re.search(r"\.str\d", sec):
            continue
        name = re.sub(r"\.\d+$", "", sec.removeprefix(".rodata").removeprefix("."))
        file = obj.split("/")[-1].split(".")[0]
        if name not in RARE.get(file, ()):
            out.append(f"{file}.c: {name or '(unnamed constants)'}, {size} B")
    return out


def main() -> int:
    bad = missing(sys.argv[1])
    for b in bad:
        print(f"past the fast flash, in a file with fast code: {b}", file=sys.stderr)
    if bad:
        print("name them in HOT_PINS (ld/app.ld.in), or in RARE (tools/check_cold_rodata.py) if only rare code reads them",
              file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
