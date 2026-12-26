#!/usr/bin/env python3
"""Flash use of a linked image by object file and by symbol, from the linker map.

    tools/size_report.py build/app.map [N]     # top N symbols (default 30) and per-file totals
    tools/size_report.py a.map --diff b.map    # per-file change between two builds
Only sections placed in flash count (.text and .rodata, .data's load image). A SLOW or FAST function (src/hot.h) shows as
.slow.text.<line> or .fast.text.<line>, its line in the file.
"""
import re
import sys
from collections import defaultdict

SEC = re.compile(r"^ (\.(?:(?:slow\.|fast\.)?text|rodata|data|ARM\.exidx|vectors)\S*)\s*$")
ENT = re.compile(r"^ (\.(?:(?:slow\.|fast\.)?text|rodata|data|ARM\.exidx|vectors)\S*)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$")
CONT = re.compile(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$")


def parse(path):
    syms = []  # (size, section, file)
    pending = None
    in_map = False
    for line in open(path, errors="replace"):
        if line.startswith("Linker script and memory map"):
            in_map = True
            continue
        if not in_map:
            continue
        m = SEC.match(line)
        if m:
            pending = m.group(1)
            continue
        m = ENT.match(line)
        if m:
            sec, size, obj = m.group(1), int(m.group(3), 16), m.group(4)
            if size and not m.group(2).startswith("0x2"):
                syms.append((size, sec, obj))
            pending = None
            continue
        if pending:
            m = CONT.match(line)
            if m and int(m.group(2), 16):
                syms.append((int(m.group(2), 16), pending, m.group(3)))
            pending = None
    return syms


def fname(obj):
    obj = obj.split("(")[-1].rstrip(")") if "(" in obj else obj
    return obj.split("/")[-1].replace(".obj", "").replace(".o", "")


def per_file(syms):
    t = defaultdict(int)
    for size, sec, obj in syms:
        t[fname(obj)] += size
    return t


def main():
    a = sys.argv[1:]
    if len(a) >= 3 and a[1] == "--diff":
        x, y = per_file(parse(a[0])), per_file(parse(a[2]))
        rows = sorted(((y.get(k, 0) - x.get(k, 0), k) for k in set(x) | set(y)))
        for d, k in rows:
            if d:
                print(f"{d:+8d}  {k}")
        print(f"{sum(y.values()) - sum(x.values()):+8d}  total")
        return
    n = int(a[1]) if len(a) > 1 else 30
    syms = parse(a[0])
    print("top symbols (size, section, file)")
    for size, sec, obj in sorted(syms, reverse=True)[:n]:
        print(f"{size:8d}  {sec:40s} {fname(obj)}")
    print("\nper file")
    t = per_file(syms)
    for k, v in sorted(t.items(), key=lambda kv: -kv[1])[:40]:
        print(f"{v:8d}  {k}")
    print(f"{sum(t.values()):8d}  total")


main()
