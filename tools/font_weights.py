#!/usr/bin/env python3
"""Compare IBM Plex Sans weights as the scope would draw them: 1-bit hinted (ui_fonts.py's render) beside the
antialiased look OpenOSC has, a card and the top bar, at 1x and 3x.
Usage: uv run --no-project --with pillow tools/font_weights.py OUT.png  (needs third_party/ibm-plex-sans-1.3.6.zip,
fetched by tools/ui_fonts.py)"""
import io
import sys
import zipfile
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ZIP = Path(__file__).resolve().parent.parent / "third_party" / "ibm-plex-sans-1.3.6.zip"
TTF = "ibm-plex-sans/fonts/complete/ttf/IBMPlexSans-%s.ttf"
WEIGHTS = ["Regular", "Text", "Medium", "SemiBold"]
BG, PANEL, TEXT, MUTED, YELLOW = (12, 16, 30), (28, 36, 56), (230, 232, 240), (150, 160, 180), (255, 225, 0)


def sample(ttf, mono):
    """A 2-card strip and a top-bar line, 170 x 50 px, as the scope draws them."""
    img = Image.new("RGB", (170, 50), BG)
    d = ImageDraw.Draw(img)
    d.fontmode = "1" if mono else "L"
    small, medium = ImageFont.truetype(io.BytesIO(ttf), 12), ImageFont.truetype(io.BytesIO(ttf), 13)
    d.text((4, 2), "TRIG  1V  500mV  µs", font=medium, fill=YELLOW)
    for i, (t, v) in enumerate([("Scale CH1", "1V 1.0ms"), ("Trigger", "CH1 AUTO")]):
        x = 2 + i * 82
        d.rectangle((x, 18, x + 76, 49), fill=PANEL)
        d.text((x + 4, 20), t, font=small, fill=MUTED)
        d.text((x + 4, 33), v, font=medium, fill=YELLOW if i else TEXT)
    return img


def main():
    z = zipfile.ZipFile(ZIP)
    rows = []
    for w in WEIGHTS:
        ttf = z.read(TTF % w)
        rows.append((w, sample(ttf, True), sample(ttf, False)))
    W, H = 170, 50
    out = Image.new("RGB", (90 + 2 * W + 2 * 3 * W + 50, len(rows) * (3 * H + 14) + 20), (60, 60, 60))
    d = ImageDraw.Draw(out)
    d.text((90, 2), "1x 1-bit       1x antialiased (OpenOSC)", fill=(255, 255, 255))
    d.text((90 + 2 * W + 20, 2), "3x 1-bit", fill=(255, 255, 255))
    d.text((90 + 2 * W + 30 + 3 * W, 2), "3x antialiased", fill=(255, 255, 255))
    for i, (w, mono, aa) in enumerate(rows):
        y = 18 + i * (3 * H + 14)
        d.text((4, y + 4), w, fill=(255, 255, 255))
        out.paste(mono, (90, y))
        out.paste(aa, (90 + W + 10, y))
        out.paste(mono.resize((3 * W, 3 * H), Image.NEAREST), (90 + 2 * W + 20, y))
        out.paste(aa.resize((3 * W, 3 * H), Image.NEAREST), (90 + 2 * W + 30 + 3 * W, y))
    out.save(sys.argv[1])


if __name__ == "__main__":
    main()
