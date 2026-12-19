#!/usr/bin/env python3
"""Font study: OpenOSC's IBM Plex Sans (its lv_font_conv files, 4 bpp) drawn as our 4-bit overlay could show it, over a
ui_preview screen: full antialiasing (OpenOSC's LCD, which our panel can't do), one mid shade (needs a free palette
slot) and 1 bit. Also prints the most colour changes in a row for each, as the FPGA garbles rows with many
(docs/internals.md "UI toolkit").

    uv run --no-project --with pillow tools/font_mockup.py <OpenOSC>/src/ui/fonts build-host/ui-preview out.png
"""
import argparse
import re
from pathlib import Path

from PIL import Image, ImageDraw

W, H = 320, 240


def rgb(c565: int) -> tuple[int, int, int]:
    r, g, b = c565 >> 11 & 0x1F, c565 >> 5 & 0x3F, c565 & 0x1F
    return (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)


# The Standard scheme (src/ui/gfx.h GFX_PALETTE_STANDARD) by our names
P = {k: rgb(v) for k, v in zip(
    ["BG", "PANEL", "CH1", "CH2", "SELECT", "TEXT", "MUTED", "FRAME", "ACCENT", "GREEN", "RED", "VIOLET", "PINK"],
    [0x0884, 0x1927, 0xFF20, 0x6E3E, 0x228F, 0xE75E, 0x8CD6, 0x4A69, 0xFC87, 0x4EF0, 0xEA28, 0xA45F, 0xF396])}
P["BLACK"] = (0, 0, 0)


def mix(a, b, t):
    return tuple(round(x * t + y * (1 - t)) for x, y in zip(a, b))


class LvFont:
    """An lv_font_conv C file (--bpp 4 --no-compress): glyph bitmaps packed without row padding."""

    def __init__(self, path: Path):
        src = path.read_text()
        body = re.search(r"glyph_bitmap\[\]\s*=\s*\{(.*?)\};", src, re.S).group(1)
        self.bits = bytes(int(v, 16) for v in re.findall(r"0x[0-9a-fA-F]+", body))
        self.dsc = [tuple(int(v) for v in m) for m in re.findall(
            r"\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), \.box_h = (\d+), "
            r"\.ofs_x = (-?\d+), \.ofs_y = (-?\d+)", src)]
        self.line_height = int(re.search(r"\.line_height = (\d+)", src).group(1))
        self.base_line = int(re.search(r"\.base_line = (-?\d+)", src).group(1))
        lists = {name: [int(v, 16) for v in re.findall(r"0x[0-9a-fA-F]+", vals)] for name, vals in
                 re.findall(r"unicode_list_(\d+)\[\]\s*=\s*\{(.*?)\};", src, re.S)}
        self.ids = {}
        cmaps = re.search(r"cmaps\[\]\s*=\s*\{(.*?)\n\};", src, re.S).group(1)
        for m in re.finditer(r"\.range_start = (\d+), \.range_length = (\d+), \.glyph_id_start = (\d+),\s*"
                             r"\.unicode_list = (\w+)", cmaps):
            start, length, gid, ul = int(m[1]), int(m[2]), int(m[3]), m[4]
            if ul == "NULL":
                for i in range(length):
                    self.ids[chr(start + i)] = gid + i
            else:
                for i, ofs in enumerate(lists[ul.rsplit("_", 1)[1]]):
                    self.ids[chr(start + ofs)] = gid + i

    def coverage(self, ch):
        """(advance in px, ofs_x, ofs_y, w, h, rows of 0-15) of a glyph."""
        g = self.ids.get(ch, self.ids.get("?"))
        bi, adv, w, h, ox, oy = self.dsc[g]
        px = []
        for i in range(w * h):
            byte = self.bits[bi + i // 2]
            px.append(byte >> 4 if i % 2 == 0 else byte & 15)
        return adv / 16, ox, oy, w, h, [px[r * w:(r + 1) * w] for r in range(h)]

    def width(self, text):
        return round(sum(self.coverage(c)[0] for c in text))


class Canvas:
    """Draws text one of three ways: 'aa' (16 levels, OpenOSC), 'mid' (one shade between light text and the dark
    surfaces, 1 bit on any other pair), 'mono' (1 bit)."""

    def __init__(self, img: Image.Image, mode: str):
        self.img, self.mode, self.px = img, mode, img.load()

    def rect(self, x0, y0, x1, y1, colour, radius=0):
        for y in range(y0, min(y1, self.img.height - 1) + 1):  # clipped: the cards' lower corners fall off the panel
            for x in range(x0, min(x1, self.img.width - 1) + 1):
                dx = min(x - x0, x1 - x)
                dy = min(y - y0, y1 - y)
                if radius and dx < radius and dy < radius and (radius - dx - 1) ** 2 + (radius - dy - 1) ** 2 > radius ** 2:
                    continue
                self.px[x, y] = colour

    def text(self, font: LvFont, x, y, s, fg, bg):
        """Top-left at (x, y): the line box, as the cards place their labels."""
        base = y + font.line_height - font.base_line
        pen = float(x)
        light_on_dark = fg in (P["TEXT"], P["MUTED"]) and bg in (P["BG"], P["PANEL"])
        mid = mix(fg, bg, 0.5)
        for ch in s:
            adv, ox, oy, w, h, rows = font.coverage(ch)
            gx, gy = round(pen) + ox, base - oy - h
            for r, row in enumerate(rows):
                for c, v in enumerate(row):
                    if not v:
                        continue
                    if self.mode == "aa":
                        col = mix(fg, self.px[gx + c, gy + r], v / 15)
                    elif self.mode == "mid" and light_on_dark:
                        col = fg if v >= 11 else mid if v >= 5 else None
                    else:
                        col = fg if v >= 8 else None
                    if col:
                        self.px[gx + c, gy + r] = col
            pen += adv
        return round(pen)


def cards(cv: Canvas, f12: LvFont, keys, selected):
    """OpenOSC's parameter cards over F1-F4: 76 x 32 at y 208, title over value, the selected one filled."""
    y0, h, w, gap = 208, 32, 76, 4
    for i, (title, value, tint) in enumerate(keys):
        x0 = 2 + i * (w + gap)
        sel = i == selected
        fill = P[tint] if sel else P["PANEL"]
        cv.rect(x0, y0, x0 + w - 1, y0 + h + 3, fill, radius=4)
        ink = P["BLACK"] if sel else None
        cv.text(f12, x0 + 4, y0 + 1, title, ink or P["MUTED"], fill)
        cv.text(f12, x0 + 4, y0 + 16, value, ink or P["TEXT"], fill)


def status(cv: Canvas, f12: LvFont):
    """A status bar in Plex 12 with our contents: state pill, both channels' scales, links, battery."""
    cv.rect(0, 0, W - 1, 18, P["BG"])
    cv.rect(1, 1, 36, 17, P["GREEN"], radius=3)
    cv.text(f12, 5, 2, "TRIG", P["BLACK"], P["GREEN"])
    x = 42
    for tag, scale, colour in (("1", "1V", "CH1"), ("2", "500mV", "CH2")):
        cv.rect(x, 3, x + 9, 15, P[colour], radius=2)
        cv.text(f12, x + 2, 2, tag, P["BLACK"], P[colour])
        x = cv.text(f12, x + 13, 2, scale, P[colour], P["BG"])
        x = cv.text(f12, x + 3, 2, "DC 1X", P["MUTED"], P["BG"]) + 10
    cv.text(f12, 248, 2, "BLE USB", P["MUTED"], P["BG"])
    cv.rect(302, 5, 315, 13, P["TEXT"])
    cv.rect(303, 6, 314, 12, P["BG"])
    cv.rect(304, 7, 311, 11, P["GREEN"])


def changes(img: Image.Image, rows) -> int:
    px = img.load()
    return max(sum(px[x, y] != px[x - 1, y] for x in range(1, W)) for y in rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("fonts", type=Path, help="OpenOSC's src/ui/fonts")
    ap.add_argument("previews", type=Path, help="ui_preview's output folder (scale 1)")
    ap.add_argument("out", type=Path)
    a = ap.parse_args()
    f12 = LvFont(a.fonts / "ui_12.c")
    f72 = LvFont(a.fonts / "ibm_72.c")
    base = Image.open(a.previews / "scope.png").convert("RGB")
    meter = Image.open(a.previews / "meter.png").convert("RGB")
    keys = [("Scale CH1", "1V 1.0ms", "CH1"), ("Position", "CH1 DC 1X", "CH1"),
            ("Trigger", "CH1 AUTO", "CH1"), ("Analyze", "Display", "TEXT")]
    shots = [("ours now", base)]
    for mode, label in (("mono", "Plex 12, 1 bit"), ("mid", "Plex 12, one mid shade"), ("aa", "Plex 12, full AA (OpenOSC)")):
        img = base.copy()
        # The measurement strip (rows 192-220) moves up 13 rows to clear the 32-row cards (a mockup only)
        img.paste(base.crop((0, 192, W, 221)), (0, 179))
        cv = Canvas(img, mode)
        cv.rect(0, 208, W - 1, H - 1, P["BG"])
        status(cv, f12)
        cards(cv, f12, keys, 0)
        shots.append((label, img))
    # Status rows only: the previews' key rows include the mock FPGA layer, which isn't ours to count
    for label, img in shots:
        print(f"{label:28s} most colour changes in a status-bar row: {changes(img, range(0, 19)):3d}")
    # Meter digits: our seven segments, then Plex 72 in 1 bit and full AA, in the accent colour
    digits = []
    for mode in ("mono", "aa"):
        img = Image.new("RGB", (W, 90), P["BG"])
        Canvas(img, mode).text(f72, 20, 0, "12.345", P["ACCENT"], P["BG"])
        digits.append(img)
    s, lab = 2, 24  # scale; label strip above each panel
    tiles = [(label, img) for label, img in shots] + [
        ("ours: seven segments", meter.crop((0, 25, W, 115))), ("Plex 72, 1 bit", digits[0]),
        ("Plex 72, full AA (OpenOSC)", digits[1])]
    sheet = Image.new("RGB", (2 * W * s + 10, 2 * (H * s + lab + 10) + 2 * (90 * s + lab + 10)), (40, 40, 40))
    draw = ImageDraw.Draw(sheet)
    y = 0
    for row in (tiles[0:2], tiles[2:4], tiles[4:6], tiles[6:7]):
        for col, (label, img) in enumerate(row):
            x = col * (W * s + 10)
            draw.text((x + 4, y + 4), label, fill=(230, 230, 230), font_size=16)
            sheet.paste(img.resize((W * s, img.height * s), Image.NEAREST), (x, y + lab))
        y += row[0][1].height * s + lab + 10
    sheet.crop((0, 0, sheet.width, y)).save(a.out)
    print(a.out)


if __name__ == "__main__":
    main()
