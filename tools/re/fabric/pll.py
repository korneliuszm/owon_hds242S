#!/usr/bin/env python3
"""Read the PLL settings of an EG4X20 image.

    python3 tools/re/fabric/pll.py WORK IMAGE...      # WORK/plls/s*, from designs.py

The settings stand after the configuration frames, 32 bytes per PLL, sent many times over. Which bit is which is learned
from the designs in WORK, and every divider and phase of theirs must read back as their Verilog has it.
docs/gateware-tracing.md
"""
import glob
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import fpgaio  # noqa: E402

PLACE = {0: "x0y0", 1: "x0y71", 2: "x40y71", 3: "x40y0"}
RECORD = 36


def records(path):
    """{place: record} of the PLLs an image sets."""
    with open(path, "rb") as f:
        d = f.read()
    p = d.find(fpgaio.SYNC) + 4
    while True:
        while d[p:p + 1] == b"\0":
            p += 1
        n = int.from_bytes(d[p + 2:p + 4], "big")
        if d[p] != 0xEC:
            p += 4 + n
            continue
        p = fpgaio.read_frames(d, p, n)[1]
        if n == fpgaio.FRAMES:
            break
    out = {}
    for m in re.finditer(rb"\xed\x00\x01[\x00-\x03]", d[p:]):
        a = d[p + m.end():p + m.end() + RECORD]
        if any(a) and a == d[p + m.end() + RECORD:p + m.end() + 2 * RECORD]:
            out.setdefault(PLACE[m[0][3]], a)
    return out


def named(design):
    """{place: (32 bytes as TD names their bits)}."""
    out, cur = {}, None
    with open(os.path.join(design, "bits.log")) as f:
        for line in f:
            m = re.match(r"// Inst:(\S+),", line)
            if m:
                cur = out.setdefault(m[1][6:], bytearray(32)) if m[1].startswith("pll_m_") else None
            m = re.match(r"\S+ \((\d+),(\d+)\)", line)
            if m and cur is not None:
                cur[int(m[1])] |= 1 << int(m[2])
    return out


def written(design):
    """The settings in a design's Verilog: [(reference, feedback, [divider or None], [phase], [fine phase])]."""
    with open(os.path.join(design, "top.v")) as f:
        text = f.read()
    out = []
    for m in re.finditer(r"EG_PHY_PLL #\((.*?)\) p\d", text, re.S):
        def g(k, t=m[1]):
            return int(re.search(r"\.%s\((\d+)\)" % k, t)[1])
        on = [re.search(r'CLKC%d_ENABLE\("(\w+)"' % i, m[1])[1] == "ENABLE" for i in range(5)]
        out.append((g("REFCLK_DIV"), g("FBCLK_DIV"), [g("CLKC%d_DIV" % i) if on[i] else None for i in range(5)],
                    [g("CLKC%d_CPHASE" % i) for i in range(5)], [g("CLKC%d_FPHASE" % i) for i in range(5)]))
    return out


def learn(work):
    """{(row, bit): place in the record}."""
    pairs = []
    for ok in glob.glob(os.path.join(work, "plls", "s*", "ok")):
        d = os.path.dirname(ok)
        names, rec = named(d), records(os.path.join(d, "x.bin"))
        if set(names) != set(rec):
            sys.exit("%s: PLLs %s by name, %s in the image" % (d, sorted(names), sorted(rec)))
        pairs += [(names[k], rec[k]) for k in names]
    col = {}
    for i in range(8 * RECORD):
        col.setdefault(tuple(a[i // 8] >> (7 - i % 8) & 1 for _, a in pairs), i)
    at = {}
    for r in range(32):
        for c in range(8):
            v = tuple(b[r] >> c & 1 for b, _ in pairs)
            if len(set(v)) > 1 and v in col:
                at[r, c] = col[v]
    return at, len(pairs)


def read(rec, at):
    r = [0] * 32
    for (y, c), i in at.items():
        r[y] |= (rec[i // 8] >> (7 - i % 8) & 1) << c
    fine = (r[18] | r[19] << 8)
    on = [True, bool(r[23] & 8), bool(r[20] & 32), bool(r[23] & 4), bool(r[22] & 8)]
    return (r[1] + 1, r[2] + 1, [r[4 + 2 * i] + 1 if on[i] else None for i in range(5)],
            [r[3 + 2 * i] for i in range(5)], [((fine >> 3 * i & 7) - 5) % 8 for i in range(5)])


def alike(a, b):
    return a[:3] == b[:3] and all(d is None or (a[3][i], a[4][i]) == (b[3][i], b[4][i]) for i, d in enumerate(a[2]))


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    at, n = learn(sys.argv[1])
    good = 0
    for ok in glob.glob(os.path.join(sys.argv[1], "plls", "s*", "ok")):
        d = os.path.dirname(ok)
        got = [read(r, at) for r in records(os.path.join(d, "x.bin")).values()]
        good += sum(any(alike(w, g) for g in got) for w in written(d))
    print("%d of the %d PLLs in %s read back as written" % (good, n, sys.argv[1]))
    for path in sys.argv[2:]:
        for place, rec in records(path).items():
            ref, fb, div, cph, fph = read(rec, at)
            print("%s PLL %s: reference / %d, feedback / %d" % (path, place, ref, fb))
            for i in range(5):
                if div[i]:
                    late = (cph[i] + 1) % div[i]
                    print("   output %d: / %d, late by %d + %d/8 VCO periods" % (i, div[i], late, fph[i]))
    sys.exit(good != n)


if __name__ == "__main__":
    main()
