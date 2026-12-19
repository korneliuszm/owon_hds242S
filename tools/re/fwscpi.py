#!/usr/bin/env python3
"""Rebuild the SCPI command tree from the registration calls in a fwdis.py listing.

    python fwscpi.py LISTING [--hook 08028090] [--func 0801D634]

The firmware registers each keyword with hook(parent, name, set_fn, query_fn), which returns the new node;
this replays the calls with a small register model and prints one line per full command path.
"""
import argparse
import re

from fwfuncs import parse


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("listing")
    p.add_argument("--hook", default="08028090")
    p.add_argument("--func", default="0801D634")
    p.add_argument("--bin", help="flash dump, to resolve `subw rX, pc, #n` string addresses")
    a = p.parse_args()
    funcs, _ = parse(a.listing)
    hook = hex(int(a.hook, 16))
    body = funcs[int(a.func, 16)]
    data = open(a.bin, "rb").read() if a.bin else None
    regs, nodes, n, skip_to = {}, {}, 0, None
    for addr, mn, ops, note in body:
        if skip_to is not None:
            if addr != skip_to:
                continue  # literal pool jumped over by an unconditional branch
            skip_to = None
        if mn in ("b", "b.w") and ops.startswith("#"):
            skip_to = int(ops[1:], 16)
            continue
        m = re.match(r"(r\d+|sb|sl|fp|ip), (.*)", ops)
        sub = re.match(r"(r\d+), pc, #(0x[0-9a-f]+|\d+)$", ops)
        if mn == "subw" and sub and data:
            s = ((addr + 4) & ~3) - int(sub.group(2), 0) - 0x08000000
            regs[sub.group(1)] = data[s:data.index(b"\0", s)].decode("latin-1")
            continue
        if mn == "bl":
            if ops.lstrip("#") == hook:
                parent = regs.get("r0")
                name = regs.get("r1", "?")
                n += 1
                path = (nodes[parent] + ":" if parent in nodes else "") + name
                nodes[f"node{n}"] = path
                fmt = lambda v: v[2:] if isinstance(v, str) and v.startswith("0x") else "-"
                print(f"{path:40s} set={fmt(regs.get('r2'))} query={fmt(regs.get('r3'))}  @{addr:08X}")
                regs = {k: v for k, v in regs.items() if k not in ("r1", "r2", "r3", "ip")}
                regs["r0"] = f"node{n}"
            else:
                regs = {k: v for k, v in regs.items() if k not in ("r0", "r1", "r2", "r3", "ip")}
            continue
        if not m:
            continue
        dst, src = m.groups()
        if note.startswith("="):
            s = re.search(r'"(.*)"', note)
            regs[dst] = s.group(1) if mn.startswith("adr") and s else "0x" + note[3:11]
        elif mn.startswith("mov") and src in regs:
            regs[dst] = regs[src]
        elif mn.startswith("mov") and re.fullmatch(r"#(0x)?0", src):
            regs[dst] = "0x00000000"
        elif mn.startswith("ldr") and "[sp" in src:
            regs.pop(dst, None)
        elif not mn.startswith(("str", "cmp", "tst")):
            regs.pop(dst, None)


if __name__ == "__main__":
    main()
