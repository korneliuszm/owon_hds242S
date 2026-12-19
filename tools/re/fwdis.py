#!/usr/bin/env python3
"""Annotated Thumb-2 disassembly of the GD32F303 flash dump (linear sweep, capstone).

    uv run --with capstone python fwdis.py [--from A] [--to B] [-o FILE]

Literal loads show their value, the string or peripheral register it points at, and stores/loads through a
register holding a known peripheral base are named. BL targets get `sub_XXXXXXXX:` labels. Output is bulk
(Owon's code): write it to out/firmware/, never to git.
"""
import argparse
import re
import struct
import sys
from pathlib import Path

import capstone
from capstone import arm

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fwscan import BASE, DEFAULT_BIN, name_of  # noqa: E402


def cstring(d, addr):
    off = addr - BASE
    if not 0 <= off < len(d):
        return None
    end = d.find(b"\0", off, off + 120)
    s = d[off:end if end > 0 else off + 120]
    if len(s) >= 2 and re.fullmatch(rb"[\x20-\x7e\t\r\n\xb0-\xff]+", s):
        return s.decode("latin-1").replace("\n", "\\n").replace("\r", "\\r")[:60]
    return None


def describe(d, v):
    n = name_of(v)
    if n:
        return f"{n[0]}+{n[1]:X}"
    s = cstring(d, v) if BASE <= v < BASE + len(d) else None
    if s:
        return f'"{s}"'
    return None


def sweep(md, d, lo, hi):
    off = lo - BASE
    while off < hi - BASE:
        got = False
        for ins in md.disasm(d[off:hi - BASE], BASE + off):
            got = True
            yield ins
            off = ins.address + ins.size - BASE
        if not got or off < hi - BASE:
            yield None  # undecodable halfword
            off += 2


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--bin", default=DEFAULT_BIN)
    p.add_argument("--from", dest="from_", type=lambda x: int(x, 16), default=BASE)
    p.add_argument("--to", type=lambda x: int(x, 16), default=BASE + 0x80000)
    p.add_argument("-o", "--out")
    a = p.parse_args()
    d = Path(a.bin).read_bytes()
    md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB | capstone.CS_MODE_MCLASS)
    md.detail = True
    md.skipdata = False

    calls = set()
    for ins in sweep(md, d, a.from_, a.to):
        if ins is not None and ins.mnemonic == "bl" and ins.operands[0].type == arm.ARM_OP_IMM:
            calls.add(ins.operands[0].imm)

    out = open(a.out, "w") if a.out else sys.stdout
    regs = {}
    for ins in sweep(md, d, a.from_, a.to):
        if ins is None:
            regs.clear()
            continue
        if ins.address in calls:
            print(f"\nsub_{ins.address:08X}:", file=out)
            regs.clear()
        note = ""
        ops = ins.operands
        if ins.mnemonic.startswith("ldr") and len(ops) == 2 and ops[1].type == arm.ARM_OP_MEM \
                and ops[1].mem.base == arm.ARM_REG_PC:
            lit = ((ins.address + 4) & ~3) + ops[1].mem.disp
            if 0 <= lit - BASE <= len(d) - 4:
                v = struct.unpack_from("<I", d, lit - BASE)[0]
                regs[ops[0].reg] = v
                desc = describe(d, v)
                note = f"=0x{v:08X}" + (f" {desc}" if desc else "")
        elif ins.mnemonic in ("movw", "mov.w", "movs", "mov") and len(ops) == 2 and ops[1].type == arm.ARM_OP_IMM:
            regs[ops[0].reg] = ops[1].imm & 0xFFFFFFFF
        elif ins.mnemonic == "movt" and ops[0].reg in regs:
            v = (regs[ops[0].reg] & 0xFFFF) | (ops[1].imm << 16)
            regs[ops[0].reg] = v
            desc = describe(d, v)
            note = f"=0x{v:08X}" + (f" {desc}" if desc else "")
        elif ins.mnemonic in ("add", "adds", "add.w", "adr", "adr.w") and len(ops) >= 2 \
                and ops[-1].type == arm.ARM_OP_IMM and ins.mnemonic.startswith("adr"):
            v = ((ins.address + 4) & ~3) + ops[-1].imm
            desc = describe(d, v)
            note = f"=0x{v:08X}" + (f" {desc}" if desc else "")
        elif (ins.mnemonic.startswith("str") or ins.mnemonic.startswith("ldr")) and len(ops) >= 2 \
                and ops[1].type == arm.ARM_OP_MEM and ops[1].mem.base in regs:
            v = (regs[ops[1].mem.base] + ops[1].mem.disp) & 0xFFFFFFFF
            n = name_of(v)
            if n:
                note = f"[{n[0]}+{n[1]:X}]"
        elif ins.mnemonic in ("bl", "b", "b.w", "bx", "pop", "pop.w") or ins.mnemonic.startswith("b"):
            pass
        # a write to a tracked register (other than through the cases above) invalidates it
        if not note.startswith("=") and ops and ops[0].type == arm.ARM_OP_REG and ops[0].access & capstone.CS_AC_WRITE \
                and not (ins.mnemonic.startswith("str") or ins.mnemonic.startswith("cmp") or ins.mnemonic.startswith("tst")):
            if not (ins.mnemonic in ("movw", "mov.w", "movs", "mov") and len(ops) == 2 and ops[1].type == arm.ARM_OP_IMM):
                regs.pop(ops[0].reg, None)
        if ins.mnemonic in ("bl", "blx"):
            for r in (arm.ARM_REG_R0, arm.ARM_REG_R1, arm.ARM_REG_R2, arm.ARM_REG_R3, arm.ARM_REG_R12):
                regs.pop(r, None)
        line = f"{ins.address:08X}  {ins.mnemonic:8s} {ins.op_str}"
        print(f"{line:60s} ; {note}" if note else line, file=out)


if __name__ == "__main__":
    sys.exit(main())
