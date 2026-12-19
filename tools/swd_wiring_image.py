#!/usr/bin/env python3
"""Draws the SWD wiring onto the photo of the MCU's 8-pad header (docs/hardware/photos/mcu-jtag-header.png):
docs/hardware/photos/swd-wiring.jpg and the browser flasher's copy flasher/src/assets/swd-wiring.jpg.

    uv run --no-project --with pillow tools/swd_wiring_image.py
"""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
PHOTO = ROOT / "docs" / "hardware" / "photos" / "mcu-jtag-header.png"
OUTS = [ROOT / "docs" / "hardware" / "photos" / "swd-wiring.jpg", ROOT / "flasher" / "src" / "assets" / "swd-wiring.jpg"]

CROP = (600, 615, 870, 1125)  # the header and its printed names, from the photo
SCALE = 2
PAD_X = 700  # pad centres in the photo, top (3V3, square) to bottom (unlabelled)
PAD_Y = [660, 720, 780, 840, 898, 957, 1020, 1083]
MARGIN = 640  # legend column, left of the photo

# (pad index, text, colour; None: not wired)
YELLOW, ORANGE, WHITE, RED, GREY = (250, 204, 21), (249, 115, 22), (240, 240, 240), (248, 113, 113), (150, 150, 150)
ROWS = [
    (0, "3V3: do not connect", GREY),
    (1, "TRST: do not connect", GREY),
    (2, "TDI: do not connect", GREY),
    (3, "SWDIO  (printed JMS)", YELLOW),
    (4, "SWCLK  (printed CLK)", ORANGE),
    (5, "TDO: do not connect", GREY),
    (6, "NRST: do not connect (low = scope off)", RED),
    (7, "GND  (unlabeled pad)", WHITE),
]
WIRED = {3, 4, 7}
FOOT = ["The scope must be switched on."]


def font(size: int) -> ImageFont.FreeTypeFont:
    return ImageFont.truetype("/System/Library/Fonts/Helvetica.ttc", size)


def main() -> int:
    photo = Image.open(PHOTO).convert("RGB").crop(CROP)
    photo = photo.resize((photo.width * SCALE, photo.height * SCALE), Image.LANCZOS)
    foot_h = 40 * len(FOOT) + 30
    img = Image.new("RGB", (MARGIN + photo.width, photo.height + foot_h), (17, 20, 26))
    img.paste(photo, (MARGIN, 0))
    d = ImageDraw.Draw(img)
    f, fb = font(30), font(26)
    for pad, text, colour in ROWS:
        x = MARGIN + (PAD_X - CROP[0]) * SCALE
        y = (PAD_Y[pad] - CROP[1]) * SCALE
        if pad in WIRED:
            d.line([(MARGIN - 20, y), (x, y)], fill=colour, width=8)
            d.ellipse([x - 22, y - 22, x + 22, y + 22], outline=colour, width=6)
        else:
            d.line([(MARGIN - 20, y), (MARGIN + 40, y)], fill=colour, width=2)
        d.text((20, y), text, font=f, fill=colour, anchor="lm")
    for i, line in enumerate(FOOT):
        d.text((20, photo.height + 25 + 40 * i), line, font=fb, fill=WHITE, anchor="lt")
    for out in OUTS:
        out.parent.mkdir(parents=True, exist_ok=True)
        img.save(out, quality=85, optimize=True)
        print(f"{out.relative_to(ROOT)}: {img.width}x{img.height}, {out.stat().st_size // 1024} KB")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
