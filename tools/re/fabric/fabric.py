#!/usr/bin/env python3
"""Learn the EG4X20's routing and logic bits from our own TD designs, and read a bitstream back into a netlist.

    python3 tools/re/fabric/fabric.py WORK MAP.json [--hold 6]    # WORK: designs.py's folder

First learns without --hold of the designs and reads those from their images alone: "names" compares the named bits,
"switches" the source chosen for each wire, "connections" every net's driver at every logic input with TD's own netlist.
Then learns from all designs and writes the map, which trace.py uses on an unknown image.
Offline; touches no hardware. docs/gateware-tracing.md
"""
import argparse
import collections
import glob
import itertools
import json
import multiprocessing
import os
import pickle
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import fpgaio  # noqa: E402

sys.setrecursionlimit(20000)
INST = re.compile(r"// Inst:([^,]+), type=([^,]+), wl_beg=(\d+), bl_beg=(\d+)")
TILE = re.compile(r"x(\d+)y(\d+)\.(.+)")
LONG = re.compile(r"([nsew])([126])(mid|end)(\d+)")
XM, YM = 40, 71  # the last column and row
STEP = {"n": (0, 1), "s": (0, -1), "e": (1, 0), "w": (-1, 0)}
OPP = dict(n="s", s="n", e="w", w="e")
# Wires without switch bits of their own in the tile, or not resolved here.
UNSWITCHED = re.compile(r"emb|dsp|pad|slice|gclk|.*pbx|hsp|vtk|vpm|hpm|gck|[io]o?gclk|[io]p?s?clksw")
OPEN = ("none", "open", "many", "block?")  # sources that say "not known", not a wrong one
SR_LOW = ("TOP.XI320.MCUNUSED_W11B2", "TOP.XI321.MCUNUSED", "TOP.XI330.MCUNUSED_W11B2", "TOP.XI322.MCUNUSED")
PASS = {0xAAAA: "a", 0xCCCC: "b", 0xF0F0: "c", 0xFF00: "d"}  # lookup tables that hand one input on


def file_bit(b):
    """Bit within a frame: TD's log leaves out 6 bits at two places."""
    return b + 6 * (b >= 974) + 6 * (b >= 2920)


# ---- TD's files ----

def source(a, u, v):
    """Name of a link's source as seen from the tile (u, v) it arrives in."""
    x, y, s = TILE.match(a).groups()
    dx, dy = int(x) - u, int(y) - v
    m = re.fullmatch(r"([nsew])([26])mid(\d+)", s)
    if m:
        sx, sy = STEP[m[1]]
        half = int(m[2]) // 2
        if (dx, dy) == (-sx * half, -sy * half):
            return "%s%send%s" % m.groups()
    if (dx, dy) == (0, 0):
        return s
    return s + "@clk" if re.match(r"[hv]p|[hv]s|gc|io|vt", s) else "%s@%d,%d" % (s, dx, dy)


def parse(d):
    """One finished design: (tiles, bit places, links, instances); kept beside it as parsed.pkl."""
    keep = os.path.join(d, "parsed.pkl")
    if os.path.exists(keep):
        with open(keep, "rb") as f:
            return pickle.load(f)
    tiles, rel, cur = {}, {}, None
    with open(os.path.join(d, "bits.log")) as f:
        for line in f:
            m = INST.match(line)
            if m:
                cur = m.groups()
                t = re.fullmatch(r"x(\d+)y(\d+)", cur[0])
                xy = (int(t[1]), int(t[2])) if t else cur[0]
                tiles[xy] = [cur[1], int(cur[2]), int(cur[3]), set()]
            elif cur and line.endswith(")\n") and not cur[0].startswith("pll_"):  # not in the frames: pll.py
                n, p = line.rsplit(" ", 1)
                frame, bit = map(int, p[1:-2].split(","))
                tiles[xy][3].add(n)
                k = (cur[1] if t else "@" + cur[0], n)
                rel.setdefault(k, set()).add((frame - int(cur[2]), bit - int(cur[3])))
    links, insts, route, it = collections.defaultdict(dict), [], False, None
    with open(os.path.join(d, "phy.pnl")) as f:
        for line in f:
            line = line.strip()
            if line.startswith("instance "):
                it = [line[9:], "", {}, ""]
            elif it and line.startswith("model "):
                it[1] = line[6:-1]
            elif it and line.startswith("location "):
                it[3] = line[9:-1]
                insts.append(it)
                it = None
            elif it and re.match(r"\w+[:=]", line):
                k, v = re.split("[:=]", line, maxsplit=1)
                it[2][k] = v
            elif line == "route":
                route = True
            elif line == "}":
                route = False
            elif route and line.endswith(";"):
                a, b = line[:-1].split(",")
                u, v, q = TILE.match(b).groups()
                u, v = int(u), int(v)
                links[u, v][q] = source(a, u, v)
    r = tiles, rel, dict(links), insts
    part = keep + ".%d" % os.getpid()
    with open(part, "wb") as f:
        pickle.dump(r, f)
    os.replace(part, keep)
    return r


def finished(work):
    ds = [os.path.dirname(p) for p in glob.glob(os.path.join(work, "*", "s*", "ok"))]
    return sorted(ds, key=lambda d: (d.split(os.sep)[-2], int(d.rsplit("s", 1)[1])))


# ---- wires between tiles ----

def fold(x, y, d, k):
    """Where a wire begun at (x, y) towards d is after k tiles; at the chip's edge it turns back."""
    x += STEP[d][0] * k
    y += STEP[d][1] * k
    if x < 0:
        return -1 - x, y, OPP[d]
    if x > XM:
        return 2 * XM + 1 - x, y, OPP[d]
    if y < 0:
        return x, -1 - y, OPP[d]
    if y > YM:
        return x, 2 * YM + 1 - y, OPP[d]
    return x, y, d


def begins(x, y, w):
    """Possible starts (x, y, wire) of the wire seen as n2end0, e6mid3, ... at (x, y)."""
    m = LONG.fullmatch(w)
    if not m:
        return []
    d, n, k = m[1], int(m[2]), m[4]
    st = n if m[3] == "end" else n // 2
    out = []
    for q in (d, OPP[d]):
        if q in "ew":
            near = {(a, y) for a in range(max(0, x - st), min(XM, x + st) + 1)}
        else:
            near = {(x, a) for a in range(max(0, y - st), min(YM, y + st) + 1)}
        out += [(u, v, "%s%dbeg%s" % (q, n, k)) for u, v in sorted(near) if fold(u, v, q, st) == (x, y, d)]
    return out


def absolute(x, y, q):
    """(x, y, wire) of a source's name as stored in the map; None for a clock."""
    if "@" in q:
        n, o = q.split("@")
        if o == "clk":
            return None
        dx, dy = map(int, o.split(","))
        return x + dx, y + dy, n
    return x, y, q


# ---- learning ----

def learn_switches(train):
    """For every wire: the switch cell that sets it and the bits each source needs; also the tiles and bit places."""
    count, common, grid = collections.Counter(), collections.defaultdict(collections.Counter), {}
    places, total = collections.defaultdict(set), collections.defaultdict(collections.Counter)
    tiles_of, driven = collections.Counter(), collections.Counter()
    with_wire = collections.defaultdict(collections.Counter)
    for tiles, rel, links, _ in train:
        for k, o in rel.items():
            places[k] |= o
        for xy, (t, w, b, s) in tiles.items():
            grid[xy] = (t, w, b)
            if t not in ("plb", "pib"):
                continue
            tiles_of[t] += 1
            total[t].update(s)
            s = frozenset(s)
            for d, q in links.get(xy, {}).items():
                k = (t, d, q)
                count[k] += 1
                common[k].update(s)
                driven[t, d] += 1
                with_wire[t, d].update(s)
    by = collections.defaultdict(dict)
    for (t, d, q), c in count.items():
        # One odd tile in 200 doesn't take a bit out of a pattern (a4 tied to 0: 1 of 2603, 2026-12-17)
        by[t, d][q] = (frozenset(x for x, m in common[t, d, q].items() if m >= c - c // 200), c)
    switches = {}
    for (t, d), sources in by.items():
        if len(sources) == 1 or UNSWITCHED.match(d):
            continue
        cell = switch_cell(sources, with_wire[t, d], total[t], driven[t, d] / tiles_of[t])
        if cell:
            pat = {q: [sorted(x for x in b if x.startswith(cell + ".")), c] for q, (b, c) in sources.items()}
            switches.setdefault(t, {})[d] = dict(cell=cell, src=tidy(pat))
    share(switches)
    for t in switches:  # TD 2026.2 sets one more bit on global clocks than the version Owon used
        for d, bit in (("clk0", "MC17"), ("clk1", "MC14")):
            src = switches[t].get(d, dict(src={}))["src"]
            for q, (v, c) in list(src.items()):
                if q.startswith("gclk"):
                    src[q + "@clk"] = [[x for x in v if not x.endswith("." + bit)], 0]
    return dict(grid={("%d,%d" % k if isinstance(k, tuple) else k): v for k, v in grid.items()},
                off={"|".join(k): sorted(v)[0] for k, v in places.items()},
                moving=sum(len(v) > 1 for v in places.values()), sw=switches)


def switch_cell(sources, with_wire, total, rate):
    """The cell whose bits are set with every source of a wire, and stand out most against tiles without it."""
    seen, n = collections.Counter(), 0
    for b, c in sources.values():
        if c >= 4:
            n += c
            for cell in {x.rsplit(".", 1)[0] for x in b if "." in x}:
                seen[cell] += c
    best, score = None, 0
    for cell, c in seen.items():
        if c < .9 * n:
            continue
        with_it = sum(v for x, v in with_wire.items() if x.startswith(cell + "."))
        z = with_it / sum(v for x, v in total.items() if x.startswith(cell + ".")) / rate
        if z > score:
            best, score = cell, z
    return best


def tidy(pat):
    """Rarely seen sources still carry bits of the cell's other wire: keep only bits the well seen ones use."""
    good = {x for v, c in pat.values() if c >= 12 for x in v}
    if not good:
        return pat
    most = max(len(v) for v, c in pat.values() if c >= 12)
    for v in pat.values():
        if v[1] < 12 and len(v[0]) > most:
            v[0] = [x for x in v[0] if x in good]
    return {q: v for q, v in pat.items() if v[0] and (v[1] >= 12 or len(v[0]) <= most)}


def share(switches):
    """Both tile types have the same switch cells: each gets the patterns only the other has shown."""
    for t, o in (("plb", "pib"), ("pib", "plb")):
        for d, r in switches.get(t, {}).items():
            other = switches.get(o, {}).get(d)
            if not other or other["cell"] != r["cell"]:
                continue
            for q, (v, c) in list(other["src"].items()):
                if c < 8 or len(v) < 2:
                    continue
                if q not in r["src"]:
                    r["src"][q] = [v, 0]
                elif r["src"][q][1] < 8 and r["src"][q][0] != v:
                    r["src"][q] = [v, r["src"][q][1]]


def learn_wiring(data):
    """Fixed wires between blocks (pads, memories, multipliers) and the fabric, and where each source name occurs."""
    into, out, seen = {}, {}, set()
    for _, _, links, _ in data:
        for (x, y), p in links.items():
            for q, s in p.items():
                c = x if s[0] in "ew" else y
                seen.add("%s %d" % (s, c))
                seen.add("%s %s %d" % (q, s, c))
                a = absolute(x, y, s)
                if a is None:
                    continue
                if re.match(r"(pad|emb|dsp|pll)[[.]", q) and "clk" not in q:
                    into["%d %d %s" % (x, y, q)] = a
                if re.match(r"(pad|emb|dsp|pll)[[.]", a[2]) and re.fullmatch(r"[fq]\d", q):
                    out.setdefault("%d %d %s" % (x, y, q), set()).add(a)
    return dict(into=into, out={k: sorted(v) for k, v in out.items()}, seen=sorted(seen))


# ---- reading an image ----

class Image:
    """Named bits and switch settings of a raw image."""

    def __init__(self, path, db, offset=None):
        self.db = db
        self.bits, _ = fpgaio.read_bits(path, offset)
        by_type = collections.defaultdict(list)
        for k, o in db["off"].items():
            t, n = k.split("|", 1)
            by_type[t].append((n, o))
        self.named, self.used = {}, set()
        for g, (t, w, b) in db["grid"].items():
            xy = tuple(map(int, g.split(","))) if "," in g else g
            on = set()
            for n, (frame, bit) in by_type[t if isinstance(xy, tuple) else "@" + g]:
                p = (w + frame, file_bit(b + bit))
                if p in self.bits:
                    on.add(n)
                    self.used.add(p)
            if on:
                self.named[xy] = (t, on)
        self.own = {t: {d: {x for v, c in r["src"].values() for x in v} for d, r in q.items()}
                    for t, q in db["sw"].items()}

    def driver(self, xy, d):
        """Sources a switch's bits fit: all equally long best fits."""
        if xy not in self.named:
            return []
        t, on = self.named[xy]
        r = self.db["sw"].get(t, {}).get(d)
        if r is None:
            return []
        have = on & self.own[t][d]
        fits = sorted(((len(v), q) for q, (v, _) in r["src"].items() if v and set(v) <= have), reverse=True)
        best = [q for n, q in fits if n == fits[0][0]]
        return list(dict.fromkeys(q.replace("@clk", "") if q.startswith("gclk") else q for q in best))


class Net:
    """Connections of an image. A source is a tuple: ("cell", x, y, slice, "f"/"fx"/"q", 0/1), ("block", x, y, pin),
    ("clock", name, x, y), ("const", 0), ("none", wire) for an unset switch, or what stopped the search."""

    def __init__(self, image, db):
        w = db["wiring"]
        self.im, self.seen, self.memo, self.note = image, set(w["seen"]), {}, collections.Counter()

        def key(k):
            x, y, q = k.split(" ")
            return int(x), int(y), q

        self.into = {key(k): tuple(v) for k, v in w["into"].items()}
        self.out = {key(k): [tuple(a) for a in v] for k, v in w["out"].items()}

    def type_at(self, x, y):
        return self.im.named.get((x, y), self.im.db["grid"].get("%d,%d" % (x, y), ("",)))[0]

    def driven(self, x, y, w):
        return bool(self.im.driver((x, y), w))

    def root(self, x, y, w):
        """What drives a wire."""
        k = (x, y, w)
        if k not in self.memo:
            self.memo[k] = ("loop", k)
            self.memo[k] = self._root(x, y, w)
        return self.memo[k]

    def _root(self, x, y, w):
        if w == "gnd":
            return "const", 0
        if re.match(r"[io]*gclk|clk", w) and not re.fullmatch(r"clk\d", w):
            return "clock", w, x, y
        if LONG.fullmatch(w):
            c = [b for b in begins(x, y, w) if self.driven(*b)]
            if len(c) == 1:
                return self.root(*c[0])
            self.note["long wire with %d starts" % len(c)] += 1
            return ("many", tuple(c)) if c else ("open", x, y, w)
        m = re.fullmatch(r"(fx|f|q)(\d)", w)
        if m:
            if self.type_at(x, y) == "plb":
                return "cell", x, y, int(m[2]) // 2, m[1], int(m[2]) % 2
            o = self.out.get((x, y, w), [])
            if len(o) == 1:
                return ("block",) + o[0]
            self.note["block output " + ("several" if o else "unknown")] += 1
            return "block?", x, y, w
        g = self.im.driver((x, y), w)
        if len(g) > 1:
            def at(q):
                return x if q[0] in "ew" else y
            g = ([q for q in g if "%s %s %d" % (w, q, at(q)) in self.seen]
                 or [q for q in g if "%s %d" % (q, at(q)) in self.seen] or g)
        if not g:
            return "none", w
        if len(g) > 1:  # several names fit: the one whose long wire really starts somewhere
            ok = [a for a in (absolute(x, y, q) for q in g)
                  if a and (not LONG.fullmatch(a[2]) or any(self.driven(*b) for b in begins(*a)))]
            r = {self.root(*a) for a in ok}
            if len(r) == 1:
                return r.pop()
            self.note["several sources fit"] += 1
            return "many", x, y, w, tuple(ok)
        a = absolute(x, y, g[0])
        return self.root(*a) if a else ("clock", g[0], x, y)

    def on(self, x, y, bit):
        return bit in self.im.named.get((x, y), ("", ()))[1]

    def lut(self, x, y, name, k):
        return sum(1 << i for i in range(16) if self.on(x, y, "%s_S%d_%d" % (name, k, i)))

    def carry(self, x, y, k):
        return self.on(x, y, "MC1_RIPMODE0_S%d" % k)

    def tables(self, x, y, k, o, i):
        """Names of the lookup tables behind a logic output."""
        if k < 2:
            return ["LUT%d" % i] if o == "f" else ["LUT0", "LUT1"]
        if o == "fx":
            return ["LUTG%d" % i]
        both = self.on(x, y, "MC1_F%dMUXLUT5_S%d" % (i, k))
        return ["LUTF%d" % i, "LUTG%d" % i] if both else ["LUTF%d" % i]

    def through(self, g, depth=0):
        """Past lookup tables that only hand one input on."""
        if g[0] != "cell" or g[4] == "q" or depth > 20:
            return g
        _, x, y, k, o, i = g
        if self.carry(x, y, k) or k < 2 and o == "fx":
            return g
        t = {self.lut(x, y, n, k) for n in self.tables(x, y, k, o, i)}
        pin = PASS.get(t.pop()) if len(t) == 1 else None
        return self.through(self.root(x, y, pin + str(2 * k + i)), depth + 1) if pin else g

    def src(self, x, y, w):
        return self.through(self.root(x, y, w))

    def inputs(self, g):
        """("reg", "carry" or "lut", {pin: source}) of a cell's output; only the inputs its function depends on."""
        _, x, y, k, o, i = g
        j = 2 * k + i
        if o == "q":
            d = "mi"
            first = k == 0 and self.on(x, y, "TOP.XI390.NET%d" % (97 if i else 104))
            if first or self.on(x, y, "MC1_DI%d_S%d" % (i, k)):
                d = "f"
            if i == 0 and k < 2 and self.on(x, y, "MC1_FX0_S1" if k else "TOP.XI389.NET104"):
                d = "fx"
            data = self.src(x, y, "mi%d" % j) if d == "mi" else self.through(("cell", x, y, k, d, i))
            return "reg", {"d": data, "ce": self.src(x, y, "ce%d" % k), "sr": self.src(x, y, "sr%d" % k),
                           "clk": self.root(x, y, "clk%d" % (k // 2))}
        if self.carry(x, y, k):
            return "carry", {c + str(j): self.src(x, y, c + str(j)) for c in ("abcde" if k > 1 else "abcd")}
        ins, names = {}, self.tables(x, y, k, o, i)
        for nm in names:
            t, jj = self.lut(x, y, nm, k), 2 * k + int(nm[-1])
            for b, c in enumerate("abcd"):
                if any((t >> q & 1) != (t >> (q ^ 1 << b) & 1) for q in range(16)):
                    ins[c + str(jj)] = self.src(x, y, c + str(jj))
        if len(names) == 2:
            c = "mi%d" % (2 * k) if k < 2 else "e%d" % j
            ins[c] = self.src(x, y, c)
        return "lut", ins

    def setup(self, g):
        """How a register works: its value when reset, and whether reset is synchronous, reset and enable active low,
        and the clock's falling edge used."""
        _, x, y, k, _, i = g
        return dict(value=int(not self.on(x, y, "MC1_SR%d_S%d" % (i, k))), sync=self.on(x, y, "MC1_SYNCMODE_S%d" % k),
                    sr_low=self.on(x, y, SR_LOW[k]), ce_low=self.on(x, y, "TOP.XI%d.MCS%d" % (321 + k // 2, k % 2)),
                    falling=self.on(x, y, "MC1_CLK_%d" % k))

    def cone(self, g, limit=4000):
        """Registers, balls and blocks an output depends on through logic alone, and the number of cells between."""
        seen, todo, leaf = set(), [g], set()
        while todo and len(seen) < limit:
            c = todo.pop()
            if c in seen:
                continue
            seen.add(c)
            if c[0] != "cell" or c[4] == "q":
                leaf.add(c)
            else:
                todo += self.inputs(c)[1].values()
        return leaf, len(seen) - len(leaf)

    def value(self, g, env, memo):
        """Value of a source, env giving the leaves'; KeyError where a leaf is missing or a carry chain is met."""
        if g in memo:
            return memo[g]
        if g in env:
            return env[g]
        if g[0] == "const":
            return g[1]
        if g[0] == "none":
            return getattr(self, "unset", 1)        # a wire nothing is found to drive reads 1 on the chip
        if g[0] != "cell" or g[4] == "q":
            raise KeyError(g)
        kind, ins = self.inputs(g)
        if kind != "lut":
            raise KeyError(g)
        _, x, y, k, o, i = g
        v = {p: self.value(c, env, memo) for p, c in ins.items()}
        names = self.tables(x, y, k, o, i)
        nm = names[0]
        if len(names) == 2:
            nm = names[v["mi%d" % (2 * k) if k < 2 else "e%d" % (2 * k + i)]]
        jj = 2 * k + int(nm[-1])
        at = sum(v.get(c + str(jj), 0) << b for b, c in enumerate("abcd"))
        memo[g] = self.lut(x, y, nm, k) >> at & 1
        return memo[g]

    def table(self, g, limit=14):
        """(leaves, truth table); None for the table past limit leaves or where it can't be worked out."""
        leaf = sorted((c for c in self.cone(g, 200)[0] if c[0] not in ("const", "none")), key=str)
        if len(leaf) > limit:
            return leaf, None
        try:
            return leaf, [self.value(g, dict(zip(leaf, v)), {}) for v in itertools.product((0, 1), repeat=len(leaf))]
        except KeyError:
            return leaf, None


# ---- checks on designs left out ----

def netlist(d):
    """From TD's netlist: every net's pins as (model, place), pin."""
    place, nets, cur, pins = {i[0]: (i[1], i[3]) for i in parse(d)[3]}, [], None, False
    with open(os.path.join(d, "phy.pnl")) as f:
        for line in f:
            t = line.strip()
            if line.startswith("\tnet "):
                cur = []
                nets.append(cur)
            elif cur is not None and t == "pin":
                pins = True
            elif t == "}":
                pins = False
            elif cur is not None and pins and t.endswith(";"):
                i, p = t[:-1].split(", ")
                cur.append((place[i], p))
    return nets


def check_design(args):
    d, db = args
    im, r = Image(os.path.join(d, "x.bin"), db), collections.Counter()
    tiles, _, links, _ = parse(d)
    for xy, (_, _, _, s) in tiles.items():
        got = im.named.get(xy, ("", set()))[1]
        r["names right"] += len(s & got)
        r["names missed"] += len(s - got)
        r["names too many"] += len(got - s)
    for xy, p in links.items():
        t = im.named.get(xy, ("",))[0]
        for q, real in p.items():
            if q not in db["sw"].get(t, {}):
                continue
            g = im.driver(xy, q)
            r["switches " + ("right" if g == [real] else "with a source never seen" if real not in db["sw"][t][q]["src"]
                             else "ambiguous" if real in g else "wrong" if g else "open")] += 1
    n = Net(im, db)
    for pins in netlist(d):
        drv = [(m, at, p) for (m, at), p in pins
               if re.fullmatch(r"(f|q|fx)\[\d\]|di|diq\[\d\]|do[ab]\[\d+\]|p\[\d+\]", p)]
        if len(drv) != 1:
            continue
        m, at, p = drv[0]
        x, y, k = map(int, re.findall(r"\d+", at))
        want = ("cell", x, y, k, p.split("[")[0], int(p[-2])) if "slice" in m else None
        for (m2, at2), q in pins:
            z = re.fullmatch(r"([abcde]|mi)\[(\d)\]|(ce|sr)", q)
            if "slice" not in m2 or not z:
                continue
            u, v, j = map(int, re.findall(r"\d+", at2))
            g = n.root(u, v, z[1] + str(2 * j + int(z[2])) if z[1] else z[3] + str(j))
            if g != want:
                g = n.through(g)
            right = g == want if want else g[0] == "block" and g[3].split(".", 1)[-1] == p
            r["connections " + ("right" if right else "open" if g[0] in OPEN else "wrong")] += 1
    return d, r


def check(db, held, jobs):
    total = collections.Counter()
    with multiprocessing.Pool(jobs) as pool:
        for d, r in pool.imap(check_design, [(h, db) for h in held]):
            print(d, dict(r))
            total += r
    print("all %d designs left out: %s" % (len(held), dict(total)))
    return total


def learn(data):
    db = learn_switches(data)
    db["wiring"] = learn_wiring(data)
    return db


def load(path):
    with open(path) as f:
        return json.load(f)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("work")
    p.add_argument("map")
    p.add_argument("--hold", type=int, default=6, help="designs left out for the check (default 6)")
    p.add_argument("--jobs", type=int, default=4)
    a = p.parse_args()
    ds = finished(a.work)
    if a.hold < 1 or len(ds) < 10 * a.hold:
        sys.exit("%d finished designs in %s: too few to leave %d out" % (len(ds), a.work, a.hold))
    with multiprocessing.Pool(a.jobs) as pool:
        data = pool.map(parse, ds, 1)
    held = ds[5::len(ds) // a.hold][:a.hold]
    bad = check(learn([x for d, x in zip(ds, data) if d not in held]), held, a.jobs)
    db = learn(data)
    with open(a.map, "w") as f:
        json.dump(db, f, separators=(",", ":"))
    print("map from all %d designs: %d tiles, %d bit names (%d of them in more than one place)"
          % (len(data), len(db["grid"]), len(db["off"]), db["moving"]))
    sys.exit(bool(bad["connections wrong"]))


if __name__ == "__main__":
    main()
