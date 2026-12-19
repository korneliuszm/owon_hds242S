#!/usr/bin/env python3
"""Soft-float double call sites of the main image, per object file and function (docs/internals.md "Floating point").

    tools/double_sites.py [build_dir]     # default build/; counts calls to libgcc's __aeabi_d*, *2d and d2* helpers
The FPU is single precision only, so every double operation is a library call.
"""
import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

HELPER = re.compile(r"__aeabi_(d(add|sub|mul|div|cmp\w+|2\w+)|f2d|i2d|ui2d|l2d|ul2d)$")
FUNC = re.compile(r"^[0-9a-f]+ <(.+)>:")


def main():
    build = Path(sys.argv[1] if len(sys.argv) > 1 else "build")
    rows, total = [], 0
    for obj in sorted((build / "CMakeFiles" / "app.dir").rglob("*.obj")):
        out = subprocess.run(["arm-none-eabi-objdump", "-dr", "--no-show-raw-insn", str(obj)],
                             capture_output=True, text=True, check=True).stdout
        fn, calls = None, defaultdict(int)
        for line in out.splitlines():
            m = FUNC.match(line)
            if m:
                fn = m.group(1)
            elif ("R_ARM_THM_CALL" in line or "R_ARM_THM_JUMP24" in line) and HELPER.search(line.split()[-1]):
                calls[fn] += 1
        if calls:
            rows.append((sum(calls.values()), obj.name, dict(calls)))
            total += rows[-1][0]
    for n, name, calls in sorted(rows, reverse=True):
        print(n, name.replace(".c.obj", ".c"), calls)
    print("total call sites", total)


main()
