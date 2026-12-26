"""What the capture (rtl/acquire.v, trigger.v) must give: random settings and signals for tb_acq, and the check of what
came back, exact to the clock and the bit. Records, windows and timing follow docs/gateware-registers.md; the trigger
kinds' state follows trig_step.v's choices where the docs say less, so it checks timing more than meaning."""
import math
import random

import cic_model

ORDERS = 1              # high resolution's filters in the design (fh_regs.vh FH_HIRES_ORDERS), set by run.py
SIZE = 256              # words, as tb_acq's record
DELAY_MAX = 2 ** 24 - 1 # ACQ_DELAY's widest
TWO, ONE, ILV = 0, 1, 2
RISE, FALL = 0, 1
EDGE, PULSE, RUNT, WINDOW, SLOPE, TIMEOUT, NTH = range(7)
FAR = 2 ** 32 - 1
FIRST = 6               # the signal's sample that opens the first window (fitted: no other number passes)
FORCE = -4              # clocks from a force command to the trigger it makes (fitted)
AC_SEED = 3             # the AC coupling's mean starts at the sample this far after FIRST (fitted)


def signal(rnd, n, kinds="nsqgw"):
    """One lane: noise, a noisy sine, steps, or a quiet line with single-sample spikes."""
    kind = rnd.choice(kinds)
    amp, mid = rnd.uniform(5, 140), rnd.uniform(-40, 40)
    per = rnd.uniform(5, 900) if kinds == "nsqgw" else rnd.uniform(2, 12)
    out, walk = [], 0
    for i in range(n):
        if kind == "n":
            v = rnd.randint(-128, 127)
        elif kind == "s":
            v = mid + amp * math.sin(2 * math.pi * i / per) + rnd.gauss(0, 2)
        elif kind == "q":
            v = mid + (amp if int(i / per) % 2 else -amp)
        elif kind == "g":
            v = mid + (rnd.choice((-amp, amp)) if rnd.random() < 0.01 else 0)
        else:
            walk = max(-128, min(127, walk + rnd.randint(-6, 6)))
            v = walk
        out.append(max(-128, min(127, round(v))))
    return out


def nth_case(rnd, t1_zero):
    """A short Nth-edge capture from PRE 0-5 in a noisy signal: tells the start's crossing to the sample."""
    fmt, n = rnd.choice((ILV, ILV, ONE, TWO)), 400
    if fmt == ILV:
        both = signal(rnd, 2 * n, "n" if rnd.random() < 0.7 else "nsq")
        a, b = both[0::2], both[1::2]
    else:
        a, b = signal(rnd, n, "n"), signal(rnd, n, "n")
    pre = rnd.choice((0, 0, 0, 1, 2, 5))
    c = dict(fmt=fmt, peak=False, src=rnd.randrange(2), auto=False, div=1, pre=pre, post=16 - pre, wait=0,
             edge=rnd.randrange(4), tsrc=rnd.randrange(2), level=rnd.randint(-60, 60), hyst=rnd.choice((0, 1, 5, 12)),
             act=0, at=0, a=a, b=b, kind=NTH, ac=0, level2=0, cond=0, t1=rnd.randint(0, 12), t2=0,
             count=rnd.choice((0, 1, 1, 2, 3)), hold=rnd.choice((0, 0, 0, 1, 2, 3, 5)), hires=False, roll=False,
             shift=0, mid=0, delay=0, until=n, order=1)
    if t1_zero:
        c.update(t1=0, count=rnd.choice((0, 1, 2, 2, 3, 3, 4, 5, 7, 65534, 65535)), hyst=rnd.choice((0, 1, 1, 5)),
                 level=rnd.randint(-20, 20))
    return c


def with_order(rnd, fmt, div, hires):
    """(the filter's order, DIV): mostly one the design has and takes, now and then one it must refuse. Its own random
    numbers, so a design with the plain sum alone gets the cases it always got."""
    order = rnd.choice((1, 2, 2, 3, 3)) if ORDERS > 1 and hires and div else 1
    if rnd.random() < 0.95:
        order = order if ORDERS >> order - 1 & 1 and fmt != ILV else 1
        while order > 1 and div * (2 if fmt == TWO else 1) < cic_model.SHORTEST[order]:
            div += 1
    return order, div


def make(count, seed):
    rnd, cases, own = random.Random(seed), [], random.Random(seed + 1000)
    for i in range(count):
        dense = i % 3 == 2                  # short times, holdoff and busy signals, mostly interleaved
        fmt, peak = (ILV if dense and rnd.random() < 0.7 else rnd.choice((TWO, ONE, ILV))), rnd.random() < 0.4
        hires = not peak and rnd.random() < 0.4
        roll = rnd.random() < 0.12
        big = i % 7 == 3                    # long windows, short records: high resolution's sums reach 16 bits
        div = rnd.randint(150, 255) if big else rnd.choice((1, 1, 2, 3, 4, 7, 10))
        total = rnd.randint(2, 40) if big else rnd.choice((SIZE, SIZE, rnd.randint(2, SIZE), 2))
        pre = rnd.choice((0, total // 2, rnd.randint(0, total - 1), total - 1))
        post = total - pre
        if roll and not big and rnd.random() < 0.7:     # roll ignores PRE and POST; tb reads that many ring words
            pre, post = 0, SIZE
        if fmt == TWO and (peak or hires):
            pre, post = pre & ~1, max(post & ~1, 2)
        if i % 25 == 24:                    # settings it must refuse
            what = rnd.randrange(7)
            if what == 0:
                post = SIZE - pre + 1 + (pre & 1)
            elif what == 1:
                post = 0
            elif what == 2:
                div = 0
            elif what == 3:
                fmt, peak, hires, pre, post = TWO, rnd.random() < 0.5, True, 4, 5
            elif what == 5:
                pass                        # kind 7, below
            elif what == 6:                 # an odd delay with two words a window
                fmt, peak, hires, pre, post = TWO, rnd.random() < 0.5, False, 4, 6
                hires = not peak
            else:
                fmt, peak, hires, pre, post = TWO, True, False, 3, 6
        order, div = with_order(own, fmt, div, hires)
        auto = rnd.random() < 0.4
        wait = rnd.choice((0, 1, 50, 700))
        act, at = rnd.choice(((0, 0),) * 4 + ((3, 0),) * 2 + ((1, rnd.randint(60, 1500)), (2, rnd.randint(60, 900))))
        n_win = max(div, 1) * (2 if fmt == TWO else 1)          # high resolution's samples a channel and window
        shift = rnd.choice((0, 0, 1, max(0, math.ceil(math.log2(n_win * (2 if fmt == ILV else 1))) + 7 - 15),
                            rnd.randint(0, 12), rnd.randint(13, 30), 31))
        if order > 1:
            full = max(0, math.ceil(order * math.log2(n_win)) - 8)
            shift = own.choice((full, full, full, max(0, full - 1), own.randint(0, 63)))
        # DELAY: in front of POST, past the record or inside it; roll ignores it
        room = max(0, 30000 // max(div, 1) - pre - post)
        delay = 0 if rnd.random() < 0.6 else min(room, rnd.choice((1, 2, 3, rnd.randint(1, 40), rnd.randint(0, pre + 1),
                                                                    rnd.randint(pre, pre + 3 * SIZE))))
        if fmt == TWO and (peak or hires) and not roll:
            delay &= ~1
        if i % 25 == 24 and what == 6:
            delay = 3
        n = min(24 + (pre + post + delay + 2 * (order - 1)) * max(div, 1) * 2 + 1500, 65000)     # tb_acq holds 65,536 samples
        mid = 0
        if roll:                            # the stop inside the signal, after the bench's own writes
            act, at = 2, rnd.choice((rnd.randint(60, 100), rnd.randint(100, n - 60)))
            mid = at // 2 if at > 300 else 0    # and a read while it runs
        kinds = "nsq" if dense else "nsqgw"
        if fmt == ILV:
            both = signal(rnd, 2 * n, kinds)
            a, b = both[0::2], both[1::2]
        else:
            a, b = signal(rnd, n, kinds), signal(rnd, n, kinds)
        level = rnd.choice((0, rnd.randint(-128, 127), rnd.choice(a)))
        level2 = rnd.choice((level, rnd.randint(-128, 127), rnd.choice(a), rnd.choice(b)))
        kind = 7 if i % 25 == 24 and what == 5 else rnd.choice((EDGE, EDGE) + tuple(range(1, 7)))

        def span():
            if rnd.random() < 0.06:
                return rnd.choice((65535, 65536, 65537, 2 ** 31, FAR))
            return rnd.randint(0, 8) if dense else rnd.choice((0, 1, 2, 3, 5, 9, 20, 60, 200, rnd.randint(0, 3000)))
        nth = dense and rnd.random() < 0.3      # T1 counted from the start, to the sample
        cases.append(dict(fmt=fmt, peak=peak, src=rnd.randrange(2), auto=auto, div=div, pre=pre, post=post, wait=wait,
                          edge=rnd.randrange(4), tsrc=rnd.randrange(2), level=level,
                          hyst=rnd.choice((0, 1, 5, 12, 60, 255)), act=act, at=at, a=a, b=b, kind=kind,
                          ac=rnd.choice((0, 0, 0, 1, 3, 6, 10, 18, 30)), level2=level2, cond=rnd.randrange(4),
                          t1=span(), t2=span(), count=rnd.choice((0, 1, 2, 3, 7)),
                          hold=span() if dense and pre else rnd.choice((0, 0, 0, span())),
                          hires=hires, roll=roll, shift=shift, mid=mid, delay=delay, until=n, order=order))
        if nth:
            cases[-1].update(kind=6, t1=rnd.randint(0, 12), hyst=rnd.randint(0, 5))
    return cases + [nth_case(rnd, k % 2 == 0) for k in range(count // 2)] + long_delays(rnd, count >= 1000)


def long_delays(rnd, widest):
    """A sine's first rise, then DELAY words past 2^16, its widest at DIV 1 (full runs only: 33 M clocks), and one at a
    long DIV; the signal held at its last sample while they run."""
    out = []
    for fmt, peak, hires, div, pre, post, delay in ((TWO, False, False, 1, 0, 16, 65538),
                                                   (ONE, True, False, 3, 2, 30, 70001),
                                                   (TWO, False, True, 255, 4, 8, 300),
                                                   (ILV, False, False, 1, 0, 8, DELAY_MAX))[:4 if widest else 3]:
        n = 3000
        a = [round(90 * math.sin(2 * math.pi * k / 97)) for k in range(n)]
        b = [round(70 * math.sin(2 * math.pi * k / 61)) for k in range(n)]
        out.append(dict(fmt=fmt, peak=peak, src=0, auto=False, div=div, pre=pre, post=post, wait=0, edge=RISE, tsrc=0,
                        level=10, hyst=12, act=0, at=0, a=a, b=b, kind=EDGE, ac=0, level2=0, cond=0, t1=0, t2=0,
                        count=1, hold=0, hires=hires, roll=False, shift=8 if hires else 0, mid=0, delay=delay, order=1,
                        until=FIRST + 2 * (pre + post + delay + 300) * div + 400))
    return out


def shift_word(c):
    return c["shift"] | c["order"] - 1 << 8


def text(c):
    mode = c["fmt"] | c["peak"] << 2 | c["src"] << 3 | c["auto"] << 4 | c["hires"] << 5 | c["roll"] << 6
    trg = c["edge"] | c["tsrc"] << 2 | c["kind"] << 4 | c["ac"] << 8
    head = (mode, c["div"], c["pre"], c["post"], c["wait"], trg, c["level"], c["hyst"], c["act"], c["at"], len(c["a"]),
            c["level2"], c["cond"], c["t1"], c["t2"], c["hold"], c["count"], shift_word(c), c["mid"], c["delay"],
            c["until"])
    return " ".join(map(str, head)) + "\n" + " ".join(f"{(b & 255) << 8 | a & 255:04x}" for a, b in zip(c["a"], c["b"]))


def coupled(c):
    """The samples as the trigger sees them, [(clock, lane, value)]: with AC coupling, less a running mean."""
    if c["fmt"] == ILV:
        lanes, one = (c["a"], c["b"]), False
    else:
        lanes, one = ((c["b"] if c["tsrc"] else c["a"]),), True
    k = min(c["ac"], 24)
    acc = d = age = pm1 = g = she = 0
    out = []
    for i in range(len(lanes[0])):
        xs = [lane[i] for lane in lanes]
        inp = xs[0] if one else (xs[0] + xs[1]) >> 1
        mean = acc >> 24
        ys = xs if k == 0 else [max(-128, min(127, x - mean)) for x in xs]
        out += [(i, lane, y) for lane, y in enumerate(ys)]
        if i < FIRST + AC_SEED:             # from the start the step is 1/2, halving as the samples double
            acc, d, age, pm1, g, she = inp << 24, 0, 1, 1, 0, 0
        else:
            acc, d, she = acc + (d >> she), (inp << 24) - acc, min(k, g + 1)
            if age == pm1 and g != 24:
                pm1, g = 2 * pm1 + 1, g + 1
            age = min(age + 1, 2 ** 25 - 1)
    return out


def crossings(c):
    """{clock: (lane, how far back in 1/256 sample)} of every trigger that counts, from the first window on."""
    level, level2, hyst = c["level"], c["level2"], max(c["hyst"], 1)
    kind, sel, ilv = c["kind"], c["edge"], c["fmt"] == ILV
    rise_ok, fall_ok = sel != 1, sel != 0
    upper2 = level2 > level
    arm = {1: [False, False], 2: [False, False]}        # [up, down] of each level
    # A start counts as a crossing at the last sample of clock FIRST - 1: the Nth edge's T1 runs from there
    first = 2 * (FIRST + 1) if ilv else FIRST + 1
    st = dict(v=False, up=False, p=False, n=False, sn=True, c=max(c["count"], 1) if c["t1"] == 0 else 65535,
              mark=first - 3 if ilv else first - 2, hmark=None)
    nth = max(c["count"], 1)
    seen, prev = {}, None

    def width_ok(w):
        g1, g2 = w >= c["t1"], w >= c["t2"]
        return (not g1, g1, g1 and not g2, not g1 or g2)[c["cond"]]
    for i, lane, v in coupled(c):
        t = 2 * i + lane if ilv else i
        if i > FIRST:                       # the first window's first clock does not count yet
            ev = {}
            for lv, at in ((1, level), (2, level2)):
                up, down = arm[lv]
                ev[lv] = (up and v >= at, down and v <= at)
                arm[lv] = [v <= at - hyst or (up and v < at), v >= at + hyst or (down and v > at)]
            (r1, f1), (r2, f2) = ev[1], ev[2]
            rH, fH, rL, fL = (r2, f2, r1, f1) if upper2 else (r1, f1, r2, f2)
            top, low = (level2, level) if upper2 else (level, level2)
            since = FAR if st["mark"] is None else t - st["mark"]
            fires = []                      # (where it crossed, None for no crossing)
            if kind == EDGE:
                if (rise_ok and r1) or (fall_ok and f1):
                    fires.append(level)
            elif kind == PULSE:
                if st["v"] and ((f1 and st["up"] and rise_ok) or (r1 and not st["up"] and fall_ok)) and width_ok(since):
                    fires.append(level)
                if r1 or f1:
                    st.update(v=True, up=r1, mark=t)
            elif kind == RUNT:
                if rL:
                    st["p"] = True
                if rH:
                    if st["n"] and fall_ok:
                        fires.append(top)
                    st.update(p=False, n=False)
                if fH:
                    st["n"] = True
                if fL:
                    if st["p"] and rise_ok:
                        fires.append(low)
                    st.update(p=False, n=False)
            elif kind == WINDOW:
                if rL and rise_ok:
                    fires.append(low)
                elif rH and fall_ok:
                    fires.append(top)
                if fH and rise_ok:
                    fires.append(top)
                elif fL and fall_ok:
                    fires.append(low)
            elif kind == SLOPE:
                if rL:
                    st.update(v=True, up=True, mark=t)
                if rH:
                    if st["v"] and st["up"] and rise_ok and width_ok(t - st["mark"]):
                        fires.append(top)
                    st["v"] = False
                if fH:
                    st.update(v=True, up=False, mark=t)
                if fL:
                    if st["v"] and not st["up"] and fall_ok and width_ok(t - st["mark"]):
                        fires.append(low)
                    st["v"] = False
            elif kind == TIMEOUT:
                if (sel == 0 and f1) or (sel == 1 and r1):
                    st["v"] = False
                if (sel == 0 and r1) or (sel == 1 and f1) or (sel >= 2 and (r1 or f1)):
                    st.update(v=True, mark=t)
                if st["v"] and t - st["mark"] >= c["t1"]:
                    fires.append(None)
                    st["v"] = False
            elif kind == NTH:
                if (rise_ok and r1) or (fall_ok and f1):
                    # T1 0: every Nth crossing, the count starting again after N
                    idle = not st["sn"] or (c["t1"] != 0 and since >= c["t1"]) or (c["t1"] == 0 and st["c"] == nth)
                    old = st["c"]
                    st["c"] = 1 if idle else min(old + 1, 65535)
                    st.update(sn=True, mark=t)
                    if (idle and nth == 1) or (not idle and old + 1 == nth):
                        fires.append(level)
            if fires and (st["hmark"] is None or t - st["hmark"] >= c["hold"]):
                st["hmark"] = t
                at = fires[0]
                if i not in seen:
                    seen[i] = (lane, 0 if at is None else 256 * abs(v - at) // abs(v - prev))
        prev = v
    return seen


def refused(c):
    if c["div"] == 0 or (c["peak"] and c["hires"]) or c["kind"] == 7:
        return True
    if c["hires"] and c["order"] > 1 and (c["fmt"] == ILV or not ORDERS >> c["order"] - 1 & 1 or
                                          clocks_of(c)[0] < cic_model.SHORTEST[c["order"]]):
        return True
    pair = c["fmt"] == TWO and (c["peak"] or c["hires"])
    return not c["roll"] and (c["pre"] + c["post"] > SIZE or c["post"] == 0 or
                              (pair and (c["pre"] | c["post"] | c["delay"]) & 1))


def clocks_of(c):
    """A window's clocks, and its words."""
    pair = c["fmt"] == TWO and (c["peak"] or c["hires"])
    if c["hires"]:
        return c["div"] * (2 if c["fmt"] == TWO else 1), 1 + pair
    return c["div"] * (2 if c["peak"] or c["fmt"] == ONE or (c["fmt"] == ILV and c["div"] > 1) else 1), 1 + pair


def first_of(c):
    """The sample that opens the first window with a word: after the windows that fill the filter."""
    return FIRST + (c["order"] - 1) * clocks_of(c)[0]


def high(c, total):
    """A high-resolution word: the filter's sum, rounded, shifted and clipped."""
    return cic_model.word(total, c["shift"])


def window(c, start, clocks):
    """The words of the window opening at sample start; past the signal's end its last sample, as tb_acq plays it."""
    end = len(c["a"]) - 1
    if start + 2 * clocks > end:                # Held can't be read before the signal, nor does a window need it
        a, b = (Held(c[k]) for k in "ab")
    else:
        a, b = c["a"], c["b"]
    x = b if c["fmt"] == ONE and c["src"] else a

    def word(high, low):
        return (high & 255) << 8 | low & 255
    if c["hires"]:
        k = c["order"]
        cut = slice(start - (k - 1) * (clocks - 1), start + clocks)
        if c["fmt"] == TWO:
            return [high(c, cic_model.total(lane[cut], clocks, k)) for lane in (a, b)]
        return [high(c, cic_model.total(x[cut], clocks, k) + (sum(b[cut]) if c["fmt"] == ILV else 0))]
    if c["peak"]:
        cut = slice(start, start + clocks)
        if c["fmt"] == TWO:
            return [word(min(b[cut]), min(a[cut])), word(max(b[cut]), max(a[cut]))]
        both = x[cut] + (b[cut] if c["fmt"] == ILV else [])
        return [word(max(both), min(both))]
    if c["fmt"] == TWO or (c["fmt"] == ILV and c["div"] == 1):
        return [word(b[start], a[start])]
    return [word(x[start + c["div"]], x[start])]


class Held:
    """A lane read past its end gives its last sample."""
    def __init__(self, lane):
        self.lane = lane

    def __getitem__(self, k):
        if isinstance(k, slice):
            return [self[i] for i in range(k.start, k.stop)]
        return self.lane[min(k, len(self.lane) - 1)]


def check(c, line):
    """'' when the result is right, else what is wrong."""
    got = line.split()[1:]
    status, frac, sub1, sub0, count1, count0, wrap, place = (int(x, 16) for x in got[:8])
    count, got = count1 << 16 | count0, got[:4] + got[8:]
    if refused(c):                          # the record shown is still the last one
        return "" if status == 0x20 else f"not refused: status {status:x}"
    if wrap != (c["roll"] and count >= SIZE):   # the traces draw the record shown across the ring's end
        return f"rec_wrap {wrap} after {count} words written" + (" in roll" if c["roll"] else "")
    clocks, per = clocks_of(c)
    if c["roll"]:
        return rolled(c, status, count, got[4:9], got[9:-1], clocks, per)
    first = first_of(c)
    armed = first + c["pre"] // per * clocks
    seen = crossings(c)
    real = min((i for i in seen if i >= armed), default=None)
    other = [armed + c["wait"] + 1] if c["auto"] else []
    if c["act"] == 1:
        other.append(max(armed, c["at"] + FORCE))
    at = min([i for i in (real, *other) if i is not None], default=None)
    end = None if at is None else at - (at - first) % clocks + (c["delay"] + c["post"]) // per * clocks
    if c["act"] == 2 and (end is None or end > c["at"] - 8):
        if end is not None and end < c["at"] + 8:
            return ""                       # done or stopped, within the command's own delay
        return "" if status & 0x0F == 0 else f"not stopped: status {status:x}"
    if at is not None and abs(end - c["until"]) < (16 if ORDERS == 1 else 40):
        return ""                           # the signal ended with the capture
    if at is None or end > c["until"]:
        return "" if not status & 8 else f"a trigger from nothing: status {status:x}"
    want = 5 | 8 | (16 if at == real else 0)
    if status != want:
        return f"status {status:x}, expected {want:x}"
    sub = (at - first) % clocks
    if (sub1 << 16 | sub0) != sub:
        return f"trigger {sub1 << 16 | sub0} clocks into its window, expected {sub}"
    lane, back = seen[at] if at == real else (0, 0)
    if frac != lane << 8 | back:
        return f"fraction {frac:x}, expected {lane << 8 | back:x}"
    # In points from its word's start, towards 0: from the filter's middle with CIC3
    point = 256 * (sub + lane) - back + (128 * (clocks - 1) if c["order"] == 3 else 0)
    step = clocks if c["peak"] or c["hires"] else c["div"]
    if place != ((point // step if point >= 0 else -(-point // step)) & 0x7FF | (at == real) << 15):
        return f"place {place:x} for {point} / {step} with status {status:x}"
    begin = at - sub + (c["delay"] - c["pre"]) // per * clocks
    words = [w for k in range((c["pre"] + c["post"]) // per) for w in window(c, begin + k * clocks, clocks)]
    read = [int(x, 16) if "x" not in x else -1 for x in got[4:-1]]
    if read != words:
        bad = [k for k, (g, w) in enumerate(zip(read, words)) if g != w]
        return f"{len(bad)} of {len(words)} words wrong, the first at {bad[0] if bad else 'the end'}"
    if int(got[-1], 16) != (c["pre"] + c["post"]) % SIZE:
        return f"position {got[-1]} after the last read"
    if count != (at - first) // clocks * per + c["delay"] + c["post"]:
        return f"{count} words written, expected {(at - first) // clocks * per + c['delay'] + c['post']}"
    return ""


def written_at(c, k, clocks):
    """The sample at which window k is written: peak and high resolution at its end, others at their last sample."""
    start = first_of(c) + k * clocks
    if c["hires"] or c["peak"]:
        return start + clocks - 1
    return start + (c["div"] if clocks == 2 * c["div"] else 0)


def rolled(c, status, count, mid, read, clocks, per):
    """Roll: the ring holds the last words written, at their number modulo its size, until the stop; the stop takes
    effect where a force would trigger."""
    if status & 0x3F:
        return f"status {status:x} after the stop"
    wins = sum(1 for k in range(len(c["a"])) if written_at(c, k, clocks) <= c["at"] + FORCE)
    if count != wins * per:
        return f"{count} words written, expected {wins * per}"

    def word(j):
        return window(c, first_of(c) + j // per * clocks, clocks)[j % per]
    ring = {j % SIZE: word(j) for j in range(max(0, count - SIZE), count)}
    bad = [k for k, x in enumerate(read) if k % SIZE in ring and ("x" in x or int(x, 16) != ring[k % SIZE])]
    if bad:
        return f"{len(bad)} ring words wrong, the first at {bad[0]}"
    seen = int(mid[0], 16)                  # the four words before the count read while it ran
    if c["mid"]:
        # the pipeline: a word is counted 8 samples after its last (11 in high resolution, more with cic.v), a pair's
        # second one more
        d = 8 if not c["hires"] else 11 if ORDERS == 1 else 13 + 3 * c["order"]
        when = [written_at(c, k, clocks) for k in range(len(c["a"]))]
        want = sum((t <= c["mid"] - d) + (per == 2 and t <= c["mid"] - d - 1) for t in when)
        if seen != want:
            return f"{seen} words written mid-run, expected {want}"
    if c["mid"] and seen >= 4:
        got = [int(x, 16) for x in mid[1:]]
        want = [word(j) for j in range(seen - 4, seen)]
        if got != want:
            return f"mid-run words {got}, expected {want} below {seen}"
    return ""


# ---- segments (tb_seg): runs of captures in slots, with a table entry each ----

SEG_MAX = (239, 123, 62, 30, 14, 6, 2)      # N for slots of 128 << k words
BEGINS = 2                                  # from the clock a capture begins (w_begin) to its first sample (fitted)
NEXT_LONGEST = 24                           # clocks from a segment's last sample to the next begin, at most


def next_longest():
    return NEXT_LONGEST + (0 if ORDERS == 1 else 14)        # cic.v's clocks from a sample to its word


def segments(count, seed):
    """Runs for tb_seg: Single and rings, lapped many times with short slots; every format; reads while they run."""
    rnd, runs, own = random.Random(seed), [], random.Random(seed + 1000)
    for i in range(count + (count // 2 if ORDERS > 1 else 0)):  # a trial's filters in runs of their own, after the others
        k = rnd.choice((0, 0, 0, 1, 1, 2, 3, 4, 5, 6)) if i >= 7 else i
        n = rnd.choice((2, min(3, SEG_MAX[k]), SEG_MAX[k], rnd.randint(2, SEG_MAX[k]), min(5, SEG_MAX[k]))) if i >= 7 else SEG_MAX[i]
        slot = 128 << k
        ring = i % 3 != 1
        fmt, peak = rnd.choice((TWO, ONE, ILV)), rnd.random() < 0.3
        if i >= count:
            fmt, peak = (TWO, ONE)[i % 2], False
        hires = not peak and (rnd.random() < 0.3 or i >= count)
        total = rnd.choice((slot, slot, rnd.randint(2, slot), rnd.randint(2, 20)))
        pre = rnd.choice((0, total // 2, rnd.randint(0, total - 1), total - 1))
        post = total - pre
        if fmt == TWO and (peak or hires):
            pre, post = pre & ~1, max(post & ~1, 2)
        delay = rnd.choice((0, 0, 0, 2, 2 * rnd.randint(0, 60)))
        want = 2 * n if ring and n < 40 else n + 3
        div = rnd.choice((1, 1, 1, 2, 3, 5)) if total * want < 20000 else 1
        if i % 11 == 5:                     # past the 8 bits REPEAT allows
            k, slot, div, pre, post, delay, n = 0, 128, rnd.randint(256, 700), 4, 8, 0, rnd.randint(2, 6)
        order, div = with_order(own, fmt, div, hires) if i >= count else (1, div)
        if refused(dict(fmt=fmt, peak=peak, hires=hires, div=div, order=order, kind=EDGE, roll=True)):
            order = 1                       # tb_seg wants runs that start
        c = dict(fmt=fmt, peak=peak, src=rnd.randrange(2), auto=rnd.random() < 0.3, div=div, pre=pre, post=post, order=order,
                 delay=delay, hires=hires, roll=False, shift=rnd.choice((0, 1, 4)), edge=rnd.randrange(3),
                 tsrc=rnd.randrange(2), kind=rnd.choice((EDGE, EDGE, NTH, PULSE)), ac=0, level=rnd.randint(-30, 30),
                 level2=0, hyst=rnd.choice((1, 5, 12)), cond=0, t1=rnd.choice((0, 3, 40)), t2=0,
                 count=rnd.choice((1, 2, 3)), hold=rnd.choice((0, 0, 50, 700)), n=n, k=k, ring=ring, forces=[],
                 passes=i % 3 == 0)              # as tb_seg runs them
        if c["kind"] == PULSE:
            c["t1"] = 1
        clocks, per = clocks_of(c)
        one = (pre + post + delay) // per * clocks + 40
        size = min(60000, max(3000, one * want * 3 // 2))
        if i % 10 == 9:                     # no trigger but Force's: each far from the last
            at = 100 + one
            while at < size - 2 * one - 200 and len(c["forces"]) < 60:
                c["forces"].append(at)
                at += one + rnd.randint(60, 400)
        kinds = "nsq"
        both = [signal(rnd, size, kinds), signal(rnd, size, kinds)]
        if c["forces"]:
            both = [[0] * size, [0] * size]
            c["level"] = 100
        c.update(a=both[0], b=both[1], stop=rnd.choice((size - 100, size - 100, rnd.randint(size // 3, size - 100))))
        runs.append(c)
    return runs


def segment_text(c):
    mode = c["fmt"] | c["peak"] << 2 | c["src"] << 3 | c["auto"] << 4 | c["hires"] << 5 | 1 << 8
    trg = c["edge"] | c["tsrc"] << 2 | c["kind"] << 4 | c["ac"] << 8
    setup = c["n"] | c["k"] << 8 | c["ring"] << 11
    head = (mode, c["div"], c["pre"], c["post"], c["delay"], trg, c["level"], c["hyst"], c["t1"], c["hold"], c["count"],
            shift_word(c), setup, c["stop"], len(c["a"]), len(c["forces"]), *c["forces"])
    return " ".join(map(str, head)) + "\n" + " ".join(f"{(b & 255) << 8 | a & 255:04x}" for a, b in zip(c["a"], c["b"]))


def segment_captures(c, begins):
    """Every capture of a run from where each began: (trigger, real, lane and fraction, window's start, end, words of
    window k)."""
    clocks, per = clocks_of(c)
    late = begins[0] + BEGINS - FIRST           # a run's first capture may wait for a pass: the trigger forgets till then
    seen = sorted((t + late, v) for t, v in crossings(dict(c, a=c["a"][late:], b=c["b"][late:])).items())
    out, at_i = [], 0
    for b in begins:
        start = b + BEGINS + (c["order"] - 1) * clocks
        armed = start + c["pre"] // per * clocks
        while at_i < len(seen) and seen[at_i][0] < armed:
            at_i += 1
        real = seen[at_i][0] if at_i < len(seen) else None
        force = min((max(armed, f + FORCE) for f in c["forces"] if f + FORCE >= start), default=None)
        at = min((t for t in (real, force) if t is not None), default=None)
        if at is None:
            out.append(None)
            continue
        win = at - (at - start) % clocks
        lane, back = seen[at_i][1] if at == real else (0, 0)
        out.append(dict(at=at, real=at == real, frac=lane << 8 | back, win=win, sub=at - win,
                        end=win + (c["delay"] + c["post"]) // per * clocks))
    return out


def segment_words(c, cap):
    clocks, per = clocks_of(c)
    begin = cap["win"] + (c["delay"] - c["pre"]) // per * clocks
    return [w for k in range((c["pre"] + c["post"]) // per) for w in window(c, begin + k * clocks, clocks)]


def segment_check(c, lines, stats):
    """'' when a run's dump is right. Lines: B begins; R a raw read while it ran; D SEG_DONE and SEG_COUNT at the end, and the stop;
    S a segment, its entry and its words."""
    n, slots = c["n"], c["n"] + 1
    begins = [int(x) for line in lines if line[0] == "B" for x in line.split()[1:]]
    if not begins:
        return "no capture began"
    caps = segment_captures(c, begins)
    done = next((line.split()[1:] for line in lines if line[0] == "D"), None)
    if done is None:
        return "no SEG_DONE"
    word, total, stop = int(done[0], 16), int(done[1]), int(done[2])
    held, newest = word & 255, word >> 8
    if len(begins) not in (total, total + 1):
        return f"{len(begins)} begins, {total} segments"
    if not c["ring"] and (total > n or (total == n and len(begins) != n)):
        return f"Single: {total} segments, {len(begins)} begins, N {n}"
    # complete by the stop: sure before it, sure after it
    ends = [cap["end"] if cap else 10 ** 9 for cap in caps]
    if sum(e < stop - (30 if ORDERS == 1 else 45) for e in ends) > total or sum(e < stop + 10 for e in ends) < total:
        return f"{total} segments by the stop at {stop}, ends {ends[-3:]}"
    if not c["ring"] and total < n or c["ring"]:    # it must not have hung
        if len(begins) == total and not c["passes"] and stop > ends[-1] + next_longest() + 20:
            return "no capture after the last"
    for e, b in zip(ends, begins[1:]):
        if not 0 < b - e < next_longest() and not c["passes"]:
            return f"a segment ended at {e}, the next began at {b}"
    if total and (held != min(total, n) or newest != (total - 1) % slots):
        return f"held {held}, newest {newest} after {total} of {n}"
    if not total and held:
        return f"held {held} of none"

    def wrong(j, f, what):
        """Segment j (from the run's first) against its entry and words f."""
        cap = caps[j]
        want = [cap["at"] - begins[0] - BEGINS & 0xFFFF, cap["at"] - begins[0] - BEGINS >> 16, 0, cap["sub"] & 0xFFFF,
                cap["sub"] >> 16 | cap["real"] << 15, cap["frac"], 0]
        if f[1:8] != want:
            return f"{what} {j}: entry {[hex(x) for x in f[:8]]}, expected {[hex(x) for x in want]} from word 1"
        if f[0] >= 128 << c["k"]:
            return f"{what} {j}: its first word at {f[0]}"
        words = segment_words(c, cap)
        if f[8:] != words:
            bad = [k for k, (g, w) in enumerate(zip(f[8:], words)) if g != w]
            return f"{what} {j}: {len(bad)} of {len(words)} words wrong, the first {bad[:1]}"
        return ""
    dumped = 0
    for line in lines:
        p = line.split()
        if p[0] == "S":                         # the dump: held segments, the newest first
            if why := wrong(total - 1 - dumped, [int(x, 16) for x in p[2:]], "segment"):
                return why
            if int(p[1]) != (total - 1 - dumped) % slots:
                return f"dumped slot {p[1]}"
            dumped += 1
            stats["kept"] += 1
            stats["past 255"] += c["div"] > 255
        elif p[0] == "R":                       # while it ran: the newest but age, between two SEG_DONE
            d, count, after, age = int(p[1], 16), int(p[2]), int(p[3]), int(p[4])
            if count == 0:
                continue
            if d & 255 != min(count, n) or d >> 8 != (count - 1) % slots:
                return f"SEG_DONE {d:x} with SEG_COUNT {count} of {n}"
            if age >= min(count, n):
                continue
            why = wrong(count - 1 - age, [int(x, 16) for x in p[5:]], "a read while it ran:")
            if after - count <= n - 1 - age:
                stats["read whole"] += 1
                if why:
                    return why + f" ({after - count} more completed, age {age} of {n})"
            else:
                stats["read too late"] += 1
                stats["and overwritten"] += why != ""
    stats["lapped"] += total > 2 * slots
    stats["captures"] += total
    return "" if dumped == held else f"{dumped} of {held} dumped"


def segment_report(runs, lines):
    wrong, at = [], 0
    stats = dict.fromkeys(("captures", "kept", "past 255", "lapped", "read whole", "read too late", "and overwritten"), 0)
    for i, c in enumerate(runs):
        end = at
        while end < len(lines) and lines[end] != "E":
            end += 1
        if why := segment_check(c, lines[at:end], stats) if end < len(lines) else "no output":
            wrong.append(f"  run {i}: {why}; " + str({k: v for k, v in c.items() if k not in ("a", "b", "forces")}) + "\n")
        at = end + 1
    text_ = f"segments: {len(runs)} runs, " + ", ".join(f"{v} {k}" for k, v in stats.items()) + f"; {len(wrong)} wrong\n"
    return not wrong and at == len(lines) and all(v > 3 for v in stats.values()), text_ + "".join(wrong[:8])
