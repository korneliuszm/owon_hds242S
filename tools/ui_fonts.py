#!/usr/bin/env python3
"""Generate src/ui/fonts.c (two X11 misc-fixed fonts, public domain, and our own seven-segment digits) and
src/ui/fonts_text.c (the main image's text: Adobe's Helvetica bitmaps from X11, Adobe/DEC licence; and the meter's unit
in IBM Plex Sans Medium, SIL OFL 1.1).

Usage: uv run --no-project --with pillow tools/ui_fonts.py <dir with 6x10.bdf and 7x13B.bdf> [src/ui]
The BDF files come from https://gitlab.freedesktop.org/xorg/font/misc-misc (COPYING: "Public domain font.
Share and enjoy."). Plex is IBM's release archive, fetched into third_party/ and checked against its SHA-256. Only the
generated C files (and the licences, src/ui/COPYING-AdobeHelvetica.txt and src/ui/OFL-IBMPlexSans.txt) are committed.
Helvetica and Symbol are xorg/font/adobe-75dpi and adobe-100dpi at their 1.0.4 tags, fetched into third_party/adobe/
and checked against their SHA-256.
"""
import hashlib
import io
import sys
import urllib.request
import zipfile
from pathlib import Path

PLEX_URL = "https://github.com/IBM/plex/releases/download/%40ibm%2Fplex-sans%401.3.6/ibm-plex-sans.zip"
PLEX_SHA256 = "a52bd405930040a6bfdb5c8aff67f1b7205538999986e2186d8f8895ca6a5de1"
PLEX_TTF = "ibm-plex-sans/fonts/complete/ttf/IBMPlexSans-%s.ttf"
# The text fonts, Helvetica at 12 and 14 px (owner, 2026-12-05: hand-drawn bitmaps over hinted Plex,
# tools/font_stems.py). Our name, the text font's file and tag, the Symbol font beside it (Ω, arrows): cap heights 9, 11.
HELV_FONTS = [("helv_12", "adobe-75dpi", "helvR12.bdf", "symb12.bdf"), ("helv_14", "adobe-100dpi", "helvR10.bdf", "symb10.bdf")]
ADOBE_URL = "https://gitlab.freedesktop.org/xorg/font/%s/-/raw/font-%s-1.0.4/%s"
ADOBE_SHA256 = {
    "adobe-75dpi/helvR12.bdf": "1bd45b638693202a2f1877183039a13c9bb66cfd90a69a739099cbdf9c466ee5",
    "adobe-75dpi/symb12.bdf": "4fed3c6cd28d0ed4a93c83cd2f4c3f22fbbb753a7a3b1913f3432a4c2a21a457",
    "adobe-100dpi/helvR10.bdf": "8974855b72a59c8ef21b1773c86e350f6b7ec976ac6d09c37bc910f1ecb0e347",
    "adobe-100dpi/symb10.bdf": "82561679369f154d11327f35b44b3649cf2dc659bf61fd35885270c4178f7324",
    "adobe-75dpi/COPYING": "bf6d862672b4fcc86f3f38bc138ad44e52d52207dd8689b8d3701630fc331194",
}
SYMBOL_CODES = {0x03A9: 0x57}  # Adobe Symbol's Ω; the arrows are ours (arrow())

# Glyphs after 0x7E, coded from 0x80 (keep in step with UI_GLYPH_* in src/ui/fonts.h)
EXTRAS = [
    ("MICRO", 0x00B5), ("OHM", 0x03A9), ("DEGREE", 0x00B0), ("PLUSMINUS", 0x00B1),
    ("LEFT", 0x2190), ("UP", 0x2191), ("RIGHT", 0x2192), ("DOWN", 0x2193),
    ("TRI_UP", 0x25B2), ("TRI_DOWN", 0x25BC), ("TRI_RIGHT", 0x25B6),
    ("RISE", None), ("FALL", None),
    ("SPEAKER_L", None), ("SPEAKER_R", None), ("DIODE_L", None), ("DIODE_R", None),  # two cells each
    ("OHM_L", None), ("OHM_R", None),
    ("M_L", None), ("M_R", None),  # a two-cell m for the meter's big unit: one cell fits only two bold stems
]

ARROWS = ("LEFT", "UP", "RIGHT", "DOWN")
SEG_CHARS = "0123456789-.: OLEr"


DWIDTHS = {}  # (file, code): the glyph's advance, for proportional BDF fonts


def read_bdf(path):
    w = h = xo = yo = asc = 0
    glyphs, cur, enc, rows = {}, None, None, None
    for line in Path(path).read_text(encoding="latin-1").splitlines():
        k, _, v = line.partition(" ")
        if k == "FONTBOUNDINGBOX":
            w, h, xo, yo = map(int, v.split())
        elif k == "FONT_ASCENT":
            asc = int(v)
        elif k == "ENCODING":
            enc = int(v)
        elif k == "DWIDTH":
            dw = int(v.split()[0])
        elif k == "BBX":
            cur = list(map(int, v.split()))
        elif k == "BITMAP":
            rows = []
        elif k == "ENDCHAR":
            glyphs[enc] = (cur, rows)
            DWIDTHS[(path, enc)] = dw
            rows = None
        elif rows is not None:
            rows.append(int(line, 16))
    return w, h, asc, glyphs


def raster(w, h, asc, entry):
    """Glyph as h rows of w booleans in the font's cell, baseline at row asc."""
    cell = [[False] * w for _ in range(h)]
    (bw, bh, bx, by), rows = entry
    nbytes = (bw + 7) // 8
    for i, bits in enumerate(rows):
        r = asc - (by + bh) + i
        for j in range(bw):
            if bits & (1 << (nbytes * 8 - 1 - j)) and 0 <= r < h and 0 <= bx + j < w:
                cell[r][bx + j] = True
    return cell


def edge(w, h, asc, rising):
    """Our edge symbol: low and high levels joined by a step with an arrowhead, cap height tall."""
    cell = [[False] * w for _ in range(h)]
    top, bot = asc - (asc * 3) // 4 - 1, asc - 1
    mid = (w - 2) // 2  # the last column stays free, as in the X fonts
    for r in range(top, bot + 1):
        cell[r][mid] = True
    hi, lo = (top, bot) if rising else (bot, top)
    for c in range(mid, w - 1):
        cell[hi][c] = True
    for c in range(0, mid + 1):
        cell[lo][c] = True
    tip = (top + bot) // 2 - (1 if rising else -1)
    step = 1 if rising else -1
    for k in (1, 2):
        r = tip + k * step
        for c in range(mid - k + 1, mid + k):
            cell[r][c] = True
    return cell


def triangle(w, h, asc, kind):
    cell = [[False] * w for _ in range(h)]
    n = min(w - 1, asc - 2) // 2 * 2 + 1  # odd base
    top = asc - n // 2 - (asc - n // 2) // 3 - 1
    for i in range(n // 2 + 1):
        for j in range(-i, i + 1):
            if kind == "up":
                cell[top + i][(w - 1) // 2 + j] = True
            elif kind == "down":
                cell[top + n // 2 - i][(w - 1) // 2 + j] = True
            else:
                cell[top + n // 2 + j][1 + n // 2 - i] = True
    return cell


def arrow(w, h, asc, cap, kind):
    """Our 1 px arrow, cap height tall (Symbol's reach 3 px past the capitals and would make the cell taller)."""
    cell = [[False] * w for _ in range(h)]
    k = min(3, (w - 1) // 2)  # head length
    if kind in ("UP", "DOWN"):
        cx, top = (w - 1) // 2, asc - cap
        for y in range(top, asc):
            cell[y][cx] = True
        tip = top if kind == "UP" else asc - 1
        for i in range(1, k + 1):
            y = tip + i if kind == "UP" else tip - i
            cell[y][cx - i] = cell[y][cx + i] = True
    else:
        mid = asc - (cap + 1) // 2  # a blank column each side, so "←→" stay two arrows
        for x in range(1, w - 1):
            cell[mid][x] = True
        tip = 1 if kind == "LEFT" else w - 2
        for i in range(1, k + 1):
            x = tip + i if kind == "LEFT" else tip - i
            cell[mid - i][x] = cell[mid + i][x] = True
    return cell


def icon(w, h, asc, kind):
    """Our continuity (speaker) and diode icons, two cells wide, cap height tall; split into halves by the caller."""
    cell = [[False] * (2 * w) for _ in range(h)]
    top, bot = asc - (asc * 3) // 4 - 1, asc - 1
    mid, hh, right = (top + bot) // 2, (bot - top) // 2, 2 * w - 2  # the last column stays free

    def col(c, k):
        for r in range(mid - k, mid + k + 1):
            cell[r][c] = True

    if kind == "OHM":  # a wide omega for the meter's F3 key: a ring open at the bottom, legs, outward feet
        cx, cy = right / 2, top + (bot - top) * 0.42
        rx, ry, thick = right / 2 - 2.2, (bot - top) * 0.40 + 0.3, 0.36 if h > 10 else 0.42
        foot_y = bot
        for r in range(top, bot + 1):
            for c in range(0, right + 1):
                nx, ny = (c - cx) / rx, (r - cy) / ry
                d = (nx * nx + ny * ny) ** 0.5
                if 1 - thick < d <= 1.05 and not (ny > 0.55 and abs(nx) < 0.6):
                    cell[r][c] = True
        legs = [round(cx - rx * 0.62), round(cx + rx * 0.62)]
        for i, x in enumerate(legs):
            for r in range(round(cy + ry * 0.6), foot_y + 1):
                cell[r][x] = True
            for c in range(min(x, x + (-2 if i == 0 else 2)), max(x, x + (-2 if i == 0 else 2)) + 1):
                cell[foot_y][max(0, min(right, c))] = True
    elif kind == "DIODE":  # lead, triangle pointing right, cathode bar, lead
        xa = (right + 1 - (2 * hh + 1)) // 2
        for c in range(xa - 1, xa + 2 * hh + 2):
            cell[mid][c] = True
        for i in range(2 * hh):
            col(xa + i, (2 * hh - i) // 2)
        col(xa + 2 * hh, hh)
    else:  # speaker: box, cone, one sound arc (a second one read as a bracket, owner 2026-11-30)
        b = max(1, hh // 2)
        for c in range(0, 2):
            col(c, b)
        cone = hh + 1
        for i in range(cone):
            col(2 + i, b + (hh - b) * (i + 1) // cone)
        cx = 1 + cone
        for r_arc in ((right - cx) / 2 + 1.0,):
            for r in range(top, bot + 1):
                for c in range(cx + 1, right + 1):
                    d = ((c - cx) ** 2 + (r - mid) ** 2) ** 0.5
                    if abs(d - r_arc) < 0.55 and abs(r - mid) <= hh - 1:
                        cell[r][c] = True
    used = [c for c in range(2 * w) if any(row[c] for row in cell)]
    shift = (2 * w - (used[-1] - used[0] + 1)) // 2 - used[0]  # centred, so neighbours keep a gap
    return [[row[c - shift] if 0 <= c - shift < 2 * w else False for c in range(2 * w)] for row in cell]


def wide_m(w, h, asc, glyphs):
    """The font's own n with a second arch on its right stem, centred in two cells."""
    n = raster(w, h, asc, glyphs[0x6E])
    base = next(row for row in reversed(n) if any(row))  # a row through both stems
    starts = [c for c in range(w) if base[c] and (c == 0 or not base[c - 1])]
    k = starts[-1] - starts[0]
    cell = [[(c < w and row[c]) or (k <= c < k + w and row[c - k]) for c in range(2 * w)] for row in n]
    used = [c for c in range(2 * w) if any(row[c] for row in cell)]
    shift = (2 * w - (used[-1] - used[0] + 1)) // 2 - used[0]
    return [[row[c - shift] if 0 <= c - shift < 2 * w else False for c in range(2 * w)] for row in cell]


def bdf_font(path):
    w, h, asc, glyphs = read_bdf(path)
    out, missing = [], []
    for code in range(0x20, 0x7F):
        out.append(raster(w, h, asc, glyphs[code]))
    for name, cp in EXTRAS:
        if cp is not None and cp in glyphs:
            out.append(raster(w, h, asc, glyphs[cp]))
        elif name[:-2] in ("SPEAKER", "DIODE", "OHM"):
            half = 0 if name.endswith("_L") else w
            out.append([row[half:half + w] for row in icon(w, h, asc, name[:-2])])
        elif name in ("M_L", "M_R"):
            half = 0 if name.endswith("_L") else w
            out.append([row[half:half + w] for row in wide_m(w, h, asc, glyphs)])
        elif name in ("RISE", "FALL"):
            out.append(edge(w, h, asc, name == "RISE"))
        elif name.startswith("TRI_"):
            missing.append(name)
            out.append(triangle(w, h, asc, name[4:].lower()))
        else:
            sys.exit(f"{path}: no U+{cp:04X} for {name}")
    return w, h, asc, out, missing


# Seven-segment digits: cell SW x SH, segment thickness T (bevelled ends), 1-px gaps between segments
SW, SH, T = 36, 64, 7
MINUS_W = 30  # narrower than a digit, so "-199.99" and a 3x unit fit the 320-px screen
SEGS = {  # a b c d e f g
    "0": "abcdef", "1": "bc", "2": "abged", "3": "abgcd", "4": "fgbc", "5": "afgcd", "6": "afgedc",
    "7": "abc", "8": "abcdefg", "9": "abcdfg", "-": "g", "O": "abcdef", "L": "fed", "E": "afged", "r": "eg",
}


def inside(px, py, poly):
    hit = False
    for i in range(len(poly)):
        (x1, y1), (x2, y2) = poly[i], poly[i - 1]
        if (y1 > py) != (y2 > py) and px < (x2 - x1) * (py - y1) / (y2 - y1) + x1:
            hit = not hit
    return hit


def hseg(x0, x1, yc):
    h = T / 2
    return [(x0, yc), (x0 + h, yc - h), (x1 - h, yc - h), (x1, yc), (x1 - h, yc + h), (x0 + h, yc + h)]


def vseg(xc, y0, y1):
    h = T / 2
    return [(xc, y0), (xc + h, y0 + h), (xc + h, y1 - h), (xc, y1), (xc - h, y1 - h), (xc - h, y0 + h)]


def seg_glyph(ch):
    w = MINUS_W if ch == "-" else SW
    l, r, t, b, m = T / 2, w - T / 2, T / 2, SH - T / 2, SH / 2
    g = 1.5
    polys = {
        "a": hseg(l + g, r - g, t), "g": hseg(l + g, r - g, m), "d": hseg(l + g, r - g, b),
        "f": vseg(l, t + g, m - g), "b": vseg(r, t + g, m - g),
        "e": vseg(l, m + g, b - g), "c": vseg(r, m + g, b - g),
    }
    cell = [[False] * SW for _ in range(SH)]
    if ch == ".":
        for y in range(SH - T, SH):
            for x in range(0, T):
                cell[y][x] = True
        return cell, T + 1
    if ch == ":":
        for yc in (SH // 3, 2 * SH // 3):
            for y in range(yc - T // 2, yc - T // 2 + T):
                for x in range(0, T):
                    cell[y][x] = True
        return cell, T + 1
    for s in SEGS.get(ch, ""):
        for y in range(SH):
            for x in range(SW):
                if inside(x + 0.5, y + 0.5, polys[s]):
                    cell[y][x] = True
    return cell, w


def fetch_plex(root):
    """IBM's archive in third_party/ (downloaded once, checked every time), opened."""
    path = root / "third_party" / "ibm-plex-sans-1.3.6.zip"
    if not path.exists():
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(urllib.request.urlopen(PLEX_URL).read())
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != PLEX_SHA256:
        sys.exit(f"{path}: SHA-256 differs from the pinned release")
    z = zipfile.ZipFile(io.BytesIO(data))
    return z


def adobe(root, rel):
    """One of Adobe's X11 files, fetched once into third_party/adobe/ and checked every time."""
    path = root / "third_party" / "adobe" / rel
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        repo, name = rel.split("/")
        path.write_bytes(urllib.request.urlopen(ADOBE_URL % (repo, repo, name)).read())
    if hashlib.sha256(path.read_bytes()).hexdigest() != ADOBE_SHA256[rel]:
        sys.exit(f"{path}: SHA-256 differs from the pinned release")
    return path


def bdf_source(text, symbol):
    """A glyph source for prop_font from a BDF and its Symbol companion: CH -> (ink from the pen, advance)."""
    _, _, _, main = read_bdf(text)
    _, _, _, sym = read_bdf(symbol)

    def glyph(ch):
        cp = ord(ch)
        path, table, code = (symbol, sym, SYMBOL_CODES[cp]) if cp in SYMBOL_CODES else (text, main, cp)
        if code not in table:
            sys.exit(f"{path}: no glyph for U+{cp:04X}")
        (bw, bh, bx, by), rows = table[code]
        nbytes = (bw + 7) // 8
        ink = {(bx + j, i - (by + bh)) for i, bits in enumerate(rows) for j in range(bw)
               if bits & (1 << (nbytes * 8 - 1 - j))}
        return ink, DWIDTHS[(path, code)]
    return glyph


def prop_font(glyph, px, bold=False):
    """A proportional font from GLYPH (bdf_source) at pixel size PX, in a cell as tall as the set's ink:
    (height, ascent, [(rows, width)]). BOLD: each glyph again 1 px to the right."""
    pad, base = 2 * px, 4 * px
    side = round(px * 0.6)  # our drawn symbols' cell width (two for the icons)
    own = {"OHM_L": "Ω", "M_L": "m"}  # the font's own Ω and m are the meter's wide ones
    chars = [chr(c) for c in range(0x20, 0x7F)] + [  # triangles are ours, as for the fixed fonts
        chr(cp) if cp and not name.startswith("TRI_") and name not in ARROWS else own.get(name, name)
        for name, cp in EXTRAS]
    cap = -min(y for _, y in glyph("H")[0])
    raw = []
    for ch in chars:
        if len(ch) > 1:
            raw.append(None)
            continue
        pen, adv = glyph(ch)
        ink = {(pad + x, base + y) for x, y in pen}
        if bold:
            ink |= {(x + 1, y) for x, y in ink}
        raw.append((ink, adv))  # bold at Regular's spacing: the cards hold the same text
    rows = [y for r in raw if r for _, y in r[0]]
    top, bottom = min(rows), max(rows)
    h, a = bottom - top + 1, base - top
    out = []
    for ch, r in zip(chars, raw):
        if r is None:  # our own symbols, in the fixed fonts' cell shapes at this font's height
            name = ch
            if name in ARROWS:  # left and right as long as a capital is tall, plus their blank columns
                aw = cap + 2 if name in ("LEFT", "RIGHT") else side
                out.append((arrow(aw, h, a, cap, name), aw))
            elif name in ("RISE", "FALL"):
                out.append((edge(side, h, a, name == "RISE"), side))
            elif name.startswith("TRI_"):
                out.append((triangle(side, h, a, name[4:].lower()), side))
            elif name[:-2] in ("SPEAKER", "DIODE"):
                half = 0 if name.endswith("_L") else side
                out.append(([row[half:half + side] for row in icon(side, h, a, name[:-2])], side))
            elif name in ("OHM_R", "M_R"):  # the font's own glyph is the left half: the right one is empty
                out.append(([[] for _ in range(h)], 0))
            else:
                sys.exit(f"no rule for {name}")
            continue
        ink, adv = r
        left = min([x for x, _ in ink] + [pad])  # a glyph reaching left of the pen moves right, its advance grows
        right = max([x for x, _ in ink] + [pad + adv - 1])
        w = max(adv + pad - left, right - left + 1)
        out.append(([[(x, y) in ink for x in range(left, left + w)] for y in range(top, bottom + 1)], w))
    return h, a, out


def text_c(root, dest):
    z = fetch_plex(root)
    (dest / "OFL-IBMPlexSans.txt").write_bytes(z.read("ibm-plex-sans/LICENSE.txt"))
    (dest / "COPYING-AdobeHelvetica.txt").write_bytes(adobe(root, "adobe-75dpi/COPYING").read_bytes())
    parts = ["// Generated by tools/ui_fonts.py: do not edit. Text: Adobe Helvetica and Symbol, X11 75 and 100 dpi bitmaps",
             "// (xorg/font/adobe-75dpi, adobe-100dpi 1.0.4; Copyright Adobe Systems, Digital Equipment Corporation; licence",
             "// in src/ui/COPYING-AdobeHelvetica.txt). The meter's unit: IBM Plex Sans 1.3.6 at 1 bit, SIL Open Font",
             "// License 1.1, src/ui/OFL-IBMPlexSans.txt. Reserved Font Name \"Plex\".",
             '#include "fonts.h"', ""]
    for name, repo, text, symbol in HELV_FONTS:
        px = int(name.split("_")[1])
        weight = f"Helvetica {text[:-4]}, {repo}"
        h, a, glyphs = prop_font(bdf_source(adobe(root, f"{repo}/{text}"), adobe(root, f"{repo}/{symbol}")), px)
        cw = max(w for _, w in glyphs)
        data, place = trim_rows(name, glyphs)
        if any(len(cell) != h for cell, _ in glyphs):
            sys.exit(f"{name}: a glyph's height differs")
        widths = ", ".join(str(w) for _, w in glyphs)
        parts += [f"static const uint8_t {name}_bits[] = {{", c_bytes(data), "};",
                  f"static const uint8_t {name}_widths[] = {{{widths}}};",
                  f"static const uint16_t {name}_place[] = {{", c_halves(place), "};",
                  f"const gfx_font_t font_{name} = {{  // {weight}, {px} px, {h} rows",
                  f"    .height = {h}, .width = {cw}, .row_bytes = {(cw + 7) // 8}, .spacing = 0, .ascent = {a},",
                  f"    .extra = {len(EXTRAS)}, .widths = {name}_widths, .bits = {name}_bits,",
                  f"    .place = {name}_place,", "};", ""]
        print(f"font_{name}: {h} rows, cell {cw}, {len(data) + 2 * len(place) + len(glyphs)} bytes")
    parts += plex_unit(z.read(PLEX_TTF % UNIT_WEIGHT), UNIT_EM)
    (dest / "fonts_text.c").write_text("\n".join(parts))


# The meter's unit beside its seven-segment reading (owner, 2026-12-05: Plex digits came out half the height seven
# segments reach, so the reading stays seven segments; this replaced the medium font drawn at 2x)
UNIT_EM, UNIT_WEIGHT = 30, "Medium"
UNIT_CHARS = "pnmkMVAFHz\x80\x81"  # the prefixes, the units, then UI_MICRO and UI_OHM's codes
UNIT_CODES = {"\x80": "\u00b5", "\x81": "\u03a9"}


def plex_unit(ttf, px):
    """font_plex_unit: UNIT_CHARS in a cell as wide as the widest, rows from the tallest ink to the deepest (p, µ)."""
    from PIL import Image, ImageDraw, ImageFont
    font = ImageFont.truetype(io.BytesIO(ttf), px)
    asc, _ = font.getmetrics()
    imgs = []
    for ch in UNIT_CHARS:
        g = UNIT_CODES.get(ch, ch)
        w = max(round(font.getlength(g)), 1)
        img = Image.new("1", (w + px, 3 * px), 0)
        d = ImageDraw.Draw(img)
        d.fontmode = "1"  # hinted 1 bit, as the text fonts
        d.text((0, px + asc), g, font=font, fill=1, anchor="ls")
        imgs.append((img, w))
    ink = [y for img, _ in imgs for y in range(img.height) if any(img.getpixel((x, y)) for x in range(img.width))]
    top, bottom = min(ink), max(ink)
    h, cw = bottom - top + 1, max(w for _, w in imgs)
    cells = [[[x < img.width and bool(img.getpixel((x, y))) for x in range(cw)] for y in range(top, bottom + 1)]
             for img, _ in imgs]
    data, place = trim_rows("plex_unit", [(cell, w) for cell, (_, w) in zip(cells, imgs)])
    widths = ", ".join(str(w) for _, w in imgs)
    print(f"font_plex_unit: {h} rows, cell {cw}, {len(data) + 2 * len(place) + len(imgs)} bytes")
    return ["static const uint8_t unit_bits[] = {", c_bytes(data), "};",
            f"static const uint8_t unit_widths[] = {{{widths}}};",
            "static const uint16_t unit_place[] = {", c_halves(place), "};",
            f"const gfx_font_t font_plex_unit = {{  // {UNIT_WEIGHT}, {px} px, {h} rows: the meter's unit",
            f"    .height = {h}, .width = {cw}, .row_bytes = {(cw + 7) // 8}, .spacing = 0, .ascent = {px + asc - top},",
            f'    .chars = "{UNIT_CHARS.encode("unicode_escape").decode()}", .widths = unit_widths, .bits = unit_bits,',
            "    .place = unit_place,", "};", ""]


def pack(cell, width):
    nbytes = (width + 7) // 8
    out = []
    for row in cell:
        v = 0
        for j in range(nbytes * 8):
            v = (v << 1) | (1 if j < len(row) and row[j] else 0)
        out += [(v >> (8 * (nbytes - 1 - k))) & 0xFF for k in range(nbytes)]
    return out


def trim_rows(name, glyphs):
    """(CELL, WIDTH) glyphs without their blank rows above and below, each in (WIDTH + 7) // 8 bytes a row: the bytes,
    and gfx_font_t's place[]: where each glyph starts (11 bits) and its first row (5 bits), with an end entry."""
    data, place = [], []
    for cell, w in glyphs:
        if any(any(row[w:]) for row in cell):
            sys.exit(f"{name}: ink beyond a glyph's width")
        ink = [y for y, row in enumerate(cell) if any(row)] or [0]
        place.append(len(data) | ink[0] << 11)
        if any(map(any, cell)):
            data += pack([(row + [False] * w)[:w] for row in cell[ink[0]:ink[-1] + 1]], w)
        if len(data) > 0x7FF or ink[0] > 31:
            sys.exit(f"{name}: place[] is too narrow")
    return data, place + [len(data)]


def share_rows(cells, width):
    """A font without its repeats: (each different row once, each cell row's class, per glyph its row for each class).
    Cell rows that are alike in every glyph share a class, so a glyph lists one row a class, not one a cell row."""
    glyphs = [[tuple(pack([row], width)) for row in cell] for cell in cells]
    rows = sorted({row for g in glyphs for row in g})
    columns = list(zip(*glyphs))  # per cell row: that row in every glyph
    classes = list(dict.fromkeys(columns))
    if len(rows) > 256 or len(classes) > 255:
        sys.exit("share_rows: an index passes a byte")
    return [b for row in rows for b in row], [classes.index(c) for c in columns], \
        [[rows.index(c[g]) for c in classes] for g in range(len(glyphs))]


def c_bytes(data):
    lines = []
    for i in range(0, len(data), 16):
        lines.append("    " + " ".join(f"0x{b:02X}," for b in data[i:i + 16]))
    return "\n".join(lines)


def c_halves(data):
    return "\n".join("    " + " ".join(f"0x{v:04X}," for v in data[i:i + 12]) for i in range(0, len(data), 12))


def main():
    root = Path(__file__).resolve().parent.parent
    src = Path(sys.argv[1])
    dest_dir = Path(sys.argv[2]) if len(sys.argv) > 2 else root / "src/ui"
    dest = dest_dir / "fonts.c"
    parts = ["// Generated by tools/ui_fonts.py: do not edit. Small and medium are X11 misc-fixed 6x10 and 7x13B",
             "// (public domain, xorg/font/misc-misc); large is our own seven-segment design.",
             '#include "fonts.h"', ""]
    for name, file, desc in (("fixed_small", "6x10.bdf", "6x10"), ("fixed_medium", "7x13B.bdf", "7x13 bold")):
        w, h, asc, glyphs, missing = bdf_font(src / file)
        for m in missing:
            print(f"{file}: own glyph for {m}")
        data = [b for g in glyphs for b in pack(g, w)]
        parts += [f"static const uint8_t {name}_bits[] = {{", c_bytes(data), "};",
                  f"const gfx_font_t font_{name} = {{  // {desc}",
                  f"    .height = {h}, .width = {w}, .row_bytes = {(w + 7) // 8}, .spacing = 0, .ascent = {asc},",
                  f"    .extra = {len(EXTRAS)}, .bits = {name}_bits,", "};", ""]
    cells = [seg_glyph(c) for c in SEG_CHARS]
    data, line, index = share_rows([cell for cell, _ in cells], SW)
    widths = ", ".join(str(w) for _, w in cells)
    chars = SEG_CHARS.replace("\\", "\\\\")
    parts += ["#ifndef FLASH_FOR_LOADER",
              f"static const uint8_t large_bits[] = {{  // {len(data) // ((SW + 7) // 8)} different rows", c_bytes(data), "};",
              "static const uint8_t large_map[] = {", f"    // each row's class, 0-{len(index[0]) - 1}", c_bytes(line),
              "    // per glyph, the row of large_bits for each class", c_bytes([i for g in index for i in g]), "};",
              f"static const uint8_t large_widths[] = {{{widths}}};",
              f"const gfx_font_t font_large = {{  // seven segments, {SW}x{SH}",
              f"    .height = {SH}, .width = {SW}, .row_bytes = {(SW + 7) // 8}, .spacing = 5, .ascent = {SH},",
              f"    .classes = {len(index[0])}, .map = large_map,",
              f'    .chars = "{chars}", .widths = large_widths, .bits = large_bits,', "};", "#endif", ""]
    print(f"font_large: {SH} rows, cell {SW}, {len(data) + len(line) + sum(map(len, index)) + len(cells)} bytes")
    dest.write_text("\n".join(parts))
    text_c(root, dest_dir)
    print(f"wrote {dest} and {dest_dir / 'fonts_text.c'}")


if __name__ == "__main__":
    main()
