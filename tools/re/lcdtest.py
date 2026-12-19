#!/usr/bin/env python3
"""Send a test frame to the HDS25S's LCD layer over SWD and screenshot the composed result.

Halts the core (watchdog frozen), streams a 4-bpp frame to FPGA reg 0x01 between 0x02 = 1 and 0 (the LCD
write, bringup-notes.md), reads the screen back (fpgashot.capture), then resumes: the running firmware's
next frame replaces the test one. The default pattern is pixel value 0 (where the FPGA layer shows) with
a box of colour 2 and a line of colour 4 inside the waveform area, and patches of every colour 0-15 at the
bottom. Writes out/screens/lcdtest-<time>.png.
"""
import argparse
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fpgashot  # noqa: E402
from meterlink import Ocd  # noqa: E402

W, H = 320, 240


def pattern() -> list[int]:
    px = [[0] * W for _ in range(H)]
    for y in range(80, 160):  # box inside the graticule
        for x in range(100, 220):
            px[y][x] = 2
    for x in range(W):  # a full-width line across the waveform area
        px[60][x] = 4
    for c in range(16):  # colour patches, 20 px wide, in the bottom bar
        for y in range(224, 240):
            for x in range(c * 20, c * 20 + 20):
                px[y][x] = c
    words = []
    for y in range(H):
        row = bytes((px[y][x] << 4) | px[y][x + 1] for x in range(0, W, 2))
        words += [row[i] | row[i + 1] << 8 for i in range(0, len(row), 2)]
    return words


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg")
    args = ap.parse_args()
    out = HERE.parents[1] / "out" / "screens" / f"lcdtest-{time.strftime('%Y%m%d-%H%M%S')}.png"
    out.parent.mkdir(parents=True, exist_ok=True)

    words = pattern()
    ocd = Ocd(args.interface)
    try:
        ocd.cmd("halt")
        ocd.cmd("mww 0xE0042004 [expr {[lindex [read_memory 0xE0042004 32 1] 0] | 0x100}]")  # FWDGT_HOLD
        ocd.cmd(f"mwh {fpgashot.reg(0x02):#x} 1")
        for i in range(0, len(words), 1920):  # every address in reg 0x01's window writes reg 0x01
            chunk = " ".join(f"{w:#x}" for w in words[i:i + 1920])
            ocd.cmd(f"write_memory {fpgashot.reg(0x01):#x} 16 {{{chunk}}}")
        ocd.cmd(f"mwh {fpgashot.reg(0x02):#x} 0")
        pixels = fpgashot.capture(ocd)
    finally:
        ocd.close()  # resumes the core
    fpgashot.png(out, pixels)
    print("value -> shown RGB565:", " ".join(f"{c}:{pixels[232 * W + c * 20 + 10]:04X}" for c in range(16)))
    print(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
