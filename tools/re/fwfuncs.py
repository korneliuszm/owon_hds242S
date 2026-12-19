#!/usr/bin/env python3
"""Per-function summary of a fwdis.py listing: peripherals, strings and callees each function touches.

    python fwfuncs.py LISTING [--grep REGEX] [--callers ADDR]

--grep keeps functions whose summary matches REGEX; --callers lists the call sites of ADDR (hex) together
with the r0-r3 constants loaded just before each call (to decode library calls such as gpio_init).
"""
import argparse
import re
from collections import defaultdict

LINE = re.compile(r"^([0-9A-F]{8})  (\S+)\s*(.*?)\s*(?:; (.*))?$")


def parse(path):
    funcs, order, cur = {}, [], None
    for raw in open(path, encoding="latin-1"):
        raw = raw.rstrip("\n")
        if raw.startswith("sub_"):
            cur = int(raw[4:12], 16)
            funcs[cur] = []
            order.append(cur)
            continue
        m = LINE.match(raw)
        if m and cur is not None:
            funcs[cur].append((int(m.group(1), 16), m.group(2), m.group(3), m.group(4) or ""))
    return funcs, order


def summary(body):
    per, strs, calls = set(), [], []
    for _, mn, ops, note in body:
        for p in re.findall(r"\b([A-Z][A-Z0-9_]+\??)\+[0-9A-F]+", note):
            if not p.startswith("EXMC_BANK0_R") and p != "EXMC_BANK1":
                per.add(p)
        s = re.search(r'"(.*)"', note)
        if s and len(s.group(1)) >= 3:
            strs.append(s.group(1))
        if mn == "bl":
            calls.append(ops.lstrip("#"))
        if "#0x60000000" in ops:
            per.add("EXMC_BANK0" if mn.startswith("mov") else "EXMC_REG")
    return per, strs, calls


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("listing")
    p.add_argument("--grep")
    p.add_argument("--callers")
    a = p.parse_args()
    funcs, order = parse(a.listing)
    if a.callers:
        target = hex(int(a.callers, 16))
        for f in order:
            body = funcs[f]
            for i, (addr, mn, ops, note) in enumerate(body):
                if mn == "bl" and ops.lstrip("#") == target:
                    regs = {}
                    for _, mn2, ops2, note2 in body[max(0, i - 8):i]:
                        m = re.match(r"(r[0-3]), (.*)", ops2)
                        if not m:
                            continue
                        val = note2.split()[0] if note2.startswith("=") else m.group(2)
                        if "GPIO" in note2 or "USART" in note2 or "SPI" in note2 or "UART" in note2:
                            val = note2.split()[1]
                        regs[m.group(1)] = val
                    args = " ".join(f"{r}={regs[r]}" for r in ("r0", "r1", "r2", "r3") if r in regs)
                    print(f"{addr:08X} in sub_{f:08X}: {args}")
        return
    for f in order:
        per, strs, calls = summary(funcs[f])
        text = f"sub_{f:08X} [{len(funcs[f])}] periph={','.join(sorted(per))} calls={len(calls)} " + \
            " | ".join(strs[:6])
        if not a.grep or re.search(a.grep, text):
            print(text)


if __name__ == "__main__":
    main()
