#!/usr/bin/env python3
"""Checks that nothing repeats the flash layout out of step with src/layout.h: the linker scripts take it from the
header (no addresses of their own), and tools/re/mcuflash.py, tools/oscupdate.py and the browser flasher
(flasher/src/fw/update.ts, flasher/src/swd/gd32.ts; the only other copies) agree on every constant of layout.h they share by name,
and the two updaters name its LAYOUT_NUMBER. Also the USART0 rate: src/uart_baud.h and the bridge's
bridge/main/link_baud.h must be the same, one both clocks make within 0.3 %.

    tools/check_layout.py
"""
import ast
import os
import re
import sys
from pathlib import Path

import oslayout as L

ROOT = Path(__file__).resolve().parent.parent


def assignments(path: Path) -> dict:
    """Module-level NAME = value (and tuple) assignments of upper-case names, evaluated in order."""
    ns: dict = {}
    board = os.environ.get("FREEHDS_BOARD", "HDS25S")
    body = list(ast.parse(path.read_text()).body)
    while body:
        node = body.pop(0)
        if isinstance(node, ast.If):  # `if BOARD == "...":` branches (mcuflash.py): the board's own
            src = ast.unparse(node.test)
            if "BOARD ==" in src:
                body[:0] = node.body if f"'{board}'" in src or f'"{board}"' in src else node.orelse
            continue
        if not isinstance(node, ast.Assign):
            continue
        try:
            value = eval(compile(ast.Expression(node.value), str(path), "eval"), {"__builtins__": {}}, ns)  # noqa: S307
        except Exception:
            continue
        for target in node.targets:
            names = target.elts if isinstance(target, ast.Tuple) else [target]
            values = value if isinstance(target, ast.Tuple) else [value]
            for n, v in zip(names, values):
                if isinstance(n, ast.Name) and n.id.isupper():
                    ns[n.id] = v
    return ns


def main() -> int:
    bad = 0
    layout = {k: v for k, v in L.parse().items() if k.isupper()}
    for name in ("app", "loader", "stage0"):
        text = (ROOT / "ld" / f"{name}.ld.in").read_text()
        code = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
        if '#include "layout.h"' not in code or re.search(r"0x0[0-9A-Fa-f]{7}\b", code):
            print(f"ld/{name}.ld.in: must take its addresses from layout.h")
            bad += 1
    copies = [("tools/re/mcuflash.py", ROOT / "tools" / "re" / "mcuflash.py"),
              ("tools/oscupdate.py", ROOT / "tools" / "oscupdate.py")]
    for fname, path in copies:
        theirs = assignments(path)
        shared = sorted(set(theirs) & set(layout))
        if not shared:
            print(f"{fname}: shares no layout constant (expected some)")
            bad += 1
        for k in shared:
            if theirs[k] != layout[k]:
                print(f"{fname}: {k} = {theirs[k]:#x}, layout.h says {layout[k]:#x}")
                bad += 1
        print(f"{fname}: {len(shared)} constants agree" if shared else "")
    # The updaters refuse a loader of another layout by its number: both must name the one layout.h gives
    for fname, names in (("tools/oscupdate.py", assignments(ROOT / "tools" / "oscupdate.py")),
                         ("flasher/src/fw/update.ts", dict(re.findall(r"^export const (LAYOUT_NUMBER) = (\d+);",
                                                                    (ROOT / "flasher/src/fw/update.ts").read_text(), re.M)))):
        if str(names.get("LAYOUT_NUMBER")) != str(layout["LAYOUT_NUMBER"]):
            print(f"{fname}: LAYOUT_NUMBER {names.get('LAYOUT_NUMBER')}, layout.h says {layout['LAYOUT_NUMBER']}")
            bad += 1
    # The browser flasher's USB updater and SWD installer (TypeScript): `export const NAME = <number>;`
    for ts, least in (("flasher/src/fw/update.ts", 5), ("flasher/src/swd/gd32.ts", 20)):
        if os.environ.get("FREEHDS_BOARD", "HDS25S") != "HDS25S":  # the flasher serves the HDS25S layout only; on
            print(f"{ts}: not ported to this board (it refuses the unit: no model at its record address)")
            continue  # another board its record read finds no model, so it refuses the unit
        theirs = {m[1]: int(m[2], 0) for m in re.finditer(r"^export const ([A-Z0-9_]+) = (0x[0-9a-fA-F]+|\d+);",
                                                          (ROOT / ts).read_text(), re.M)}
        shared = sorted(set(theirs) & set(layout))
        if len(shared) < least:
            print(f"{ts}: shares {len(shared)} layout constants (expected {least})")
            bad += 1
        for k in shared:
            if theirs[k] != layout[k]:
                print(f"{ts}: {k} = {theirs[k]:#x}, layout.h says {layout[k]:#x}")
                bad += 1
        print(f"{ts}: {len(shared)} constants agree")
    # The boards the two SWD installers accept: one rule
    res = [re.search(r'^(?:export const )?MODEL_RE = "([^"]+)"', (ROOT / f).read_text(), re.M)
           for f in ("tools/re/mcuflash.py", "flasher/src/swd/gd32.ts")]
    if not all(res) or res[0][1] != res[1][1]:
        print("MODEL_RE: mcuflash.py and gd32.ts differ")
        bad += 1
    # The USART0 rate: one constant on each side of the link, which must agree
    mine = re.search(r"#define\s+UART_LINK_BAUD\s+(\d+)U", (ROOT / "src" / "uart_baud.h").read_text())
    theirs = re.search(r"#define\s+LINK_BAUD\s+(\d+)", (ROOT / "bridge" / "main" / "link_baud.h").read_text())
    if not mine or not theirs or mine[1] != theirs[1]:
        print(f"UART rate: uart_baud.h {mine and mine[1]}, link_baud.h {theirs and theirs[1]}")
        bad += 1
    else:
        baud = int(mine[1])
        # the GD32 divides 120 MHz in 1/16 steps, the C3 40 MHz with a 4-bit fraction: both within 0.3 %
        for clk_hz, name in ((120_000_000, "GD32"), (40_000_000, "C3")):
            div = round(clk_hz / baud * 16) / 16
            if abs(clk_hz / div - baud) / baud >= 0.003:
                print(f"UART rate {baud}: the {name} is off by more than 0.3 %")
                bad += 1
        print(f"UART rate: {baud} baud on both sides")
    print("layout: OK" if not bad else "layout: MISMATCH")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
