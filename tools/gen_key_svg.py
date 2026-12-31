#!/usr/bin/env python3
"""Draws the front panel's keys, one diagram per screen, into docs/keys-*.svg (standard library only).

    python3 tools/gen_key_svg.py            write the SVGs to docs/
    python3 tools/gen_key_svg.py --check    exit 1 if a committed SVG differs from the data below

Every diagram is a table row of DIAGRAMS: key id -> (tap lines, hold lines, state). The data follows the key
code: scope_ui.c + scope_keys.c (scope), meter_ui.c, gen_ui.c, ui/menu.c + ui/widgets.c (menus, editor),
modes.c (Mode), main.c (power key), stage0/stage0.c and loader/loader.c (power-on). Style after ECK's layer SVGs.
"""
import sys
from pathlib import Path
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parent.parent
DOCS = ROOT / "docs"

# ---- physical layout (owner's photo, front panel top to bottom) ----
NAMES = {  # key id -> label on the key
    "f1": "F1", "f2": "F2", "f3": "F3", "f4": "F4",
    "mode": "Mode", "ch12": "CH1/2", "hor": "HOR", "back": "Back",
    "system": "System", "save": "Save", "up": "Up", "left": "Left", "right": "Right", "down": "Down",
    "measure": "Measure / Range", "auto": "Auto",
    "power": "Power", "trig": "Trig / Δ", "play": "Play/Pause",
}
BLUE, GREY, PLAIN = "#dbe9f7", "#e6e6e6", "#f2f2f2"
CAP = {k: BLUE for k in ("f1", "f2", "f3", "f4", "up", "left", "right", "down")}
CAP["play"] = GREY
HOLD_INK = "#b45309"

W, X0, CW, GAP = 700, 40, 620, 10
SIDE, PAD = 110, 120          # side column key width, pad key width
FKW = (CW - 3 * GAP) / 4      # the two rows of four
LINE, FS = 12.5, 10           # text line height, size

# ---- text measuring (Helvetica widths, per 1000 em) so that text can be wrapped to the key ----
NARROW = dict.fromkeys("ijl.,:;'|!", 250) | dict.fromkeys(" ftI/()[]-", 300) | {"r": 333}
WIDE = dict.fromkeys("mMW%", 850)


def text_w(s, size=FS):
    w = 0
    for c in s:
        w += NARROW.get(c) or WIDE.get(c) or (667 if c.isupper() else 556 if c.isalnum() else 600)
    return w * size / 1000


def wrap(s, width, size=FS):
    lines, cur = [], ""
    for word in s.split():
        t = (cur + " " + word).strip()
        if cur and text_w(t, size) > width:
            lines.append(cur)
            cur = word
        else:
            cur = t
    lines.append(cur)
    for ln in lines:
        assert text_w(ln, size) <= width, f"does not fit {width:.0f}px: {ln!r}"
    return lines


# ---- the diagrams: id -> {title, notes, keys{id: (tap, hold)}, off{id: reason}, default, jacks} ----
SCOPE = dict(
    title="Scope screen",
    notes=["Tap acts on press (Mode at its release). A 1 s hold first takes back what the tap did, then does its own work. "
           "Arrow keys repeat after 0.4 s. F1-F4 pick the mode that owns the four arrows. "
           "In the decode table Up and Down move a row, Left and Right a page."],
    keys={
        "f1": (["Scale mode; again: CH1 / CH2"], ["probe 1X, 10X, 100X, 1000X"]),
        "f2": (["Position mode; again: CH1 / CH2"], ["home view: trigger point and positions to 0"]),
        "f3": (["Trigger mode; again: sweep Auto, Normal, Single"], ["level to 50 %, trigger point to centre"]),
        "f4": (["Analyze menu", "cursors on: arrows move a cursor; again: next line"], ["cursors on: Analyze menu"]),
        "mode": (["meter"], ["generator"]),
        "ch12": (["CH2 on / off"], []),
        "hor": (["next timebase"], []),
        "back": (["closes Auto Setup, then the decode table, cursors, the toast"], []),
        "system": (["Settings menu"], []),
        "up": (["F1 V/div larger", "F2 position up", "F3 level up", "F4 V cursor up"], ["repeats, faster"]),
        "down": (["F1 V/div smaller", "F2 position down", "F3 level down", "F4 V cursor down"], ["repeats, faster"]),
        "left": (["F1 timebase: prev", "F2, F3 trigger pt left", "F4 T cursor left"], ["repeats, faster"]),
        "right": (["F1 timebase: next", "F2, F3 trigger pt right", "F4 T cursor right"], ["repeats, faster"]),
        "measure": (["Measure menu"], []),
        "auto": (["Auto Setup; again: cancel"], []),
        "power": ([], ["off (1 s)"]),
        "trig": (["trigger edge: rising, falling, either (our FPGA image: Edge, Runt)"], []),
        "play": (["run / stop"], ["generator output on / off"]),
        "save": (["screenshot to flash (20 slots)"], []),
    },

)

METER = dict(
    title="Meter screen",
    notes=["Tap acts on press (Mode at its release). F1-F4 are OpenOSC's groups. Current is only selected by F3 (A), "
           "or F4 (mA) from a current function, never by anything else; F1 and F2 leave it."],
    keys={
        "f1": (["DC V, then AC V, then Hz (05 on); again: DC V"], []),
        "f2": (["Ω, then continuity, diode, capacitance"], []),
        "f3": (["current: DC A, then AC A"], []),
        "f4": (["DC mV, then AC mV", "from current: DC mA, AC mA, 4-20 mA loop"], []),
        "mode": (["scope"], ["generator"]),
        "back": (["clear Min, Max, Avg and the trend"], []),
        "system": (["Settings: Meter, System"], []),
        "hor": (["trend view / big view"], []),
        "up": (["next higher range (manual)"], []),
        "down": (["next lower range (manual)"], []),
        "left": (["trend view: span shorter"], []),
        "right": (["trend view: span longer (10 s, 1 min, 10 min, 1 h)"], []),
        "measure": (["range step (manual)"], []),
        "auto": (["autorange"], []),
        "power": ([], ["off (1 s)"]),
        "trig": (["auto hold on / off"], ["relative on / off (to the reading shown)"]),
        "play": (["freeze the reading on / off; in auto hold: let go of it"], []),
        "save": (["screenshot to flash (20 slots)"], []),
    },

    jacks=[("A", "MAX 10A", "fused", "DC / AC A"),
           ("mA", "MAX 200mA", "fused", "DC / AC mA"),
           ("COM", "", "", "common, all functions"),
           ("VΩ ▶| C", "600V", "CAT III", "V, mV, Ω, diode, F, Hz")],
)

GEN = dict(
    title="Generator screen",
    notes=["Tap acts on press (Mode at its release). Only Mode and Power have a hold here. The rows are Shape, Wave (Arb), Frequency "
           "or sample rate, Amplitude, Offset, Load, Duty or Symmetry, Output, as the shape has them."],
    keys={
        "f1": (["next shape"], []),
        "f2": (["edit frequency"], []),
        "f3": (["edit amplitude"], []),
        "f4": (["output on / off"], []),
        "mode": (["scope"], ["meter"]),
        "back": (["clears the message"], []),
        "system": (["System page"], []),
        "up": (["select row above"], ["repeats"]),
        "down": (["select row below"], ["repeats"]),
        "left": (["Shape, Wave: previous; Load: switch"], []),
        "right": (["Shape, Wave: next; Load: switch; Output: on / off; number: edit"], []),
        "auto": (["output on / off"], []),
        "power": ([], ["off (1 s)"]),
        "play": (["output on / off"], []),
        "save": (["screenshot to flash (20 slots)"], []),
    },
    off={k: "no function" for k in ("ch12", "hor", "measure", "trig")},
)

MENU = dict(
    title="Menus on the scope screen (Settings, Analyze, Measure)",
    notes=["Holds do nothing while a menu is open, except Power and Mode. Up and Down repeat when held. "
           "Settings and Analyze have jump rows on F1-F3 (their cards say so)."],
    keys={
        "f1": (["row's action: open, next, switch, edit, run", "Settings, Analyze: jump to row 1"], []),
        "f2": (["choice back", "Settings, Analyze: jump to row 2"], []),
        "f3": (["Settings, Analyze: jump to row 3"], []),
        "f4": (["leave the page; at the top, close the menu"], []),
        "mode": (["meter"], ["generator"]),
        "ch12": (["CH2 on / off"], []),
        "hor": (["next timebase"], []),
        "back": (["leave the page; at the top, close the menu"], []),
        "system": (["switch to Settings"], []),
        "up": (["select row above (wraps)"], ["repeats"]),
        "down": (["select row below (wraps)"], ["repeats"]),
        "left": (["choice back; other rows: leave the page"], []),
        "right": (["open page, next choice, flip switch, edit number, run"], []),
        "measure": (["switch to Measure"], []),
        "auto": (["Auto Setup; again: cancel"], []),
        "power": ([], ["off (1 s)"]),
        "trig": (["trigger edge: rising, falling, either (our FPGA image: Edge, Runt)"], []),
        "play": (["run / stop"], []),
        "save": (["screenshot to flash (20 slots)"], []),
    },

)

EDIT = dict(
    title="Number editor (menus and generator screen)",
    notes=["Changes apply as they are made. The frequency editor starts on the 1-2-...-9 grid; Left and Right "
           "jump a decade there, F2 switches it to digits for an exact value."],
    keys={
        "f1": (["Apply"], []),
        "f2": (["change sign (values that can be negative)", "frequency grid: to digits"], []),
        "f4": (["Cancel: old value back"], []),
        "back": (["Cancel: old value back"], []),
        "up": (["digit up (clamped)", "frequency grid: next step"], ["repeats"]),
        "down": (["digit down (clamped)", "frequency grid: previous step"], ["repeats"]),
        "left": (["more significant digit", "frequency grid: x10"], ["repeats"]),
        "right": (["less significant digit", "frequency grid: /10"], ["repeats"]),
        "power": ([], ["off (1 s)"]),
        "play": (["as on the screen; generator screen: output on / off"], []),
        "auto": (["as on the screen; generator screen: output on / off"], []),
        "mode": (["as on the screen"], ["as on the screen"]),
        "save": (["screenshot to flash (20 slots)"], []),
    },
    off={k: "as on the screen" for k in ("f3", "ch12", "hor", "system", "measure", "trig")},
)

PROMPT = dict(
    title="Prompts and running jobs (scope screen)",
    notes=["Prompts: Self calibration steps, Restore defaults, Reset trims, About, Trim results and refusals. "
           "While Auto Setup or Self calibration runs, every other key is ignored (Save works); "
           "while the FPGA image is written, Back too."],
    keys={
        "f1": (["prompt: yes (start the step, restore defaults, reset trims)"], []),
        "f2": (["Self calibration prompt: skip the step"], []),
        "back": (["prompt: closes it", "running: cancels, settings back"], []),
        "auto": (["prompt: closes it", "Auto Setup running: cancels"], []),
        "mode": (["meter; cancels what runs"], ["generator; cancels what runs"]),
        "power": ([], ["off (1 s)"]),
        "save": (["screenshot to flash (20 slots)"], []),
    },
    default=(["prompt: closes it", "running: ignored"], []),
)

POWERON = dict(
    title="Power-on: stage 0 and the loader",
    notes=["Hold the key while switching on. Before the loader or the main image has drawn anything, "
           "stage 0 reads F2 and the loader reads F1; the power key that switched the scope on is "
           "ignored until released."],
    keys={
        "f1": (["in the loader: start the main image (after release)"], ["at power-on: stay in the loader"]),
        "f2": ([], ["at power-on: start the other loader slot (both valid)"]),
        "power": ([], ["off (about 1 s; loader screen, stage 0 halt)"]),
    },
    default=None,
    hold_legend="key held (see the text)",
)

DIAGRAMS = {"keys-scope": SCOPE, "keys-meter": METER, "keys-gen": GEN, "keys-menu": MENU, "keys-edit": EDIT,
            "keys-prompt": PROMPT, "keys-power-on": POWERON}


# ---- drawing ----
class Svg:
    def __init__(self):
        self.out = []

    def add(self, s):
        self.out.append(s)

    def text(self, x, y, s, size=FS, ink="#333", bold=False, anchor=None):
        a = f' text-anchor="{anchor}"' if anchor else ""
        b = ' font-weight="bold"' if bold else ""
        self.add(f'<text x="{x:g}" y="{y:g}" font-size="{size}"{b}{a} fill="{ink}">{escape(s)}</text>')


def key_lines(spec, width):
    tap, hold = spec
    t = [ln for s in tap for ln in wrap(s, width)]
    h = []
    for s in hold:
        h += wrap("hold: " + s, width)
    return t, h


def key_height(spec, width):
    t, h = key_lines(spec, width)
    return max(34, 24 + (len(t) + len(h)) * LINE + 6)


def arrow(svg, key, x, y):
    """A small triangle for the pad keys, a U-turn for Back; x, y: right end of the name line."""
    if key in ("up", "down", "left", "right"):
        pts = {"up": [(0, 6), (8, 6), (4, 0)], "down": [(0, 0), (8, 0), (4, 6)],
               "left": [(6, 0), (6, 8), (0, 4)], "right": [(0, 0), (0, 8), (6, 4)]}[key]
        p = " ".join(f"{x - 12 + px:g},{y - 9 + py:g}" for px, py in pts)
        svg.add(f'<polygon points="{p}" fill="#555"/>')
    elif key == "back":
        svg.add(f'<path d="M{x - 18:g} {y - 9:g} h9 a3.5 3.5 0 0 1 0 7 h-9" fill="none" stroke="#555" stroke-width="1.4"/>')
        svg.add(f'<polygon points="{x - 21:g},{y - 9:g} {x - 16:g},{y - 12.5:g} {x - 16:g},{y - 5.5:g}" fill="#555"/>')


def draw_key(svg, key, x, y, w, h, spec=None, off=None):
    name = NAMES[key]
    if spec is None:  # no function on this screen
        svg.add(f'<rect x="{x:g}" y="{y:g}" width="{w:g}" height="{h:g}" rx="4" fill="#ffffff" stroke="#c8c8c8" '
                f'stroke-dasharray="3 2"/>')
        svg.text(x + 8, y + 16, name, 12, "#aaa", True)
        arrow(svg, key, x + w - 4, y + 16)
        if off:
            svg.text(x + 8, y + 30, off, FS, "#aaa")
        return
    svg.add(f'<rect x="{x:g}" y="{y:g}" width="{w:g}" height="{h:g}" rx="4" fill="{CAP.get(key, PLAIN)}" stroke="#c8c8c8"/>')
    svg.text(x + 8, y + 16, name, 12, "#222", True)
    arrow(svg, key, x + w - 4, y + 16)
    tap, hold = key_lines(spec, w - 16)
    ty = y + 31
    for ln in tap:
        svg.text(x + 8, ty, ln)
        ty += LINE
    for i, ln in enumerate(hold):
        if ln.startswith("hold: "):
            svg.add(f'<text x="{x + 8:g}" y="{ty:g}" font-size="{FS}" fill="{HOLD_INK}"><tspan font-weight="bold">hold:</tspan>'
                    f'{escape(ln[5:])}</text>')
        else:
            svg.text(x + 8, ty, ln, FS, HOLD_INK)
        ty += LINE


def build(name, d):
    keys = d["keys"]
    default = d.get("default")
    off = d.get("off", {})
    svg = Svg()

    def spec(k):
        return keys.get(k, default) if (k in keys or default is not None) else None

    def off_text(k):
        return off.get(k, "no function")

    y = 28
    svg.text(X0, y, d["title"], 17, "#222", True)
    y += 6
    for note in d["notes"]:
        for ln in wrap(note, CW, 11):
            y += 15
            svg.text(X0, y, ln, 11, "#555")
    y += 14

    def rh(ids, ws):
        return max(key_height(spec(k), w - 16) if spec(k) else 36 for k, w in zip(ids, ws))

    def row(ids, xs, ws, top, h):
        for k, x, w in zip(ids, xs, ws):
            draw_key(svg, k, x, top, w, h, spec(k), off_text(k))

    for ids in (("f1", "f2", "f3", "f4"), ("mode", "ch12", "hor", "back")):
        ws = [FKW] * 4
        h = rh(ids, ws)
        row(ids, [X0 + i * (FKW + GAP) for i in range(4)], ws, y, h)
        y += h + GAP

    xl = X0
    xp = [X0 + SIDE + GAP + i * (PAD + GAP) for i in range(3)]
    xr = X0 + CW - SIDE
    ha, hb, hc = rh(("up",), [PAD]), rh(("left", "right"), [PAD] * 2), rh(("down",), [PAD])
    ha = max(ha, rh(("system", "measure"), [SIDE] * 2))
    hc = max(hc, rh(("save", "auto"), [SIDE] * 2))
    total = ha + hb + hc + 2 * GAP
    ys = (y, y + ha + hb + 2 * GAP)  # the side keys sit level with the pad's top and bottom keys
    row(("system",), (xl,), (SIDE,), ys[0], ha)
    row(("save",), (xl,), (SIDE,), ys[1], hc)
    row(("measure",), (xr,), (SIDE,), ys[0], ha)
    row(("auto",), (xr,), (SIDE,), ys[1], hc)
    row(("up",), (xp[1],), (PAD,), y, ha)
    row(("left", "right"), (xp[0], xp[2]), (PAD, PAD), y + ha + GAP, hb)
    row(("down",), (xp[1],), (PAD,), ys[1], hc)
    y += total + GAP
    # bottom row: Power, Trig / delta over the pad's width, Play/Pause
    pw = 3 * PAD + 2 * GAP
    ids, xs, ws = ("power", "trig", "play"), (xl, xp[0], xr), (SIDE, pw, SIDE)
    h = rh(ids, ws)
    row(ids, xs, ws, y, h)
    y += h + 16

    if "jacks" in d:
        y = draw_jacks(svg, d["jacks"], y)
    legend(svg, y, d.get("hold_legend", "key held 1 s"))
    height = y + 34
    head = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{height:g}" '
            f'font-family="Helvetica, Arial, sans-serif">\n<rect width="100%" height="100%" fill="#ffffff"/>\n')
    return head + "\n".join(svg.out) + "\n</svg>\n"


def draw_jacks(svg, jacks, y):
    svg.text(X0, y + 4, "Jacks, left to right as marked on the case", 11, "#555")
    y += 12
    slot = CW / 4
    for i, (label, rating, extra, use) in enumerate(jacks):
        cx = X0 + slot * i + slot / 2
        svg.add(f'<circle cx="{cx:g}" cy="{y + 16:g}" r="13" fill="#f2f2f2" stroke="#999" stroke-width="1.5"/>')
        svg.add(f'<circle cx="{cx:g}" cy="{y + 16:g}" r="5" fill="#333"/>')
        svg.text(cx, y + 47, label, 13, "#222", True, "middle")
        ty = y + 60
        for ln in (rating, extra):
            if ln:
                svg.text(cx, ty, ln, 10, "#333", False, "middle")
                ty += 12
        for ln in wrap(use, slot - 12):
            svg.text(cx, ty, ln, 10, "#777", False, "middle")
            ty += 12
    return y + 96


def legend(svg, y, hold_legend):
    items = [(BLUE, None, "F1-F4 and arrows"), (GREY, None, "Play/Pause"), (PLAIN, None, "other keys"),
             ("#ffffff", "3 2", "no function")]
    x = X0
    for fill, dash, label in items:
        d = f' stroke-dasharray="{dash}"' if dash else ""
        svg.add(f'<rect x="{x:g}" y="{y:g}" width="14" height="14" rx="3" fill="{fill}" stroke="#c8c8c8"{d}/>')
        svg.text(x + 20, y + 11, label, 10, "#555")
        x += 30 + text_w(label)
    svg.add(f'<text x="{x:g}" y="{y + 11:g}" font-size="10" font-weight="bold" fill="{HOLD_INK}">hold:</text>')
    svg.text(x + 30, y + 11, hold_legend, 10, "#555")


def render_all():
    return {f"{n}.svg": build(n, d) for n, d in DIAGRAMS.items()}


def main(argv):
    check = "--check" in argv
    stale = []
    for fname, svg in render_all().items():
        path = DOCS / fname
        if check:
            if not path.exists() or path.read_text() != svg:
                stale.append(fname)
        else:
            path.write_text(svg)
    if check and stale:
        print("out of date (run tools/gen_key_svg.py):", ", ".join(stale))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
