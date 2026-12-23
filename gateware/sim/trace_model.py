"""The FPGA's layer for tb_trace: pictures of random records and views, the measurements and the 600 screen points,
written from the doc's rules (docs/gateware-registers.md "Traces", "Measurements"), not from the RTL. The graticule's
rule fits stock's real screenshots."""
import math
import pathlib
import random
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
import sinc_coef  # noqa: E402

AW = 10                                 # tb_trace's record: 1,024 words
SIZE = 1 << AW
COLS = 300
BLACK, CH1, CH2, EDGE, DOT = range(5)
FORMATS = ("two", "one", "peak two", "peak one", "hires one", "hires two")
ONE_POINT = 1 << 16                     # the step's unit: 1/65536 point a column
FINE = (1638, 3277, 6554, 3, 255)       # 5, 10, 20 ns/div's steps (0.025, 0.05, 0.1 point), and the finest bits
# Cases 13-18: roll as the firmware views it, the newest point at the right edge: before the ring's first wrap, just
# after it (the view across the ring's end), many wraps later (START also whole rings away)
ROLLS = {13: ("before", "two"), 14: ("after", "one"), 15: ("later", "two"), 16: ("before", "one"),
         17: ("after", "two"), 18: ("later", "one")}
COEF = sinc_coef.table()
CURVED = ("two", "one", "hires one", "hires two")       # the formats TRACE_INTERP's curve is drawn for


def make(count, seed, curves=0):
    """First each format zoomed in, then out, inside the record from an odd point, both channels scaled; then roll's
    (ROLLS) and any view, and five more of small high-resolution signals. Case 12's pass ends unshown, as some do. Then
    curves more with TRACE_INTERP (with_curve); those before are the same whatever their number."""
    rnd, cases, units = random.Random(seed), [], random.Random(seed + 1)      # units: the pictures stay as they were
    for i in range(count):
        roll, roll_fmt = ROLLS.get(i, (None, None))
        fmt = FORMATS[i % len(FORMATS)] if i < 2 * len(FORMATS) else roll_fmt or rnd.choice(FORMATS)
        aimed = i < 2 * len(FORMATS)
        kind = ("noise", "sine")[i % 2] if aimed else "sine" if roll else rnd.choice(("noise", "sine", "square",
                                                                                        "flat", "rails"))
        hires = fmt.startswith("hires")
        period = rnd.choice((7.0, 23.0, 61.0, 150.0))
        scale = rnd.choice((40, 256))
        rec = []
        for k in range(SIZE):
            def sample(ph):
                if kind == "noise":
                    return rnd.randint(-128, 127)
                if kind == "sine":
                    return int(110 * math.sin((k + ph) / period * 2 * math.pi)) + rnd.randint(-3, 3)
                if kind == "square":
                    return 80 if int((k + ph) / period) % 2 else -60
                if kind == "flat":
                    return rnd.choice((0, 5, -5))
                return rnd.choice((-128, 127, 100, -100, -99, 101))
            if hires:
                rec.append((sample(0) * scale + rnd.randint(-128, 127)) & 0xFFFF)
            else:
                rec.append((sample(0) & 0xFF) | (sample(11) & 0xFF) << 8)
        n_words = rnd.choice((SIZE, SIZE, rnd.randrange(2, SIZE + 1), rnd.randrange(2, 64)))
        if aimed:
            n_words = SIZE
        if fmt in ("peak two", "hires two"):
            n_words -= n_words % 2
        npts = points_in(fmt, n_words)
        zoom = ("in" if i < len(FORMATS) else "out") if aimed else rnd.choice(("in", "out", "one", "any"))
        # zoomed in: the first three at 5-20 ns/div's steps; then some with TRACE_STEP_FINE 0, as written before it was
        fine = FINE[i] if i < 3 else rnd.choice((rnd.choice(FINE), rnd.randint(1, 255) << 8,
                                                 rnd.randint(1, ONE_POINT - 1)))
        step = {"in": fine, "out": rnd.randint(257 * 256, 4 * ONE_POINT), "one": rnd.choice((0, ONE_POINT)),
                "any": rnd.choice((rnd.randint(0, 2 ** 24 - 1), rnd.randint(0, 65535) << 8))}[zoom]
        span = 300 * (step or ONE_POINT) // 256
        lim = max(0, npts * 256 - span)
        inside = rnd.randint(0, lim)
        if aimed and lim >= 512:                    # from an odd point: a two-point word's second sample first
            p = inside >> 8 | 1
            inside = (p if p * 256 + 255 <= lim else p - 2) * 256 + rnd.randrange(256)
        start = inside if aimed else rnd.choice((rnd.randint(-span, npts * 256), -256, rnd.randint(-2 ** 20, 2 ** 20),
                                                 inside))
        gains = [rnd.randint(64, 1024) if aimed else rnd.choice((256, 256, rnd.randint(0, 1024),
                                                                 rnd.randint(0, 65535))) for _ in (0, 1)]
        if i == count - 1 and count > 12:           # the firmware's lowest START (view_write's clamp): its edge's
            start = -0x10000000                     # point is -2^20, where t - 1 wraps (trace_cols.v's need)
        cancel = i == 12 or (i > 12 and not roll and not cases[-1]["cancel"] and rnd.random() < 0.15)
        pos = [rnd.randint(-40, 40) if aimed else rnd.choice((0, rnd.randint(-150, 150), rnd.randint(-32768, 32767)))
               for _ in (0, 1)]
        cases.append(dict(fmt=fmt, src=i // len(FORMATS) % 2 if aimed else rnd.randrange(2), first=rnd.randrange(SIZE),
                          len=n_words, start=start, step=step, gain_a=gains[0], gain_b=gains[1], pos_a=pos[0],
                          pos_b=pos[1], show=3 if aimed else rnd.choice((3, 3, 1, 2, 0)), grid=rnd.random() < 0.8,
                          busy=rnd.random() < 0.5, cancel=cancel, wrap=False, roll=roll, rec=rec,
                          unit=units.choice((1, 3, 5, 13, 26, 100, 255, 256)) if hires else 256))
        if roll:                                    # the whole ring, the newest point new at the right edge
            npts = points_in(fmt, SIZE)
            step = rnd.randint(ONE_POINT // 2, npts * ONE_POINT * 9 // 10 // COLS)
            span = COLS * step // 256
            new = rnd.randint(1, span // 256) if roll != "later" else rnd.randrange(npts)
            start = new * 256 - span + (rnd.randint(-400, 400) * npts * 256 if roll == "later" and i % 2 else 0)
            cases[-1].update(first=0, len=SIZE, step=step, start=start, wrap=roll != "before", show=3, grid=True,
                             gain_a=rnd.randint(64, 1024), gain_b=rnd.randint(64, 1024), pos_a=rnd.randint(-40, 40),
                             pos_b=rnd.randint(-40, 40))
    for fmt, unit, amp in (("hires one", 3, 30), ("hires two", 8, 12), ("hires one", 1, 25),
                           ("hires one", 13, 3), ("hires two", 26, 3)):      # small signals in sums
        rec = [(int(amp * unit * math.sin(k / 47.0 * 2 * math.pi)) + units.randint(-unit // 2, unit // 2)) & 0xFFFF
               for k in range(SIZE)]
        cases.append(dict(fmt=fmt, src=0, first=0, len=SIZE, start=256 * 10 + 77, step=ONE_POINT * 3 // 2, gain_a=1024,
                          gain_b=1024, pos_a=5, pos_b=-5, show=3, grid=True, busy=True, cancel=False, wrap=False,
                          roll=None, rec=rec, unit=unit))
    for c in cases:
        c["sinc"] = False
        order_peaks(c)
    cases += with_curve(cases, curves, random.Random(seed + 2))
    pens = random.Random(seed + 3)              # TRACE_INTERP bit 1, half of them: the pictures stay as they were
    for c in cases:
        c["thin"] = pens.random() < 0.5
    return cases


def with_curve(cases, count, rnd):
    """Cases with TRACE_INTERP on other cases' records. The first eight: each format once from before the record's start
    and once to past its end; then four that must be drawn as lines (peak, one and two channels, a wrapped ring, a step
    just above a point), and one whose pass ends unshown; then any view."""
    out = []
    whole = [c for c in cases if c["len"] > 40 and not c["wrap"]]
    for i in range(count):
        fmt = CURVED[i % 4] if i < 8 or i > 12 else ("peak one", "peak two", "two", "one", "two")[i - 8]
        c = dict(rnd.choice([c for c in cases if c["wrap"]] if i == 10 else [c for c in whole if c["fmt"] == fmt]))
        npts = points_in(c["fmt"], c["len"])
        step = rnd.choice((*FINE, 0, ONE_POINT, rnd.randint(1, ONE_POINT)))      # 0 counts as one point
        if i == 10:
            step = rnd.randint(ONE_POINT // 2, ONE_POINT)
        elif i == 11:
            step = ONE_POINT + 1
        elif i < 8:
            step = (FINE[0], FINE[1], FINE[2], ONE_POINT, ONE_POINT // 2, 0, 3, 40001)[i]
        span = 300 * (step or ONE_POINT) // 256
        ends = npts * 256 - span
        start = rnd.choice((rnd.randint(-span, npts * 256), rnd.randint(min(0, ends), max(0, ends)),
                            -rnd.randint(0, 2000), npts * 256 - rnd.randint(0, 4000)))
        if i < 8:                                   # half the screen, or up to 8 points where that is more
            start = -max(span // 2, rnd.randint(1, 8)) if i < 4 else (npts - 1) * 256 - span // 2
        if c["wrap"]:
            start = c["start"]
        if i == count - 1 and count > 13:           # the lowest START, as in make: nothing to draw
            start = -0x10000000
        gone = i == 12 or 12 < i < count - 1 and not out[-1]["cancel"] and rnd.random() < 0.1
        c.update(sinc=True, step=step, start=start, gain_a=rnd.randint(64, 512), gain_b=rnd.randint(64, 512),
                 pos_a=rnd.randint(-30, 30), pos_b=rnd.randint(-30, 30), show=3, grid=rnd.random() < 0.5,
                 busy=rnd.random() < 0.5, cancel=gone)
        out.append(c)
    return out


def order_peaks(c):
    """A peak record's points as acquire.v writes them, the minimum never above the maximum: the levels of a view whose
    MAX is below its MIN mean nothing, and no capture gives one."""
    rec = c["rec"]
    if c["fmt"] == "peak one":                  # {max, min}
        rec[:] = [w if s8(w >> 8) >= s8(w & 255) else w >> 8 | (w & 255) << 8 for w in rec]
    elif c["fmt"] == "peak two":                # {B min, A min}, {B max, A max}, from the record's first word on
        for j in range(0, SIZE, 2):
            at_min, at_max = (c["first"] + j) % SIZE, (c["first"] + j + 1) % SIZE
            a, b = (sorted((rec[at_min] >> n & 255, rec[at_max] >> n & 255), key=s8) for n in (0, 8))
            rec[at_min], rec[at_max] = b[0] << 8 | a[0], b[1] << 8 | a[1]


def points_in(fmt, n_words):
    return 2 * n_words if fmt == "one" else n_words // 2 if fmt in ("peak two", "hires two") else n_words


def text(c):
    one, hires, peak = c["fmt"] in ("one", "peak one", "hires one"), c["fmt"].startswith("hires"), "peak" in c["fmt"]
    return (f"{int(one)} {int(hires)} {int(peak)} {c['src']} {c['first']:x} {c['len']:x} {c['start'] & 0xFFFFFFFF:x} "
            f"{c['step'] >> 8:x} {c['step'] & 255:x} {c['gain_a']:x} {c['gain_b']:x} {c['pos_a'] & 0xFFFF:x} "
            f"{c['pos_b'] & 0xFFFF:x} "
            f"{c['show']} {int(c['grid'])} {int(c['busy'])} {int(c['cancel'])} {int(c['wrap'])} {c['unit']} "
            f"{int(c['sinc']) + 2 * int(c['thin'])} "
            + " ".join(f"{w:04x}" for w in c["rec"]))


def s8(b):
    return (b - 256 if b & 0x80 else b) * 256


def s16(w):
    return w - 65536 if w & 0x8000 else w


def points(c):
    """Each point: {channel: (low, high)}, values 16 bits (an 8-bit sample on top)."""
    words = [c["rec"][(c["first"] + i) % SIZE] for i in range(c["len"])]
    fmt, out = c["fmt"], []
    if fmt == "two":
        out = [{0: (s8(w & 255),) * 2, 1: (s8(w >> 8),) * 2} for w in words]
    elif fmt == "one":
        for w in words:
            out += [{c["src"]: (s8(w & 255),) * 2}, {c["src"]: (s8(w >> 8),) * 2}]
    elif fmt == "peak one":                     # {max, min}
        out = [{c["src"]: (s8(w & 255), s8(w >> 8))} for w in words]
    elif fmt == "peak two":                     # {B min, A min}, {B max, A max}
        out = [{0: (s8(words[j] & 255), s8(words[j + 1] & 255)), 1: (s8(words[j] >> 8), s8(words[j + 1] >> 8))}
               for j in range(0, len(words) - 1, 2)]
    elif fmt == "hires one":
        out = [{c["src"]: (s16(w),) * 2} for w in words]
    else:                                       # hires two: A, B
        out = [{0: (s16(words[j]),) * 2, 1: (s16(words[j + 1]),) * 2} for j in range(0, len(words) - 1, 2)]
    return out


def at(pts, k, wrap):
    """Point k, or None outside the record; wrapped (roll), the ring's points repeat without end."""
    return pts[k % len(pts)] if wrap else pts[k] if 0 <= k < len(pts) else None


def at_edge(pts, e, ch, wrap):
    """The trace's value at position e (1/256 point): the point there, or between it and the next; None outside."""
    t, f = e >> 8, e & 255
    p, q = at(pts, t, wrap), at(pts, t + 1, wrap)
    if p is None or ch not in p:
        return None
    if f == 0:
        return p[ch]
    if q is None:
        return None
    a, b = p[ch], q[ch]
    return tuple(a[i] + (b[i] - a[i]) * f // 256 for i in (0, 1))


def curved(c):
    """The gateware draws the curve: asked for, no peak record, no wrapped ring, a point a column at most."""
    return c["sinc"] and c["fmt"] in CURVED and not c["wrap"] and c["step"] <= ONE_POINT


def curve(c):
    """The curve's 1,201 values, one a quarter column from START on, each as a point: {} outside the record. Its place
    is rounded to 1/64 point; the record's first and last point stand for those past its ends."""
    pts, step, out = points(c), c["step"] or ONE_POINT, []
    for j in range(4 * COLS + 1):
        place = (c["start"] * 1024 + j * step + 2048) >> 12         # START in 1/256, STEP in 1/65536 for four of them
        t, phase = place >> 6, place & 63
        out.append({})
        if t < 0 or t > len(pts) - 1 or t == len(pts) - 1 and phase:
            continue
        near = [pts[min(max(t - 7 + i, 0), len(pts) - 1)] for i in range(sinc_coef.TAPS)]
        for ch in pts[0]:
            v = (sum(k * p[ch][0] for k, p in zip(COEF[phase], near)) + 256) >> 9
            out[-1][ch] = (min(max(v, -32768), 32767),) * 2
    return out


def taken(c):
    """(points, START, STEP) as a pass draws and measures them: the record's, or the curve's values in their place."""
    if not curved(c):
        return points(c), c["start"], c["step"] or ONE_POINT
    if "curve" not in c:
        c["curve"] = curve(c)
    return c["curve"], 0, 4 * ONE_POINT


def spans(c):
    """Each column's values for A and B: (lowest, highest) over its edges and the points inside, or None. Edges are
    placed to 1/65536 point and interpolated to 1/256."""
    (pts, start, step), out = taken(c), []
    for col in range(COLS):
        e0, e1 = start * 256 + col * step, start * 256 + (col + 1) * step
        cols = []
        for ch in (0, 1):
            vals = [v for v in (at_edge(pts, e0 >> 8, ch, c["wrap"]), at_edge(pts, e1 >> 8, ch, c["wrap"]))
                    if v is not None]
            inside = [at(pts, k, c["wrap"]) for k in range((e0 >> 16) + 1, (e1 >> 16) + 1)]
            vals += [p[ch] for p in inside if p is not None and ch in p]
            cols.append((min(v[0] for v in vals), max(v[1] for v in vals)) if vals else None)
        out.append(cols)
    return out


def columns(c):
    """Each of the 300 entries (x 11-310): for A and B, (top row, bottom row) or None."""
    rows = []                                   # each column's (top, bottom) or None, before the pen
    for sp in spans(c):
        rows.append([None if v is None else (119 - pos - v[1] * gain // 65536, 119 - pos - v[0] * gain // 65536)
                     for v, gain, pos in zip(sp, (c["gain_a"], c["gain_b"]), (c["pos_a"], c["pos_b"]))])
    out = []
    for i in range(COLS):                       # the pen: columns i - 2 to i, a row wider each way, clipped; thin: i - 1
        ent, wide = [], int(not c.get("thin"))
        for ch in (0, 1):
            got = [rows[j][ch] for j in range(i - 1 - wide, i + wide) if j >= 0 and rows[j][ch] is not None]
            ent.append((clip(min(g[0] for g in got) - wide), clip(max(g[1] for g in got) + wide)) if got else None)
        out.append(ent)
    return out


def clip(r):
    return min(max(r, 20), 219)


def grat(x, y):
    """EDGE for the border and the ticks inside it, DOT for the dots and centre axes, BLACK elsewhere."""
    if (x in (10, 311) and 19 <= y <= 220) or (y in (19, 220) and 10 <= x <= 311):
        return EDGE
    if not (11 <= x <= 310 and 20 <= y <= 219):
        return BLACK
    m5x, m5y = (x - 10) % 5 == 0, (y - 19) % 5 == 0
    if (y in (20, 21, 218, 219) and m5x and x != 310) or (x in (11, 12, 309, 310) and m5y and y != 219):
        return EDGE
    if x == 310 or y == 219:
        return BLACK
    if (((x - 10) % 25 == 0 or 159 <= x <= 161) and m5y) or (((y - 19) % 25 == 0 or 118 <= y <= 120) and m5x):
        return DOT
    return BLACK


def pictures(cases):
    """A cancelled pass leaves the last drawn columns, with this case's channels and graticule."""
    out, last = [], [[None, None]] * COLS
    for c in cases:
        if not c["cancel"]:
            last = columns(c)
        out.append(picture(c, last))
    return out


def picture(c, cols):
    rows = []
    for y in range(240):
        line = []
        for x in range(320):
            v = grat(x, y) if c["grid"] else BLACK
            if 11 <= x <= 310 and 20 <= y <= 219:
                for ch, colour in ((1, CH2), (0, CH1)):        # CH1 over CH2
                    sp = cols[x - 11][ch]
                    if c["show"] >> ch & 1 and sp and sp[0] <= y <= sp[1]:
                        v = colour
            line.append(str(v))
        rows.append("".join(line))
    return rows


def screen_points(c):
    """POINTS_DATA from column 0 of CH1 on: CH1's 300 words, then CH2's; {highest, lowest} top byte, 807F none."""
    sp = spans(c)
    return [0x807F if sp[col][ch] is None else (sp[col][ch][1] & 0xFF00) | (sp[col][ch][0] & 0xFFFF) >> 8
            for ch in (0, 1) for col in range(COLS)]


def in_view(c):
    """The points a pass measures (the curve's values, where it is drawn): those inside columns 0-299 (past START, up to its last edge), in the record."""
    pts, start, step = taken(c)
    ks = range((start >> 8) + 1, ((start * 256 + COLS * step) >> 16) + 1)
    return [p for p in (at(pts, k, c["wrap"]) for k in ks) if p is not None]


def levels(lv):
    """(upper, lower, 10 %, 90 %) from the (MAX, MIN) a channel's last published set with points gave, and the unit of
    the record it was taken from: a count in its points."""
    big, small, unit = lv
    hyst, tenth = max((big - small) // 8, unit), (big - small) * 205 // 2048
    mid = (big + small) // 2
    return mid + hyst, mid - hyst, small + tenth, big - tenth


def measure(view, ch, lv):
    """MEAS words 0-26 of one channel over the points in view, its levels from lv; the picture is this pass alone."""
    upper, lower, p10, p90 = levels(lv)
    n, big, small, total, squares = 0, -32768, 32767, 0, 0
    state, rise_at, fall_at, rises = None, None, None, []
    high_w, low_w, rise_t, fall_t = [], [], [], []
    rise_from, fall_from = None, None           # where a rise time or fall time started
    for i, p in enumerate(view):
        if ch not in p:
            continue
        lo, hi = p[ch]
        n, big, small = n + 1, max(big, hi), min(small, lo)
        total, squares = total + lo + hi, squares + lo * lo + hi * hi
        if state == "high" and lo <= lower:
            state = "low"
            if rise_at is not None:
                high_w.append(i - rise_at)
            fall_at = i
        elif state == "low" and hi >= upper:
            state = "high"
            rises.append(i)
            if fall_at is not None:
                low_w.append(i - fall_at)
            rise_at = i
        elif state is None:
            state = "low" if lo <= lower else "high" if hi >= upper else None
        if rise_from is not None and hi >= p90:
            rise_t.append(i - rise_from)
            rise_from = None
        if lo <= p10:
            rise_from = i
        if fall_from is not None and lo <= p10:
            fall_t.append(i - fall_from)
            fall_from = None
        if hi >= p90:
            fall_from = i

    def words(v, k):
        return [v >> (16 * j) & 0xFFFF for j in range(k)]

    def times(t):
        return words(sum(t), 2) + [min(len(t), 0xFFFF)]
    return (words(big, 1) + words(small, 1) + words(total, 3) + words(squares, 3) + words(n, 2)
            + [min(len(rises), 0xFFFF), rises[0] if rises else 0, rises[-1] if rises else 0]
            + times(high_w) + times(low_w) + times(rise_t) + times(fall_t) + words(big, 1) + words(small, 1))


def meas_report(cases, lines):
    """tb_trace's reads (F after the first wait, E at the end, P the points) against the model: (wrong, text)."""
    wrong, lv, last, seq, shown_pts = [], [(0, 0, 256)] * 2, [0] * 54, None, [0x807F] * 600
    floored = {0: 0, 256: 0}                    # sets a floor of this, not the record's unit, would have made another
    if len(lines) != 3 * len(cases):
        return [f"  {len(lines)} lines of measurements for {len(cases)} pictures\n"]
    for i, c in enumerate(cases):
        f, e, pl = (lines[3 * i + j].split() for j in range(3))
        view = in_view(c)
        if any(lo > hi for p in points(c) for lo, hi in p.values()):
            wrong.append(f"  picture {i}: a point's low above its high, which no capture writes; {c['fmt']}\n")
        sets = []                               # the sets passes publish: the first, then with its levels
        for _ in range(2):
            got = measure(view, 0, lv[0]) + measure(view, 1, lv[1])
            sets.append(got)
            for u in floored:
                floored[u] += got != [w for ch in (0, 1) for w in measure(view, ch, lv[ch][:2] + (u,))]
            if c["cancel"]:                     # nothing published: the levels stay
                break
            lv = [(s16(got[27 * ch]), s16(got[27 * ch + 1]), c["unit"]) if got[27 * ch + 8] or got[27 * ch + 9] else lv[ch]
                  for ch in (0, 1)]
        dones_f, dones_e = int(f[1]), int(e[1])
        got_f, got_e = [int(w, 16) for w in f[3:]], [int(w, 16) for w in e[3:]]
        if c["cancel"]:
            want_f, want_e, ok_n = last, last, dones_e == 0
        else:
            want_f, want_e, ok_n = sets[0] if dones_f == 1 else got_f, sets[1], dones_e >= 2
            shown_pts, last = screen_points(c), sets[1]
        if seq is not None and int(e[2], 16) != (seq + dones_e) & 0xFFFF:
            wrong.append(f"  picture {i}: MEAS_SEQ {e[2]} after {dones_e} shown passes, {seq:04x} before\n")
        seq = int(e[2], 16)
        for tag, got, want in (("first pass", got_f, want_f), ("last pass", got_e, want_e)):
            if got != want:
                k = next(j for j in range(54) if j >= len(got) or got[j] != want[j])
                wrong.append(f"  picture {i}, {tag}: CH{k // 27 + 1} word {k % 27} {got[k] if k < len(got) else None}"
                             f", model {want[k]}; {c['fmt']}\n")
        if not ok_n:
            wrong.append(f"  picture {i}: {dones_e} shown passes\n")
        got_p = [int(w, 16) for w in pl[1:]]
        if got_p != shown_pts:
            k = next(j for j in range(600) if j >= len(got_p) or got_p[j] != shown_pts[j])
            got = pl[k + 1] if k < len(got_p) else None
            wrong.append(f"  picture {i}: point {k} {got}, model {shown_pts[k]:04x}\n")
    if not all(floored.values()):
        wrong.append(f"  no set that shows the hysteresis's floor: {floored} sets differ with another\n")
    return wrong
