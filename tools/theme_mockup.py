#!/usr/bin/env python3
"""Colour-scheme mockup: the ui_preview screens (<name>.fw.raw, 4-bit indices: 0 black, 1 white, 2-14 regs C0-CC, 15 CD)
redrawn with other palettes, side by side in one PNG. C2 (CH1 trace), C3 (CH2 trace) and C7 (grid, UI_FRAME) stay
stock's in every scheme, and black stays black: the FPGA draws its layer with them (src/ui/gfx.h).

    uv run --no-project --with pillow tools/theme_mockup.py build/host/ui-preview out.png [--screens scope,meter,gen]
"""
import argparse
import re
from pathlib import Path

from PIL import Image, ImageDraw

W, H = 320, 240
FIXED = {"C2", "C3", "C7"}  # the FPGA's own colours: never part of a scheme
REGS = [f"C{i:X}" for i in range(13)]  # C0-CC, as src/ui/gfx.c gfx_palette

# RGB565 per register; missing ones keep the current scheme's (src/ui/gfx.c)
CURRENT = dict(zip(REGS, [0x0884, 0x1927, 0xFF20, 0x6E3E, 0x228F, 0xE75E, 0x8CD6,
                          0x4A69, 0xFC87, 0x4EF0, 0xEA28, 0xA45F, 0xF396]))
def firmware_contrast() -> dict:
    """High contrast as the firmware has it (src/scheme.c `contrast[13]`; its zeros are the fixed C2, C3, C7)."""
    src = (Path(__file__).resolve().parents[1] / "src" / "scheme.c").read_text()
    body = re.search(r"contrast\[13\]\s*=\s*\{([^}]*)\}", src).group(1)
    vals = [int(v, 0) for v in re.findall(r"0x[0-9A-Fa-f]+|\b0\b", body)]
    return {k: v for k, v in zip(REGS, vals) if k not in FIXED}


# Trial schemes go here as {register: RGB565}; Daylight and Night were tried and dropped (owner, 2026-12-03)
SCHEMES = {"Standard": {}, "High contrast": firmware_contrast()}


def rgb(c565: int) -> tuple[int, int, int]:
    r, g, b = c565 >> 11 & 0x1F, c565 >> 5 & 0x3F, c565 & 0x1F
    return (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)


def render(raw: bytes, scheme: dict) -> Image.Image:
    regs = {k: scheme.get(k, v) if k not in FIXED else v for k, v in CURRENT.items()}
    pal = [rgb(0x0000), rgb(0xFFFF)] + [rgb(regs[k]) for k in REGS] + [rgb(0x9CD3)]
    img = Image.new("RGB", (W, H))
    px = img.load()
    for i, b in enumerate(raw):
        y, x = divmod(2 * i, W)
        px[x, y] = pal[b >> 4]
        px[x + 1, y] = pal[b & 0x0F]
    return img


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("preview_dir", type=Path)
    ap.add_argument("out", type=Path)
    ap.add_argument("--screens", default="scope,meter,gen,menu-root")
    ap.add_argument("--scale", type=int, default=2)
    args = ap.parse_args()
    screens = args.screens.split(",")
    s, label = args.scale, 22
    sheet = Image.new("RGB", (len(screens) * (W * s + 8) + 120, len(SCHEMES) * (H * s + label + 8)), (40, 40, 40))
    d = ImageDraw.Draw(sheet)
    for r, (name, scheme) in enumerate(SCHEMES.items()):
        y = r * (H * s + label + 8)
        d.text((8, y + 6), name, fill=(255, 255, 255))
        for c, screen in enumerate(screens):
            raw = (args.preview_dir / f"{screen}.fw.raw").read_bytes()
            img = render(raw, scheme).resize((W * s, H * s), Image.NEAREST)
            sheet.paste(img, (120 + c * (W * s + 8), y + label))
    sheet.save(args.out)
    print(f"{args.out}: {len(SCHEMES)} schemes x {len(screens)} screens")


if __name__ == "__main__":
    main()
