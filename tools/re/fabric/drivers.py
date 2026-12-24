#!/usr/bin/env python3
"""What an image of ours can drive: proven from the bitstream before it is loaded (offline).

    python3 tools/re/fabric/drivers.py IMAGE [MAP]      # MAP: out/fabric/fabric-map.json

Every ball is an input or unused but the outputs of the groups open so far (OPENED) and the MCU's 16 data balls. Each
data ball's output enable is plain logic of NE (D14) and NOE (E15) alone, on only while both are low. With no register
in between, no clock, reset or state of ours can make it drive at another time. The enable drives at 1, as stock's does
(its 63 read indexes are the 1s of its table). It stands in for the warm check, which the owner ended (2026-12-19;
docs/gateware-bench.md rule 5). tools/gw_build.py runs it on each stage's image and leaves none that fails;
tools/gateware.py write runs it again.
"""
import csv
import pathlib
import sys

import fabric
import trace

ROOT = pathlib.Path(__file__).resolve().parents[3]
MAP = ROOT / "out/fabric/fabric-map.json"
NE, NOE = "D14", "E15"
# Outputs an image may drive beside the bus's data: the groups that passed their bench stage and the one under test
# (owner, 2026-12-19; AGENTS.md). Grows by one group a stage, with gateware/rtl/fh_bench_top.v.
# Stage 3: the panel, then the buzzer, probe compensation and meter. Stage 4: the ADC's clocks, then the front end's
# lines but the relays. Stages 5 to 7, one image: the relays and the ADC's routing, then the generator
OPENED = ("lcd_clk", "lcd_hsync", "lcd_vsync", "lcd_de", "lcd_rgb", "lcd_reset", "lcd_cs", "lcd_scl", "lcd_sda",
          "backlight", "buzzer", "probe_comp", "meter", "adc_clk_a", "adc_clk_b",
          "fe_gain", "fe_dc", "fe_bwl", "fe_pos", "fe_att", "adc_route",
          "dac_d", "dac_clk", "gen_off", "gen_range", "gen_offset")


def signal_balls(names):
    """The balls of balls.csv where stock drives one of these signals out (names without index)."""
    with open(ROOT / "gateware/constraints/balls.csv") as f:
        return {r["ball"] for r in csv.DictReader(f) if r["direction"] == "out" and r["signal"].split("[")[0] in names}


def enable_fault(names, table):
    """What is wrong with a data ball's enable, or None: the balls its logic reads (None: a register, a block), and its
    table, names[0] the highest bit."""
    if None in names:
        return "its enable hangs on more than the bus's balls (a register or a block)"
    if sorted(names) != [NE, NOE]:
        return f"its enable reads {' '.join(sorted(names)) or 'nothing'}, not {NE} and {NOE} alone"
    if table != [1, 0, 0, 0]:
        return f"its enable is {table} over {' '.join(names)}, not 1 only while both are low"
    return None


def pad_fault(r):
    """What is wrong with a data ball's pad (fpgaio.decode), or None: its enable drives at 1 (place 6 of the pad's
    pattern, TD's TSINV: set in V8 and in every tri-state design of ours, clear for one that drives at 0) and passes no
    register of the pad."""
    if r["pattern"]["pad"][6] != "1":
        return "its enable drives at 0: it would drive whenever it isn't read"
    if r["reg"]["treg"] != ["NONE"]:
        return "its enable passes a register"
    return None


def enable_wire(x, y, pad):
    """The wire of a left or bottom pad's output enable (`ts`), which the chip map lacks on the bottom edge: as TD's
    netlists of three tri-state designs of our own have it, for all 16 data balls (2026-12-19). x = 0: the left edge."""
    if pad > 1:
        x, y = (x, y - 1) if x == 0 else (x + 1, y)
    return x, y, "c%d" % (pad in (1, 2))


def faults(image, db_path=MAP, out=()):
    """What in the image could drive a ball but the bus's data in a read and the outputs out; [] when nothing can."""
    t = trace.Trace.__new__(trace.Trace)        # its readings without its search for stock's registers
    db = fabric.load(db_path)
    t.n = fabric.Net(fabric.Image(image, db, None), db)
    t.balls = trace.fpgaio.decode(t.n.im.bits, trace.fpgaio.load_db())
    t.at = {trace.pad_tile(r["site"]): b for b, r in t.balls.items()}
    bad = [f"{b}: {r['direction']}, not one that may drive" for b, r in sorted(t.balls.items())
           if r["direction"] not in ("in", "unused") and b not in trace.DATA
           and not (b in out and r["direction"] == "out")]
    for b in trace.DATA:
        if t.balls[b]["direction"] != "in/out":
            bad.append(f"{b}: {t.balls[b]['direction']}, not in/out")
            continue
        wire = t.n.src(*enable_wire(*trace.pad_tile(t.balls[b]["site"])))
        leaf, table = t.n.table(wire)
        why = pad_fault(t.balls[b]) or enable_fault([t.ball(c) for c in leaf], table)
        t.n.unset = 0           # an input with nothing found on it may not matter either way
        if not why and t.n.table(wire)[1] != table:
            why = "its enable hangs on a wire whose source isn't known"
        t.n.unset = 1
        if why:
            bad.append(f"{b}: {why}")
    return bad


def main():
    if len(sys.argv) not in (2, 3):
        raise SystemExit(__doc__)
    bad = faults(*sys.argv[1:], out=signal_balls(OPENED))
    for line in bad:
        print("  " + line)
    if bad:
        raise SystemExit("STOP: this image could drive more than the open groups and the bus's data in a read: "
                         "don't load it")
    print("SAME: only the open groups' outputs can drive, and the 16 data balls only while NE and NOE are low: "
          + sys.argv[1])


if __name__ == "__main__":
    main()
