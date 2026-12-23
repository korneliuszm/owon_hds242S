"""What averaging (rtl/average.v) must give, bit for bit: random captures for tb_avg and the check of every average after
every walk. Written from docs/gateware-design.md, not from the RTL."""
import random

HALF = 512              # words in half of tb_avg's record
MARGIN = 4              # points captured before the record's first
EXTRA = 8               # and in all beyond its points


def make(count, seed):
    """Runs of captures: one setting, then one go each; a run may be cut by a restart in the middle of a walk."""
    rnd, runs = random.Random(seed), []
    for i in range(count):
        two = rnd.random() < 0.5
        points = rnd.choice((1, 2, 3, rnd.randint(4, 60), rnd.randint(4, 60), 256 if two else 500))
        log2n = i % 5 + 1
        noise = rnd.choice((0, 0.3, 2, 200))
        base = [[rnd.uniform(-128, 127) for _ in range(points + EXTRA)] for _ in range(2)]
        real = rnd.choice((1.0, 1.0, 0.8))
        caps = []
        for _ in range(rnd.choice((2, 5, 2 ** log2n + 2, 40 if points < 70 else 6))):
            data = [[max(-128, min(127, round(v + rnd.gauss(0, noise)))) for v in ch] for ch in base]
            if two:
                words = [(b & 255) << 8 | a & 255 for a, b in zip(*data)]
            else:
                a = data[0] + [0]
                words = [(a[k + 1] & 255) << 8 | a[k] & 255 for k in range(0, points + EXTRA, 2)]
            cut = rnd.randint(1, 3 * points + 20) if rnd.random() < 0.06 else 0
            caps.append(dict(first=rnd.randrange(HALF), place=rnd.choice((-255, -128, -127, 0, 127, 128, 511,
                             rnd.randint(-255, 511))), real=rnd.random() < real, cut=cut, words=words))
        runs.append(dict(two=two, points=points, log2n=log2n, busy=rnd.choice((0, 0, 3)), caps=caps))
    return runs


def text(r):
    out = [f"{int(r['two'])} {r['points'] * (1 + r['two'])} {r['log2n']} {r['busy']} {len(r['caps'])}"]
    for c in r["caps"]:
        out.append(f"{c['first']} {c['place']} {int(c['real'])} {c['cut']} {len(c['words'])}")
        out.append(" ".join(f"{w:04x}" for w in c["words"]))
    return "\n".join(out)


def signed(v, bits):
    return v - (1 << bits) if v >> (bits - 1) & 1 else v


def report(runs, lines):
    """(passed, text): each walk's count, full flag and averages, and what averaging did to the noise's rounding."""
    wrong, walks, at, stats = [], 0, 0, {"replaced": 0, "cut": 0, "full": 0}
    for i, r in enumerate(runs):
        count, avg, n = 0, [], r["points"]
        for j, c in enumerate(r["caps"]):
            got = lines[at].split() if at < len(lines) else []
            at += 1
            if c["cut"] and got[:1] == ["cut"]:         # a restart before the walk's end
                count = 0
                stats["cut"] += 1
                continue
            skip = MARGIN + (c["place"] + 128 >> 8)      # the sample nearest the trigger
            if r["two"]:
                new = [signed(w >> s & 255, 8) for w in c["words"][skip:skip + n] for s in (0, 8)]
            else:
                new = [signed(w >> s & 255, 8) for w in c["words"] for s in (0, 8)][skip:skip + n]
            if not c["real"] or count == 0:             # it replaces the average
                avg = [256 * v for v in new]
                stats["replaced"] += j > 0 and not c["real"]
            else:
                g = min(r["log2n"], next(k for k in range(6) if 2 ** k >= min(count + 1, 32)))
                avg = [a + (256 * v - a + (1 << g >> 1) >> g) for a, v in zip(avg, new)]
            count = count + 1 if c["real"] else 0
            full = count >= 2 ** r["log2n"]
            stats["full"] += full
            walks += 1
            want = [str(count), str(int(full))] + [f"{a & 0xFFFF:04x}" for a in avg]
            if got != want:
                bad = [k for k, (x, y) in enumerate(zip(got, want)) if x != y]
                wrong.append(f"  run {i} capture {j}: {len(got)} of {len(want)} fields, the first wrong {bad[:1]}; "
                             f"two {r['two']} points {n} N {2 ** r['log2n']} place {c['place']} first {c['first']}\n")
    ok = not wrong and at == len(lines) and walks > 300 and all(v > 5 for v in stats.values())
    return ok, (f"averaging: {walks} walks, " + ", ".join(f"{v} {k}" for k, v in stats.items()) +
                f"; {len(wrong)} wrong\n" + "".join(wrong[:8]))
