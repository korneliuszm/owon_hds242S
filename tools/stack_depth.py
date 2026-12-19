#!/usr/bin/env python3
"""Deepest stack of the direct call graph of a linked image, from its disassembly and the -fstack-usage files.

    tools/stack_depth.py build/app.elf [-n 12]
Calls through function pointers (SCPI handlers, menu ops) are not followed: add the largest handler frames by
hand (the report lists the biggest frames). For comparing two builds of one source, not an absolute bound.
"""
import argparse
import pathlib
import re
import subprocess
import sys

HEAD = re.compile(r"^[0-9a-f]+ <(\S+)>:$")
CALL = re.compile(r"\s(?:bl|b\.w|b\.n|b)\s+[0-9a-f]+ <([^>+]+)(?:\+0x[0-9a-f]+)?>")
SUFFIX = re.compile(r"(\.(?:constprop|isra|part|lto_priv|cold)(?:\.\d+)?)+$")


def frames(build: pathlib.Path) -> dict[str, int]:
    su: dict[str, int] = {}
    for f in build.rglob("*.su"):
        for line in f.read_text().splitlines():
            parts = line.split("\t")
            if len(parts) < 2:
                continue
            name = parts[0].split(":")[-1]
            su[name] = max(su.get(name, 0), int(parts[1]))
    return su


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("elf", type=pathlib.Path)
    ap.add_argument("-n", type=int, default=12)
    a = ap.parse_args()
    su = frames(a.elf.parent)
    dis = subprocess.run(["arm-none-eabi-objdump", "-d", "--no-show-raw-insn", str(a.elf)], capture_output=True,
                         text=True, check=True).stdout
    calls: dict[str, set[str]] = {}
    cur = None
    for line in dis.splitlines():
        m = HEAD.match(line)
        if m:
            cur = m.group(1)
            calls.setdefault(cur, set())
        elif cur:
            m = CALL.search(line)
            if m and m.group(1) != cur:
                calls[cur].add(m.group(1))

    def own(fn: str) -> int:
        return su.get(fn, su.get(SUFFIX.sub("", fn), 0))

    memo: dict[str, tuple[int, str]] = {}

    def depth(fn: str, seen: tuple = ()) -> tuple[int, str]:
        if fn in memo:
            return memo[fn]
        if fn in seen:
            return (0, "")
        best = (0, "")
        for c in calls.get(fn, ()):
            d = depth(c, seen + (fn,))
            if d[0] > best[0]:
                best = (d[0], c + (" > " + d[1] if d[1] else ""))
        memo[fn] = (own(fn) + best[0], best[1])
        return memo[fn]

    roots = ["main"] + sorted(f for f in calls if f.endswith(("_IRQHandler", "_Handler")))
    for r in roots:
        d = depth(r)
        print(f"{d[0]:6d}  {r} > {d[1]}"[:200])
    print("\nbiggest frames:", ", ".join(f"{k} {v}" for k, v in sorted(su.items(), key=lambda kv: -kv[1])[:a.n]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
