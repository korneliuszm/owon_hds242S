#!/usr/bin/env python3
"""The mapping gateware's balls: number to name, and TD's pin file for them.

Ball numbers 0-26 are the likely bus balls (docs/gateware.md "Stock's I/O table"), the only ones with an output driver;
the rest are inputs. Configuration and JTAG balls are left out. Each ball gets the weak pull of the level stock's
gateware gives it (out/fabric/stock-levels.csv, tools/re/fabric/stocklevels.py; owner, 2026-12-18).
"""
import importlib.util
import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
DB = ROOT / "tools/re/fpgaio-db.json"
TWO_WAY = "A11 A12 A13 A14 B12 B14 B15 B16 C10 C11 C13 C15 C16 E10 E16 F15 D11 D12 D14 D16 E11 E13 E15 F13 F14 G14 H13".split()
NEVER = {"R3"}          # INIT_B, beside the configuration balls the database refuses
HELD = 1                # pinmap_top's pull-only port: balls stock drives that the map leaves out (M14, DOUT)
CONFIG = {"T3", "R11", "T10", "P10", "T2", "R3", "P13"}   # SPI1, PROGRAMN, INITN, DONE: gateware/constraints/README.md


def balls():
    db = json.loads(DB.read_text())
    usable = {b for b in db["balls"] if b not in db["refused"]} - NEVER
    assert set(TWO_WAY) <= usable and len(set(TWO_WAY)) == 27
    return TWO_WAY + sorted(usable - set(TWO_WAY), key=lambda b: (b[0], int(b[1:])))


def gw_build():
    spec = importlib.util.spec_from_file_location("gw_build", ROOT / "tools/gw_build.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def pulls(levels):
    """(pull of each ball in balls()' order, faults) from stock's levels ({ball: row}, gw_build.read_levels). A ball
    stock doesn't use keeps the pull-up it has under stock. The bus balls must be pulled up: src/pinmap.c takes
    all-ones on the data lines for silence, so stock holding one otherwise means the trace and the map disagree."""
    gw = gw_build()
    out, bad = [], []
    for i, b in enumerate(balls()):
        row = levels.get(b)
        pull = gw.stock_pull(row) if row else "PULLUP"
        if pull is None:
            bad.append(f"{b}: no pull for stock's level {row['level']!r} ({row['how']})")
        elif i < 27 and pull != "PULLUP":
            bad.append(f"{b}: a likely bus ball, but stock gives it {pull} rather than a pull-up")
        out.append(pull)
    have, db = set(balls()), json.loads(DB.read_text())
    traced = {line.split(",")[0] for line in (ROOT / "gateware/constraints/balls.csv").read_text().splitlines()[1:]}
    bad += [f"{b}: a traced ball (constraints/balls.csv) with no levels row" for b in sorted(traced - set(levels))]
    for b in held(levels):
        if b in CONFIG or "dedicate" in db["refused"].get(b, []):
            bad.append(f"{b}: stock gives it {levels[b]['level']}, but it is a configuration or JTAG ball")
    if len(held(levels)) != HELD:
        bad.append(f"{len(held(levels))} balls stock holds that the map leaves out ({' '.join(held(levels))}), "
                   f"not {HELD}: pinmap_top's held port and HELD change together")
    return out, bad


def held(levels):
    """Balls stock holds other than pulled up that the map leaves out: they get pinmap_top's pull-only port."""
    gw, have = gw_build(), set(balls())
    return sorted(b for b, r in levels.items() if b not in have and gw.stock_pull(r) != "PULLUP")


def pin_file(pull, levels):
    """Every ball 3.3 V with its weak pull (pulls()' list), and the held ones with stock's."""
    gw = gw_build()
    names = [f"bus[{i}]" for i in range(27)] + [f"other[{i}]" for i in range(len(balls()) - 27)]
    held_ = [("held" if HELD == 1 else f"held[{i}]", b, gw.stock_pull(levels[b])) for i, b in enumerate(held(levels))]
    return "".join(f"set_pin_assignment {{ {n} }} {{ LOCATION = {b}; IOSTANDARD = LVCMOS33; PULLTYPE = {p}; }}\n"
                   for n, b, p in [*zip(names, balls(), pull), *held_])


def rests(pull):
    """What the simulation's board holds each ball at when nothing drives it: U pulled up, D down, F floating."""
    return "".join({"PULLUP": "U", "PULLDOWN": "D"}.get(p, "F") for p in pull)


if __name__ == "__main__":
    for i, b in enumerate(balls()):
        print(i, b)
