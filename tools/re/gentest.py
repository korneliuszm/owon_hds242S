#!/usr/bin/env python3
"""Drive the HDS25S's signal generator directly over SWD, for tests while our firmware has no generator yet.

Follows stock's sequence for a new shape (fpga-registers.md, Generator): 83 = 1, 8192 table values into 84 (one
bulk write: every address in reg 84's window writes reg 84), 8C-8E = 0, the DDS phase step f * 2^48 / 125 MHz in
80-82, the amplitude/offset DACs 54, 5B, 56, engine 8B = 0 (table), then 90 = 1 / B8 = 0 (on). Amplitude and
offset default to the values stock wrote on this unit at boot (1 V: 54 = 0A8C, 5B = 29BE, 56 = 1B0B); they are
calibration-derived, so another unit needs its own. The core is halted only while writing (watchdog frozen).

    python tools/re/gentest.py --freq 1000          # sine on, 1 kHz
    python tools/re/gentest.py --off                # output off (90 = 0, B8 = 1)
"""
import argparse
import math
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from fpgashot import reg  # noqa: E402
from meterlink import Ocd  # noqa: E402

TABLE = 8192


def sine() -> list[int]:
    """14-bit unsigned, starting at 0x2000 and going down first, as stock's table."""
    return [max(0, min(0x3FFF, round(0x2000 - 0x1FFF * math.sin(2 * math.pi * i / TABLE)))) for i in range(TABLE)]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg")
    ap.add_argument("--freq", type=float, default=1000.0)
    ap.add_argument("--amp", type=lambda s: int(s, 16), default=0x29BE, help="reg 5B, hex (stock 1 V: 29BE)")
    ap.add_argument("--range", type=lambda s: int(s, 16), default=0x0A8C, help="reg 54, hex (stock: 0A8C)")
    ap.add_argument("--offset", type=lambda s: int(s, 16), default=0x1B0B, help="reg 56, hex (stock 0 V: 1B0B)")
    ap.add_argument("--off", action="store_true")
    args = ap.parse_args()

    ocd = Ocd(args.interface)
    o = ocd.cmd
    try:
        o("halt")
        o("mww 0xE0042004 [expr {[lindex [read_memory 0xE0042004 32 1] 0] | 0x100}]")  # FWDGT_HOLD
        if args.off:
            o(f"mwh {reg(0x90):#x} 0")
            o(f"mwh {reg(0xB8):#x} 1")
            print("generator off")
            return 0
        o(f"mwh {reg(0x83):#x} 1")
        t = sine()
        for i in range(0, TABLE, 2048):
            o(f"write_memory {reg(0x84):#x} 16 {{{' '.join(f'{v:#x}' for v in t[i:i + 2048])}}}")
        for r in (0x8C, 0x8D, 0x8E):
            o(f"mwh {reg(r):#x} 0")
        step = round(args.freq * 2 ** 48 / 125e6)
        for k, r in enumerate((0x80, 0x81, 0x82)):
            o(f"mwh {reg(r):#x} {step >> (16 * k) & 0xFFFF:#x}")
        o(f"mwh {reg(0x54):#x} {args.range:#x}")
        o(f"mwh {reg(0x5B):#x} {args.amp:#x}")
        o(f"mwh {reg(0x56):#x} {args.offset:#x}")
        o(f"mwh {reg(0x8B):#x} 0")
        o(f"mwh {reg(0x90):#x} 1")
        o(f"mwh {reg(0xB8):#x} 0")
        print(f"sine {args.freq:g} Hz on: step {step:012X}, 54={args.range:04X} 5B={args.amp:04X} 56={args.offset:04X}")
    finally:
        ocd.close()  # resumes the core
    return 0


if __name__ == "__main__":
    sys.exit(main())
