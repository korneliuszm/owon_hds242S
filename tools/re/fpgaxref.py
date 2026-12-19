#!/usr/bin/env python3
"""Static cross-reference of the stock firmware's FPGA register use (HDS25S, V8.8.0).

    python tools/re/fpgaxref.py out/firmware/flash-a.dis.txt --bin out/firmware/gd32f303-flash-a.bin [--reg 0x3c]

The app never hard-codes an FPGA register index: it loads the byte table at 0x08046F50, reads one entry
(ldrb) and passes it to an accessor. This lists every such site: register, table entry, accessor (r16, r16s,
r32, w16, w32, w48), the address, the enclosing function, and the value argument when it is a constant.
Sites whose entry or accessor could not be paired are listed as "?" so nothing is silently dropped.
Works on the fwdis.py listing; prints text, writes nothing.
"""
import argparse
import re
from collections import defaultdict

TBL = 0x08046F50
ACC = {0x80153E2: "r16", 0x80153BE: "r16s", 0x80153CA: "r32", 0x80153EE: "w16", 0x8015440: "w16",
       0x80153FA: "w32", 0x8015418: "w48"}
LINE = re.compile(r"^([0-9A-F]{8})  (\S+)\s*(.*?)\s*(?:; (.*))?$")


def parse(path):
    """Return [(func, addr, mnemonic, operands, note)] in listing order."""
    out, cur = [], None
    for raw in open(path, encoding="latin-1"):
        raw = raw.rstrip("\n")
        if raw.startswith("sub_"):
            cur = int(raw[4:12], 16)
            continue
        m = LINE.match(raw)
        if m and cur is not None:
            out.append((cur, int(m.group(1), 16), m.group(2), m.group(3), m.group(4) or ""))
    return out


def sites(lines, table):
    """Pair each table load with its entry offset and the accessor call that follows."""
    res = []
    for i, (fn, addr, mn, ops, note) in enumerate(lines):
        m0 = re.match(r"=0x([0-9A-F]{8})", note)
        if not m0 or not TBL <= int(m0.group(1), 16) <= TBL + 0xC8:
            continue
        sub = int(m0.group(1), 16) - TBL  # some sites point into the table (per-channel groups)
        base = ops.split(",")[0]
        entry, acc, val, at = None, None, None, addr
        consts = {}
        for fn2, a2, mn2, ops2, note2 in lines[i + 1:i + 40]:
            if fn2 != fn:
                break
            m = re.match(r"(\w+), (.*)", ops2)
            if entry is None and mn2.startswith("ldrb") and m:
                src = m.group(2)
                mm = re.match(r"\[%s(?:, #(0x[0-9a-f]+|\d+))?\]$" % base, src)
                if mm:
                    entry = sub + (int(mm.group(1), 0) if mm.group(1) else 0)
                    continue
                if re.match(r"\[%s, \w+" % base, src) or re.match(r"\[\w+, %s\]" % base, src):
                    entry = "%02X+var" % sub
                    continue
            if m and mn2 in ("movs", "mov", "mov.w", "movw", "mvn") and re.match(r"#-?(0x[0-9a-f]+|\d+)$", m.group(2)):
                consts[m.group(1)] = int(m.group(2)[1:], 0)
            elif m and note2.startswith("=0x"):
                consts[m.group(1)] = int(note2.split()[0][1:], 16)
            elif m and m.group(1) in consts:
                del consts[m.group(1)]
            if mn2 in ("bl", "b.w", "b") and ops2.startswith("#"):
                t = int(ops2[1:], 16)
                if t in ACC:
                    acc, at = ACC[t], a2
                    if acc.startswith("w"):
                        val = consts.get("r1" if acc != "w48" else "r2")
                    break
                if mn2 == "bl":
                    break
        reg = table[entry] if isinstance(entry, int) else None
        res.append((reg, entry, acc, at, fn, val))
    return res


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("listing")
    p.add_argument("--bin", required=True, help="flash dump (base 0x08000000), for the table bytes")
    p.add_argument("--reg", help="only this register index (hex)")
    p.add_argument("--funcs", action="store_true", help="group by function instead of by register")
    a = p.parse_args()
    data = open(a.bin, "rb").read()
    table = data[TBL - 0x08000000:TBL - 0x08000000 + 0x100]
    res = sites(parse(a.listing), table)
    if a.funcs:
        by = defaultdict(list)
        for reg, entry, acc, at, fn, val in res:
            by[fn].append((at, reg, entry, acc, val))
        for fn in sorted(by):
            print("sub_%08X: " % fn + " ".join(
                "%s:%s%s" % ("%02X" % r if r is not None else "?", ac or "?", "=%#x" % v if v is not None else "")
                for _, r, _, ac, v in sorted(by[fn], key=lambda t: t[0])))
        return
    by = defaultdict(list)
    for reg, entry, acc, at, fn, val in res:
        by[reg].append((entry, acc, at, fn, val))
    want = int(a.reg, 16) if a.reg else None
    for reg in sorted(by, key=lambda r: (r is None, r)):
        if want is not None and reg != want:
            continue
        print("reg %s" % ("%02X" % reg if reg is not None else "??"))
        for entry, acc, at, fn, val in sorted(by[reg], key=lambda t: t[2]):
            e = "T[%02X]" % entry if isinstance(entry, int) else "T[%s]" % entry
            v = " value %#x" % val if val is not None else ""
            print("  %s %-4s at %08X in sub_%08X%s" % (e, acc or "?", at, fn, v))


if __name__ == "__main__":
    main()
