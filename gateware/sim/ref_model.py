"""The two reference slots for tb_ref, written from the doc's rules (docs/gateware-registers.md "Reference slots"), not
from the RTL: over trace_model's live traces of one record, both slots shown, one, none, rewritten, a column's span
cut at the area's edges; and a last case whose words carry one wrong word, so its picture must differ there."""
import math
import random

import trace_model as tm

REF = 5                                 # the bench's colour code for the slots (tm: BLACK, CH1, CH2, EDGE, DOT)
NONE = 0xFF00                           # top below bottom: no span
COLS = 300


def live(rnd):
    """The record and view of every case: two channels, a point a column, CH1 and CH2 crossing the screen."""
    rec = [(int(100 * math.sin(k / 37.0)) & 0xFF) | (int(60 * math.sin(k / 23.0 + 1)) & 0xFF) << 8
           for k in range(tm.SIZE)]
    return dict(fmt="two", src=0, first=0, len=tm.SIZE, start=rnd.randrange(256), step=tm.ONE_POINT, gain_a=256,
                gain_b=256, pos_a=0, pos_b=0, show=3, grid=True, busy=False, cancel=False, wrap=False,
                sinc=False, roll=None,
                rec=rec)


def span(rnd, kind="any"):
    """A column's {top, bottom} rows: none, short, long, one row, cut by the area's edges, top past bottom."""
    k = rnd.random() if kind == "any" else 0.5
    if k < 0.15:
        return NONE
    if k < 0.2:
        top = rnd.randrange(1, 240)
        return top << 8 | rnd.randrange(top)                # top past bottom: none too
    if kind == "edge" or k < 0.3:
        top = rnd.choice((0, rnd.randrange(15, 25), rnd.randrange(210, 230)))
        return top << 8 | min(255, top + rnd.randrange(0, 40))
    top = rnd.randrange(15, 225)
    return top << 8 | min(255, top + rnd.choice((0, 1, rnd.randrange(30), rnd.randrange(120))))


def make(seed):
    rnd = random.Random(seed)
    base = live(rnd)
    cases = []

    def case(show, grid, r_show, start, words, fault=None):
        sent = list(words)
        if fault is not None:                               # the bench writes this word wrong: the picture must differ
            sent[fault] ^= 0x0800 if sent[fault] != NONE else 0x5F5F
        cases.append(dict(show=show, grid=grid, r_show=r_show, start=start, words=words, sent=sent, fault=fault))

    both = [span(rnd) for _ in range(2 * COLS)]
    case(3, True, 3, 0, both)                               # both slots from one IDX write, over CH1 and CH2
    case(3, False, 2, 0x200, [span(rnd) for _ in range(COLS)])  # slot 1 rewritten alone; slot 0 hidden
    case(1, True, 1, 0x200, [span(rnd, "edge") for _ in range(COLS)])  # slot 0 alone again, slot 1 cut at the edges
    case(3, True, 0, 0, [NONE] * (2 * COLS))                # hidden, and slot 0 cleared by its words
    case(2, True, 3, 0x200, [span(rnd) for _ in range(COLS)])  # slot 0 cleared, slot 1 shown over CH2
    k = rnd.randrange(40, COLS - 40)
    words = [span(rnd, "long") for _ in range(2 * COLS)]
    words[k], words[COLS + k] = 100 << 8 | 140, NONE        # the wrong top row 108: rows 100-107 must show it
    case(3, True, 3, 0, words, fault=k)                   # a wrong word in slot 0's column k
    return base, cases


def end_idx(c):
    """REF_IDX after the case's writes: from column 299 on to the other slot's 0."""
    slot, col = c["start"] >> 9 & 1, c["start"] & 511
    for _ in c["sent"]:
        col, slot = (0, slot ^ 1) if col == 299 else (col + 1, slot)
    return slot << 9 | col


def text(base, c):
    return (f"{c['show']} {int(c['grid'])} {c['r_show']} {c['start']:x} {len(c['sent'])} {end_idx(c):x} "
            + " ".join(f"{w:04x}" for w in c["sent"]))


def record_text(base):
    return f"{base['start']:x} " + " ".join(f"{w:04x}" for w in base["rec"])


def pictures(base, cases):
    """Each case's picture, the slots as last written (the words meant, not the ones sent)."""
    cols = tm.columns(base)
    slots = [[NONE] * 512, [NONE] * 512]
    out = []
    for c in cases:
        slot, col = c["start"] >> 9 & 1, c["start"] & 511
        for w in c["words"]:
            slots[slot][col] = w
            col, slot = (0, slot ^ 1) if col == 299 else (col + 1, slot)
        rows = tm.picture(dict(base, show=c["show"], grid=c["grid"]), cols)
        for y in range(20, 220):
            line = list(rows[y])
            for x in range(11, 311):
                for s in (0, 1):
                    w = slots[s][x - 11]
                    if c["r_show"] >> s & 1 and w >> 8 <= y <= w & 255:
                        line[x] = str(REF)
            rows[y] = "".join(line)
        out.append(rows)
    return out


def report(base, cases, lines):
    """(ok, text): every case pixel by pixel; the faulty one must differ, and only in its column."""
    wrong, seen = [], None
    for i, (c, want) in enumerate(zip(cases, pictures(base, cases))):
        got = lines[i * 240:(i + 1) * 240]
        bad = [(x, y) for y in range(240) for x in range(320) if y >= len(got) or got[y][x:x + 1] != want[y][x]]
        if c["fault"] is not None:
            seen = bad and all(x == 11 + c["fault"] for x, _ in bad)
            if not seen:
                wrong.append(f"  case {i}: the wrong word in column {c['fault']} gave {len(bad)} differing pixels"
                             + (f", the first at x {bad[0][0]}, y {bad[0][1]}" if bad else "") + "\n")
        elif bad:
            wrong.append(f"  case {i}: {len(bad)} pixels differ, the first at x {bad[0][0]}, y {bad[0][1]}\n")
    ok = not wrong and seen and len(lines) == 240 * len(cases)
    return ok, (f"reference pictures: {len(cases)}, {len(wrong)} wrong; the deliberate fault "
                + ("seen in its column only" if seen else "NOT seen") + "\n" + "".join(wrong))
