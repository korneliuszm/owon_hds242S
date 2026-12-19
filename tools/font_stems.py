#!/usr/bin/env python3
"""Stem widths of a font drawn as ui_fonts.py draws it (FreeType's hinted 1-bit render): for each size, the width of every
vertical stem in glyphs that have them, and the glyphs whose stems differ from the size's usual width.
Usage: uv run --no-project --with pillow --with freetype-py tools/font_stems.py [FONT.ttf|Weight ...] [--sizes 10-18]
  [--autohint]  (FreeType's own auto-hinter in place of the font's hints)
  A bare weight (Regular, Text, Medium) is IBM Plex Sans from third_party/ibm-plex-sans-1.3.6.zip; default Regular."""
import io
import sys
import zipfile
from collections import Counter
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ZIP = Path(__file__).resolve().parent.parent / "third_party" / "ibm-plex-sans-1.3.6.zip"
TTF = "ibm-plex-sans/fonts/complete/ttf/IBMPlexSans-%s.ttf"
GLYPHS = "lidbhkmnpqruHIEFLTDBPRNMKU14"  # upright stems; curves and diagonals left out


def mono(face, ch, px):
    """The glyph by freetype-py, auto-hinted, 1 bit, into an image."""
    import freetype
    face.set_pixel_sizes(0, px)
    face.load_char(ch, freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_MONO | freetype.FT_LOAD_FORCE_AUTOHINT)
    b = face.glyph.bitmap
    img = Image.new("L", (4 * px, 4 * px), 0)
    for y in range(b.rows):
        for x in range(b.width):
            if b.buffer[y * b.pitch + x // 8] & (0x80 >> (x % 8)):
                img.putpixel((px + x, px + y), 255)
    return img


def stems(font, ch, px, face=None):
    """Widths of the glyph's vertical stems: runs of adjacent columns each holding a vertical ink run >= 55 % of its ink height."""
    if face:
        img = mono(face, ch, px)
    else:
        img = Image.new("L", (4 * px, 4 * px), 0)
        d = ImageDraw.Draw(img)
        d.fontmode = "1"
        d.text((px, 3 * px), ch, font=font, fill=255, anchor="ls")
    p = img.load()
    ys = [y for x in range(img.width) for y in range(img.height) if p[x, y]]
    if not ys:
        return []
    need = 0.55 * (max(ys) - min(ys) + 1)
    tall = []
    for x in range(img.width):
        best = run = 0
        for y in range(img.height):
            run = run + 1 if p[x, y] else 0
            best = max(best, run)
        tall.append(best >= need)
    out, w = [], 0
    for t in tall + [False]:
        if t:
            w += 1
        elif w:
            out.append(w)
            w = 0
    return out


def load(arg):
    if arg.endswith((".ttf", ".otf")):
        return Path(arg).name, Path(arg).read_bytes()
    return "Plex " + arg, zipfile.ZipFile(ZIP).read(TTF % arg)


def main():
    args = sys.argv[1:]
    lo, hi = 10, 18
    auto = "--autohint" in args
    if auto:
        args.remove("--autohint")
    if "--sizes" in args:
        i = args.index("--sizes")
        lo, hi = map(int, args[i + 1].split("-"))
        del args[i:i + 2]
    for name, ttf in map(load, args or ["Regular"]):
        print(name + (", FreeType auto-hinter" if auto else ""))
        face = None
        if auto:
            import freetype
            face = freetype.Face(io.BytesIO(ttf))
        for px in range(lo, hi + 1):
            font = ImageFont.truetype(io.BytesIO(ttf), px)
            per = {ch: stems(font, ch, px, face) for ch in GLYPHS}
            widths = Counter(w for ws in per.values() for w in ws)
            usual = widths.most_common(1)[0][0]
            odd = "".join(ch for ch, ws in per.items() if any(w != usual for w in ws))
            cap = font.getbbox("H", anchor="ls")
            hist = " ".join(f"{w}px:{n}" for w, n in sorted(widths.items()))
            print(f"  {px:2d} px (cap {-cap[1]:2d}): {hist:22s} {'uniform' if not odd else 'differ: ' + odd}")


if __name__ == "__main__":
    main()
