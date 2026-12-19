#!/usr/bin/env python3
"""Screenshot of the HDS25S's composed screen (MCU layer plus the FPGA's graticule and traces), over SWD.

Uses the FPGA's read-back registers as stock's BMP screenshot does (0x080401F0, fpga-registers.md): A5 = 1, wait
100 ms; per block of 6 rows: pixel address into A1/A2, A0 = 1, wait for A4, then 1920 reads of A3 (RGB565).
The firmware keeps running (stock or ours); about 6 s per shot (one bulk read per block). Writes out/screens/<time>.png.

    python tools/re/fpgashot.py [-o out/screens/x.png]
"""
import argparse
import struct
import sys
import time
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from meterlink import Ocd  # noqa: E402

W, H, BLOCK = 320, 240, 1920  # 6 rows per block, 40 blocks


def reg(i: int) -> int:
    return 0x60000000 + (i << 17)


# One block per call: 1920 hex words. Every address in a register's 128 KB window hits that register
# (index = bits 24:17), so one incrementing bulk read returns 1920 successive A3 pixels.
TCL = f"""
proc shot_block {{addr}} {{
    mwh {reg(0xA1):#x} [expr {{$addr & 0xFFFF}}]
    mwh {reg(0xA2):#x} [expr {{($addr >> 16) & 0xFFFF}}]
    mwh {reg(0xA0):#x} 1
    set n 0
    while {{[lindex [read_memory {reg(0xA4):#x} 16 1] 0] == 0}} {{
        incr n
        if {{$n > 1000}} {{ return "timeout" }}
    }}
    return [read_memory {reg(0xA3):#x} 16 {BLOCK}]
}}
"""


def png(path: Path, pixels: list[int]):
    rows = b""
    for y in range(H):
        row = bytearray([0])
        for p in pixels[y * W:(y + 1) * W]:
            row += bytes(((p >> 11) << 3 | p >> 13, (p >> 5 & 0x3F) << 2 | (p >> 9 & 3), (p & 0x1F) << 3 | (p >> 2 & 7)))
        rows += bytes(row)

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg")
    ap.add_argument("-o", "--out", type=Path)
    args = ap.parse_args()
    out = args.out or HERE.parents[1] / "out" / "screens" / f"{time.strftime('%Y%m%d-%H%M%S')}.png"
    out.parent.mkdir(parents=True, exist_ok=True)

    ocd = Ocd(args.interface)
    t0 = time.time()
    try:
        pixels = capture(ocd)
    finally:
        ocd.close()
    png(out, pixels)
    print(f"{out} in {time.time() - t0:.0f} s")
    return 0


def capture(ocd: Ocd) -> list[int]:
    """The composed screen as 76800 RGB565 values, through an open Ocd session (core running or halted)."""
    pixels: list[int] = []
    ocd.cmd(TCL)
    ocd.cmd(f"mwh {reg(0xA5):#x} 1")
    time.sleep(0.1)
    try:
        for b in range(H * W // BLOCK):
            r = ocd.cmd(f"shot_block {b * BLOCK}").split()
            if r == ["timeout"] or len(r) != BLOCK:
                raise SystemExit(f"block {b}: {' '.join(r[:4])} ... ({len(r)} words)")
            pixels += [int(x, 16) for x in r]
    finally:
        ocd.cmd(f"mwh {reg(0xA5):#x} 0")
    return pixels


if __name__ == "__main__":
    sys.exit(main())
