#!/usr/bin/env python3
"""Which code and constants of the main image sit past the GD32F303's zero-wait flash (the first 256 KB).

    tools/flash_zones.py build/app.map [N]     # N biggest input sections beyond the boundary (default 40)
The boundary is FLASH_BASE + 256 KB (GD32F30x User Manual 2.1: no waiting in the first 256 KB, a long delay beyond;
datasheet table 4-21: 1 hclk to read the code area, 56 to 4176 the data area). Sizes are input sections of the map.
"""
import re
import sys
from collections import defaultdict
from pathlib import Path

BOUNDARY = 0x08040000
SEC = re.compile(r"^ (\.\S+)\s*$")
ENT = re.compile(r"^ (\.\S+)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$")
CONT = re.compile(r"^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$")


def parse(path):
    out = []  # (addr, size, section, object)
    pending = None
    in_map = False
    for line in Path(path).read_text(errors="replace").splitlines():
        if line.startswith("Linker script and memory map"):
            in_map = True
            continue
        if not in_map:
            continue
        m = ENT.match(line)
        if m:
            out.append((int(m.group(2), 16), int(m.group(3), 16), m.group(1), m.group(4)))
            pending = None
            continue
        m = SEC.match(line)
        if m:
            pending = m.group(1)
            continue
        if pending:
            m = CONT.match(line)
            if m:
                out.append((int(m.group(1), 16), int(m.group(2), 16), pending, m.group(3)))
            pending = None
    return [e for e in out if 0x08000000 <= e[0] < 0x08100000 and e[1]]


def fast_end(path) -> int:
    return int(re.search(r"0x([0-9a-f]+)\s+_fast_end = ", Path(path).read_text(errors="replace")).group(1), 16)


def main():
    a = sys.argv[1:]
    secs = parse(a[0])
    n = int(a[1]) if len(a) > 1 else 40
    low = sum(min(s, max(0, BOUNDARY - ad)) for ad, s, _, _ in secs)
    high = sum(s for ad, s, _, _ in secs) - low
    end = fast_end(a[0])
    print(f"free for hot code and constants: {BOUNDARY - end} B (_fast_end 0x{end:08X})")
    print(f"image {low + high} B: {low} B below 0x{BOUNDARY:08X}, {high} B beyond")
    beyond = [e for e in secs if e[0] + e[1] > BOUNDARY]
    by_file = defaultdict(int)
    for ad, s, sec, obj in beyond:
        by_file[obj.split("/")[-1].split("(")[0].replace(".obj", "")] += min(s, ad + s - BOUNDARY)
    print("\nbeyond, by object:")
    for f, s in sorted(by_file.items(), key=lambda x: -x[1])[:25]:
        print(f"  {s:7d}  {f}")
    print(f"\nbiggest {n} sections beyond:")
    for ad, s, sec, obj in sorted(beyond, key=lambda e: -e[1])[:n]:
        print(f"  0x{ad:08X} {s:6d}  {sec}  {obj.split('/')[-1]}")


if __name__ == "__main__":
    main()
