#!/usr/bin/env python3
"""High resolution's filters (rtl/cic.v, docs/gateware-cic.md): order 1, the plain sum, to 3. The benches' model, bit for
bit, and by itself the figures of the trial. Standard library only.

    python3 gateware/sim/cic_model.py        # alias rejection, droop, noise, widths, steps, the trigger's place
"""
import math
import random

FS = 125e6                              # samples a second and channel
IN_BITS = 8
SHORTEST = {1: 1, 2: 3, 3: 5}           # clocks a window the design needs


def total(x, n, k):
    """The filter's value at x's last sample: k moving sums of n samples, one after another. x holds the k (n - 1) + 1
    samples the value depends on."""
    assert len(x) == k * (n - 1) + 1
    x = list(x)
    for _ in range(k):
        run, out = sum(x[:n - 1]), []
        for i in range(n - 1, len(x)):
            run += x[i]
            out.append(run)
            run -= x[i - n + 1]
        x = out
    return x[0]


def word(v, shift):
    """A record's word: rounded half up, shifted, clipped to 16 bits."""
    return max(-32768, min(32767, v + (1 << shift >> 1) >> shift)) & 0xFFFF


def gain_shift(n, k):
    """ACQ_SHIFT as the firmware chooses it: the smallest that leaves n^k samples at 256 or fewer."""
    s = 0
    while n ** k > 256 << s:
        s += 1
    return s


def width(n, k):
    """Bits the sums need: 8 and the gain's."""
    return IN_BITS + math.ceil(k * math.log2(n))


def longest(w, k):
    """The longest window sums of w bits hold."""
    n = int(round(2 ** ((w - IN_BITS) / k)))
    while n ** k > 1 << w - IN_BITS:
        n -= 1
    return n


# ---- tb_cic: values of the block alone ----

def cases(seed, long, orders):
    """Runs for tb_cic: [(order, two, shift, window, windows, the samples)]."""
    rnd, out = random.Random(seed), []

    def add(k, two, n, count, kind, shift=None):
        size = n * count + 40
        best = gain_shift(n, k)
        if shift is None:
            shift = rnd.choice((best, best, best, max(0, best - rnd.randint(1, 3)), rnd.randint(0, 63), 0))

        def lane():
            if kind == "n":
                return [rnd.randint(-128, 127) for _ in range(size)]
            if kind == "s":
                amp, per = rnd.uniform(3, 127), rnd.uniform(2, 4 * n)
                return [round(amp * math.sin(2 * math.pi * i / per)) for i in range(size)]
            if kind == "q":                 # full scale both ways
                per = rnd.randint(1, 3 * n)
                return [127 if i // per % 2 else -128 for i in range(size)]
            v = rnd.choice((-128, 127))
            return [v] * size
        out.append((k, two, shift, n, count, lane(), lane()))
    built = [k for k in (1, 2, 3) if orders >> k - 1 & 1]
    for k in built:
        for two in (0, 1):
            low = max(SHORTEST[k], 2 if two else 1)
            for n in range(low + (low & two), low + 14, 1 + two):       # two channels' windows are even
                add(k, two, n, 60, "nsqc"[n // (1 + two) % 4])
                add(k, two, n, 60, "n", gain_shift(n, k))
            for _ in range(12):
                add(k, two, rnd.randint(low, 200) // 2 * 2 + 2, 12, rnd.choice("nsqc"))
        top = longest(48, k) if k > 1 else 1 << 25
        add(k, 1, min(top // 2 * 2, 8190), 5, "c", gain_shift(min(top // 2 * 2, 8190), k))
        add(k, 1, min(top // 2 * 2, 8190), 5, "q", gain_shift(min(top // 2 * 2, 8190), k))
        if long and k == 2:                 # the sums' last bit, both signs
            add(k, 1, 1 << 20, 4, "c", gain_shift(1 << 20, k))
    return out


def text(c):
    k, two, shift, n, count, a, b = c
    return f"{k} {two} {shift} {n} {count} {len(a)}\n" + " ".join(
        f"{(y & 255) << 8 | x & 255:04x}" for x, y in zip(a, b))


def expected(c):
    """The words, A's then B's, of every window but the k - 1 that fill the filter."""
    k, two, shift, n, count, a, b = c
    out = []
    for w in range(k - 1, count):
        end = (w + 1) * n
        for lane in (a, b)[:1 + two]:
            out.append(word(total(lane[end - k * (n - 1) - 1:end], n, k), shift))
    return out


def report(runs, lines):
    wrong, words = [], 0
    for i, (c, line) in enumerate(zip(runs, lines)):
        got, want = [int(x, 16) if "x" not in x else -1 for x in line.split()], expected(c)
        words += len(want)
        if got != want:
            at = next((j for j, (g, w) in enumerate(zip(got, want)) if g != w), min(len(got), len(want)))
            wrong.append(f"  run {i}: {len(got)} words of {len(want)}, the first wrong {at}; order {c[0]}, two {c[1]}, "
                         f"shift {c[2]}, window {c[3]}\n")
    text_ = f"filters: {len(runs)} runs, {words} words, {len(wrong)} wrong\n"
    return len(lines) == len(runs) and not wrong and words > 1000, text_ + "".join(wrong[:8])


# ---- the figures ----

def response(f, n, k):
    """|H| at f (Hz), 1 at DC."""
    x = math.pi * f / FS
    s = math.sin(x)
    return 1.0 if abs(s) < 1e-15 else abs(math.sin(n * x) / (n * s)) ** k


def db(x):
    return 20 * math.log10(x) if x > 0 else float("-inf")


def alias_db(f, n, k):
    return -db(response(f, n, k))


def worst_alias(n, k, band):
    """The least rejection of what folds into 0 to band x the output rate, over every image below FS / 2."""
    out = FS / n
    worst = 1e9
    for m in range(1, n // 2 + 1):
        for f in (m * out - band * out, m * out + band * out):
            if out / 2 < f <= FS / 2:
                worst = min(worst, alias_db(f, n, k))
    return worst


def noise_gain(n, k):
    """White noise's RMS out over in."""
    h = [1]
    for _ in range(k):
        acc = [0]
        for v in h + [0] * (n - 1):
            acc.append(acc[-1] + v)
        h = [acc[i + 1] - acc[max(0, i + 1 - n)] for i in range(len(h) + n - 1)]
    return math.sqrt(sum(v * v for v in h)) / n ** k


def compensated(f, n, k):
    """With the shortest compensation, 3 taps at the output rate: -c, 1 + 2 c, -c with c = k / 24, flat to f^2."""
    c = k / 24
    return response(f, n, k) * abs(1 + 2 * c - 2 * c * math.cos(2 * math.pi * f * n / FS))


def square_alias(f, n, k, points=40000):
    """A square of f at full swing through the filter at FS / n: (the alias of its fundamental against the largest line of
    the output but it, in dB) by the words' own DFT, 8-bit samples."""
    out = FS / n
    alias = abs(f - round(f / out) * out)
    count = min(points, 4000)
    size = count * n + k * n
    x = [100 if math.sin(2 * math.pi * f * (i + 0.37) / FS) >= 0 else -100 for i in range(size)]
    for _ in range(k):                      # running sums over the whole signal
        acc, o = 0, []
        for i, v in enumerate(x):
            acc += v - (x[i - n] if i >= n else 0)
            o.append(acc)
        x = o
    y = [v / n ** k for v in x[k * n - 1::n]][:count]
    win = [0.5 - 0.5 * math.cos(2 * math.pi * (i + 0.5) / len(y)) for i in range(len(y))]

    def line(fr):
        re = sum(v * w * math.cos(2 * math.pi * fr / out * i) for i, (v, w) in enumerate(zip(y, win)))
        im = sum(v * w * math.sin(2 * math.pi * fr / out * i) for i, (v, w) in enumerate(zip(y, win)))
        return 2 * math.hypot(re, im) / sum(win)
    return -db(line(alias) / (100 * 4 / math.pi))


def step(n, k, at):
    """The words of a step from -100 to 100, at samples into a window, in counts: the last one before it, then k + 2."""
    x = [-100] * (k * n + at) + [100] * ((k + 2) * n)
    return [total(x[e - k * (n - 1) - 1:e], n, k) / n ** k for e in range(k * n, (2 * k + 3) * n, n) if e <= len(x)][:k + 3]


def place_error(n, k, corrected):
    """A ramp through the level: where the record's line crosses it less the trigger's place, in points."""
    x = [i / n for i in range(-6 * n, 6 * n)]           # crosses 0 at sample 6 n, the start of window 6
    v = [total(x[e - k * (n - 1) - 1:e], n, k) / n ** k for e in range(k * n, len(x) + 1, n)]
    first = k - 1                                       # the window the first value belongs to
    i = next(i for i in range(len(v) - 1) if v[i] <= 0 < v[i + 1])
    cross = first + i - v[i] / (v[i + 1] - v[i])
    return cross - (6 + ((n - 1) / 2 / n if corrected and k == 3 else 0))


def main():
    name = {1: "sum", 2: "CIC2", 3: "CIC3"}
    print("The case of the brief: 1 MS/s (DIV 125), a square of 892.857 kHz, its alias at 107.143 kHz")
    for k in (1, 2, 3):
        print(f"  {name[k]:5} {alias_db(892857, 125, k):5.1f} dB by formula, {square_alias(892857, 125, k):5.1f} dB "
              "in the words of the 8-bit square")
    print("\nLeast rejection, dB, of what folds into 0 to 0.1, 0.25 and 0.4 of the output rate; gain at 0.1, 0.25, 0.4 and 0.5 "
          "of it, dB, and with the 3-tap compensation; noise, bits gained")
    for n in (3, 5, 13, 25, 125, 250, 2500):
        for k in (1, 2, 3):
            if n < SHORTEST[k]:
                continue
            al = [worst_alias(min(n, 250), k, b) for b in (0.1, 0.25, 0.4)]
            dr = [db(response(b * FS / n, n, k)) for b in (0.1, 0.25, 0.4, 0.5)]
            fir = [db(compensated(b * FS / n, n, k)) for b in (0.1, 0.25, 0.4, 0.5)]
            print(f"  N {n:5} {name[k]:5}" + "".join(f"{v:7.1f}" for v in al) + "  " + "".join(f"{v:7.2f}" for v in dr) +
                  "  " + "".join(f"{v:7.2f}" for v in fir) + f"  {-math.log2(noise_gain(min(n, 2500), k)):6.2f}")
    print("\nIn Hi-res a division has 500 values. A sine too fast for the rate looks like one of so many cycles a division; its "
          "height, of 200 rows sent in, in rows; and what the droop takes from a true sine there, %")
    for cycles in (1, 5, 10, 25, 50, 125):
        r = [(200 * 10 ** (-min(alias_db(FS / 125 * (m + s * cycles / 500), 125, k) for m in (1, 2) for s in (-1, 1)) / 20),
              100 * (1 - response(FS / 125 * cycles / 500, 125, k))) for k in (1, 2, 3)]
        print(f"  {cycles:4}: " + ", ".join(f"{name[k]} {r[k - 1][0]:7.3f} rows {r[k - 1][1]:6.3f} %" for k in (1, 2, 3)))
    print("\nBits the sums need, by DIV of one channel (16 divisions in 8000 values); two channels' windows are the same length")
    tbs = (("10 us", 3), ("50 us", 13), ("100 us", 25), ("1 ms", 250), ("10 ms", 2500), ("20 ms", 5000), ("50 ms", 12500),
           ("100 ms", 25000), ("1 s", 250000), ("2 s", 500000), ("5 s", 1250000), ("10 s", 2500000), ("DIV's end", 2 ** 24 - 1),
           ("two at it", 2 ** 25 - 2))
    for tb, n in tbs:
        print(f"  {tb:10} N {n:8}: " + ", ".join(f"{name[k]} {width(n, k)}" for k in (1, 2, 3)))
    for w in (32, 36, 40, 44, 48, 52, 56):
        print(f"  {w} bits hold CIC2 to N {longest(w, 2)}, CIC3 to {longest(w, 3)}")
    print("\nA step of -100 to 100, 40 samples into a window of 125: the words")
    for k in (1, 2, 3):
        print(f"  {name[k]:5} " + ", ".join(f"{v:.2f}" for v in step(125, k, 40)))
    print("\nWhere the record crosses the level, less the trigger's place, in points (a ramp)")
    for n in (5, 25, 125):
        print(f"  N {n:4}: " + ", ".join(f"{name[k]} {place_error(n, k, True):+.3f}" for k in (1, 2, 3)) +
              f"; CIC3 without its half window {place_error(n, 3, False):+.3f}")


if __name__ == "__main__":
    main()
