#!/usr/bin/env python3
"""Static scans of the GD32F303 flash dump (no hardware access).

    fwscan.py strings [--min N] [--from A] [--to B]   printable strings with flash addresses
    fwscan.py vectors                                  vector tables (SP + reset pairs) and their handlers
    fwscan.py periph [--from A] [--to B]               literal-pool words that point at peripheral registers
    fwscan.py xref ADDR [ADDR ...]                     literal-pool words equal to ADDR (who loads it)
    fwscan.py rwinit SRC RAM LEN OUT                   unpack Keil-compressed RW init data to OUT
"""
import argparse
import re
import struct
import sys
from pathlib import Path

BASE = 0x08000000
DEFAULT_BIN = Path(__file__).resolve().parents[2] / "out" / "firmware" / "gd32f303-flash-a.bin"

# GD32F30x high-density peripheral map (GD32F30x User Manual, memory map table)
PERIPH = [
    (0x40000000, "TIMER1"), (0x40000400, "TIMER2"), (0x40000800, "TIMER3"), (0x40000C00, "TIMER4"),
    (0x40001000, "TIMER5"), (0x40001400, "TIMER6"), (0x40002800, "RTC"), (0x40002C00, "WWDGT"),
    (0x40003000, "FWDGT"), (0x40003800, "SPI1"), (0x40003C00, "SPI2"), (0x40004400, "USART1"),
    (0x40004800, "USART2"), (0x40004C00, "UART3"), (0x40005000, "UART4"), (0x40005400, "I2C0"),
    (0x40005800, "I2C1"), (0x40005C00, "USBD"), (0x40006000, "USBD_SRAM"), (0x40006400, "CAN0"),
    (0x40006C00, "BKP"), (0x40007000, "PMU"), (0x40007400, "DAC"), (0x40010000, "AFIO"),
    (0x40010400, "EXTI"), (0x40010800, "GPIOA"), (0x40010C00, "GPIOB"), (0x40011000, "GPIOC"),
    (0x40011400, "GPIOD"), (0x40011800, "GPIOE"), (0x40011C00, "GPIOF"), (0x40012000, "GPIOG"),
    (0x40012400, "ADC0"), (0x40012800, "ADC1"), (0x40012C00, "TIMER0"), (0x40013000, "SPI0"),
    (0x40013400, "TIMER7"), (0x40013800, "USART0"), (0x40013C00, "ADC2"), (0x40018000, "SDIO"),
    (0x40020000, "DMA0"), (0x40020400, "DMA1"), (0x40021000, "RCU"), (0x40022000, "FMC"),
    (0x40023000, "CRC"), (0x40024000, "ENET?"), (0x50000000, "USBFS?"),
    (0xA0000000, "EXMC_REG"), (0x60000000, "EXMC_BANK0"), (0x64000000, "EXMC_BANK0_R1"),
    (0x68000000, "EXMC_BANK0_R2"), (0x6C000000, "EXMC_BANK0_R3"), (0x70000000, "EXMC_BANK1"),
    (0xE000E000, "SCS"), (0xE000ED00, "SCB"), (0xE0001000, "DWT"), (0xE0000000, "ITM"),
    (0xE0042000, "DBGMCU"), (0x1FFFF7E0, "SYSINFO"),
]


def name_of(addr):
    best = None
    for base, name in PERIPH:
        span = 0x04000000 if name.startswith("EXMC_BANK") else 0x400
        if base <= addr < base + span:
            best = (name, addr - base)
    return best


def load(path):
    return Path(path).read_bytes()


def cmd_strings(d, a):
    lo, hi = a.from_ - BASE, a.to - BASE
    for m in re.finditer(rb"[\x20-\x7e\t\r\n]{%d,}" % a.min, d[lo:hi]):
        s = m.group().decode().replace("\r", "\\r").replace("\n", "\\n")
        print(f"{BASE + lo + m.start():08X} {s}")


def cmd_vectors(d, a):
    for off in range(0, len(d) - 8, 0x100):
        sp, rv = struct.unpack_from("<II", d, off)
        if 0x20000000 < sp <= 0x20010000 and BASE < rv < BASE + len(d) and rv & 1:
            vec = struct.unpack_from("<76I", d, off)
            common = max(set(vec[16:]), key=vec[16:].count)
            print(f"table at {BASE + off:08X}: SP {sp:08X} reset {rv:08X} default {common:08X}")
            for i, v in enumerate(vec[2:], 2):
                if v and v != common:
                    print(f"  vec {i:2d} (IRQ {i - 16:2d}) -> {v:08X}" if i >= 16 else f"  vec {i:2d} -> {v:08X}")


def words(d, lo, hi):
    for off in range(lo - BASE, hi - BASE, 4):
        yield BASE + off, struct.unpack_from("<I", d, off)[0]


def cmd_periph(d, a):
    hits = {}
    for at, w in words(d, a.from_, a.to):
        n = name_of(w)
        if n:
            hits.setdefault(n[0], []).append((at, n[1]))
    for name in sorted(hits):
        offs = sorted({o for _, o in hits[name]})
        print(f"{name:14s} {len(hits[name]):4d} refs  offsets {' '.join(f'{o:X}' for o in offs[:24])}")


def cmd_xref(d, a):
    for target in a.addr:
        t = int(target, 16)
        print(f"{t:08X}:", " ".join(f"{at:08X}" for at, w in words(d, BASE, BASE + len(d)) if w == t))


def decompress(d, src, length):
    """ARM/Keil scatter-load __decompress (as at 0x0800DCEA in V8.8.0)."""
    out, i = bytearray(), src - BASE
    while len(out) < length:
        tok = d[i]; i += 1
        lit = tok & 7 or d[(i := i + 1) - 1]
        mlen = tok >> 4 or d[(i := i + 1) - 1]
        out += d[i:i + lit - 1]; i += lit - 1
        if tok & 8:
            back = d[i]; i += 1
            for _ in range(mlen + 2):
                out.append(out[-back])
        else:
            out += bytes(mlen)
    return bytes(out[:length]), BASE + i


def cmd_rwinit(d, a):
    src, ram, length = (int(x, 16) for x in (a.src, a.ram, a.len))
    data, end = decompress(d, src, length)
    Path(a.out).write_bytes(data)
    print(f"{length:#x} bytes for RAM {ram:08X} from {src:08X}..{end:08X} -> {a.out}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--bin", default=DEFAULT_BIN)
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("strings")
    s.add_argument("--min", type=int, default=6)
    for q in (s, sub.add_parser("periph")):
        q.add_argument("--from", dest="from_", type=lambda x: int(x, 16), default=BASE)
        q.add_argument("--to", type=lambda x: int(x, 16), default=BASE + 0x80000)
    sub.add_parser("vectors")
    x = sub.add_parser("xref")
    x.add_argument("addr", nargs="+")
    r = sub.add_parser("rwinit", help="unpack compressed RW init data (src, RAM address, length from the "
                                      "Keil region table)")
    for k in ("src", "ram", "len", "out"):
        r.add_argument(k)
    a = p.parse_args()
    d = load(a.bin)
    {"strings": cmd_strings, "vectors": cmd_vectors, "periph": cmd_periph, "xref": cmd_xref,
     "rwinit": cmd_rwinit}[a.cmd](d, a)


if __name__ == "__main__":
    sys.exit(main())
