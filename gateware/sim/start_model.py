"""fh_top's state from configuration, with no MCU write (package G, docs/gateware-plan.md), for tb_start: every register
of fh_regs.vh against the start value in docs/gateware-registers.md's table, and every output ball's levels against
the ones stock's gateware gives it (out/fabric/stock-levels.csv, tools/re/fabric/stocklevels.py; Owon's, not in git).

The table's Reset column: empty for no fixed value (not compared); a value in hex (`8000`), decimal (12) or "N ms" (in
clocks of 8 ns); one value per index ("0, `8000`"); or one value for a row of indexes, which is split across them low
word first unless it says "each".
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
DOC = ROOT / "docs/gateware-registers.md"
REGS = ROOT / "gateware/rtl/fh_regs.vh"
LEVELS = ROOT / "out/fabric/stock-levels.csv"
CLOCK_NS = 8

# Ports whose levels may differ from stock's, each with its reason and all its bits; any other difference fails
ACCEPTED = {
    "lcd_rgb": "the panel's pixel data: ours shows the frame store, whose contents configuration doesn't set, and "
               "stocklevels.py doesn't run stock's RAM; no hazard on a data line",
    "gen_off": "stock's off state from configuration on, high as after its `B8` = 1 (docs/gateware-plan.md, Gen Out)",
    "gen_range": "`54` at stock's 1 Vpp value from configuration on, where stock waits for its firmware's write",
    "gen_offset": "`56` at the code for 0 V from configuration on: Gen Out stands at 0 V, not stock's +3.5 V",
}


def vh_indexes(text=None):
    """{index: name} of fh_regs.vh's R_ defines."""
    text = REGS.read_text() if text is None else text
    return {int(i, 16): n for n, i in re.findall(r"^`define\s+R_(\w+)\s+8'h([0-9A-Fa-f]{2})", text, re.M)}


def _indexes(cell):
    """The indexes of a table row's first cell: `06`, `07` or `80`-`82`."""
    out = []
    for lo, hi in re.findall(r"`([0-9A-F]{2})`(?:-`([0-9A-F]{2})`)?", cell):
        out += range(int(lo, 16), int(hi or lo, 16) + 1)
    return out


FEATURES_LESS = 0           # the doc's bits a trial form lacks (run.py --i2c, --orders)


def _value(text):
    text = text.strip()
    if m := re.fullmatch(r"`([0-9A-Fa-f]{1,8})`", text):
        return int(m[1], 16)
    if m := re.fullmatch(r"(\d+) ms", text):
        return int(m[1]) * 1_000_000 // CLOCK_NS
    if re.fullmatch(r"\d+", text):
        return int(text)
    raise ValueError(f"start value {text!r} not understood")


def doc_starts(text=None):
    """{index: (name, start value or None)} of the doc's register table."""
    text = DOC.read_text() if text is None else text
    table = text[text.index("## Registers"):]
    table = table[:table.index("\n## ", 1)]
    out = {}
    for line in table.splitlines():
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if len(cells) < 5 or not cells[0].startswith("`"):
            continue
        idx, name, reset = _indexes(cells[0]), cells[1], cells[3]
        if not idx:
            raise ValueError(f"no index in {line[:60]!r}")
        if not reset:
            vals = [None] * len(idx)
        elif reset.endswith(" each"):
            vals = [_value(reset[:-5])] * len(idx)
        elif "," in reset:
            vals = [_value(v) for v in reset.split(",")]
        else:
            whole = _value(reset)
            vals = [whole >> 16 * k & 0xFFFF for k in range(len(idx))]
            if whole >> 16 * len(idx):
                raise ValueError(f"{name}: {reset} doesn't fit {len(idx)} registers")
        if len(vals) != len(idx):
            raise ValueError(f"{name}: {len(vals)} start values for {len(idx)} indexes")
        for i, v in zip(idx, vals):
            if i in out:
                raise ValueError(f"index {i:02X} twice in the table")
            out[i] = (name, v)
    return out


def plan(doc=None, vh=None):
    """(indexes in read order, faults): those with a start value first, so a read that moves something (LCD_DATA,
    RD_DATA, MEAS_DATA ...) comes after every register it could move."""
    starts, regs = doc_starts(doc), vh_indexes(vh)
    bad = [f"{i:02X} R_{n}: in fh_regs.vh, not in the doc's table" for i, n in sorted(regs.items()) if i not in starts]
    order = sorted(i for i in starts if starts[i][1] is not None) + sorted(i for i in starts if starts[i][1] is None)
    return order, bad


def check_regs(lines, doc=None):
    """(faults, text) of tb_start's "reg II VVVV" lines against the doc."""
    starts = doc_starts(doc)
    if FEATURES_LESS and 0x0F in starts:
        starts[0x0F] = (starts[0x0F][0], starts[0x0F][1] & ~FEATURES_LESS)
    got = {int(i, 16): v for i, v in re.findall(r"^reg ([0-9a-f]{2}) (\S{4})$", "\n".join(lines), re.M)}
    bad = [f"{i:02X} {n}: not read" for i, (n, _) in sorted(starts.items()) if i not in got]
    for i, (n, want) in sorted(starts.items()):
        if want is not None and i in got and got[i] != f"{want:04x}":
            bad.append(f"{i:02X} {n}: reads {got[i].upper()}, the doc's start value is {want:04X}")
    loose = sum(v is None for _, v in starts.values())
    return bad, f"registers: {len(got)} read, {len(starts) - loose} against their start value, {loose} without one"


def outputs():
    """fh_top's output bits in tb_start's order: its ports as declared, each bus from bit 0."""
    sys.path.insert(0, str(ROOT / "tools"))
    import gw_build
    return [p for p, way in gw_build.ports().items() if way == "out"], gw_build


def judge(first, moved, moved_late, unknown, high, late):
    """(level, how) as stocklevels.py's judge gives them, from tb_start's counts."""
    if unknown == "1" or first not in "01":
        return "x", "unknown"
    if moved == "0":
        return first, "steady"
    if moved_late == "0":
        return ("1" if high == late else "0"), "settles"
    share = high / late
    return ("1", "mostly") if share >= 0.75 else ("0", "mostly") if share <= 0.25 else ("0", "clock")


def fits(stock, ours, first):
    """Whether our (level, how) and level at configuration give what stock's row does."""
    level, how = ours
    if stock["how"] in ("steady", "write"):      # stock's pad registers start at 0 (stocklevels.py, *likely*)
        return ours == (stock["level"], "steady")
    if stock["how"] == "settles":
        return level == stock["level"] and how in ("steady", "settles")
    if stock["how"] == "mostly":
        return level == stock["level"] and how in ("steady", "settles", "mostly")
    if stock["how"] == "clock":
        return how == "clock" and first == stock["level"]
    return False


def check_pads(lines, levels_path=LEVELS):
    """(faults, text) of tb_start's pad lines against stock's levels; no faults and a note if that file is missing."""
    names, gw = outputs()
    rows = re.findall(r"^pad (\d+) (\S) (\S) (\S) (\S) (\d+)$", "\n".join(lines), re.M)
    late = re.search(r"^pads (\d+) late (\d+)$", "\n".join(lines), re.M)
    if not late or int(late[1]) != len(names) or len(rows) != len(names):
        return [f"tb_start gives {len(rows)} pads, fh_top has {len(names)} outputs: change both"], ""
    ball = {r["signal"]: r["ball"] for r in gw.traced()}
    ours = {names[int(i)]: (f, judge(f, m, ml, u, int(h), int(late[2]))) for i, f, m, ml, u, h in rows}
    text = "safe levels: " + ", ".join(
        f"{what} {val}" for what, val in (
            ("DAC", f"{int(''.join(ours[f'dac_d[{k}]'][1][0] for k in range(13, -1, -1)), 2):04X}"),
            ("E6", ours["gen_off"][1][0]), ("K3/C3", ours["fe_att[0]"][1][0] + ours["fe_att[1]"][1][0]),
            ("J12", f"{ours['lcd_reset'][0]} then {ours['lcd_reset'][1][0]}"), ("R12", ours["buzzer"][1][0]),
            ("F16", ours["backlight"][1][0]), ("T13", ours["meter[0]"][1][1]), ("T14", ours["meter[1]"][1][0]))) + "\n"
    if not pathlib.Path(levels_path).exists():
        return [], text + f"pads: NOT compared with stock's levels: {levels_path} is missing (make it with " \
                          f"tools/re/fabric/stocklevels.py, docs/gateware-tracing.md)\n"
    try:
        stock = gw.read_levels(levels_path)
    except SystemExit as e:
        return [f"stock's levels: {e}"], text
    bad, accepted = [], {}
    for port, (first, (level, how)) in ours.items():
        b, key = ball.get(port), port.split("[")[0]
        row = stock.get(b)
        if row is None or row["stock"] != "out":
            bad.append(f"{port} on {b}: stock's levels have no output there")
        elif not fits(row, (level, how), first):
            why = f"{port} on {b}: ours {how} {level} (at configuration {first}), stock's {row['how']} {row['level']}"
            if key in ACCEPTED:
                accepted[key] = [p for p in ours if p.split("[")[0] == key]
            else:
                bad.append(why)
    names = {p.split("[")[0] for p in ours}
    bad += [f"{k}: accepted as different, but " + ("fh_top has no such output" if k not in names else
            "it equals stock's now: drop it from ACCEPTED") for k in ACCEPTED if k not in accepted]
    return bad, text + (f"pads: {len(ours)} outputs against stock's levels, {len(bad)} differ"
                        + (f", {sum(map(len, accepted.values()))} accepted" if accepted else "") + "\n"
                        + "".join(f"  accepted: {k} ({len(v)}): {ACCEPTED[k]}\n" for k, v in accepted.items()))


def report(lines, doc=None, levels_path=LEVELS):
    """(passed, text) of tb_start's output."""
    bad_r, text_r = check_regs(lines, doc)
    bad_p, text_p = check_pads(lines, levels_path)
    bad = plan(doc)[1] + bad_r + bad_p
    return not bad, text_r + "\n" + text_p + "".join(f"  {b}\n" for b in bad)
