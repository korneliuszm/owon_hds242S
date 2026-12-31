#!/usr/bin/env python3
"""Fails unless an RP2040 ELF loads and starts in RAM alone: the probe's own firmware in flash must stay as it is.

    check_ram.py i2c_source.elf
"""
import struct
import sys
from pathlib import Path

FLASH = (0x10000000, 0x15000000)    # XIP and its aliases (RP2040 datasheet, address map)
RAM = (0x20000000, 0x20042000)      # 264 KB
SHN_NOBITS, SHF_ALLOC, PT_LOAD = 8, 2, 1


def wrong(data: bytes) -> list[str]:
    """What isn't as it must be, one line each."""
    if data[:6] != b"\x7fELF\x01\x01":
        return ["not a little-endian 32-bit ELF"]
    entry, phoff, shoff, _, _, phsize, phnum, shsize, shnum, _ = struct.unpack_from("<IIIIHHHHHH", data, 24)
    out, loads = [], 0

    def place(what: str, at: int, size: int) -> None:
        if at < FLASH[1] and at + size > FLASH[0]:
            out.append(f"{what} at {at:#010x} is in flash")
        elif not (RAM[0] <= at and at + size <= RAM[1]):
            out.append(f"{what} at {at:#010x}, {size} bytes, is not in RAM")

    for i in range(phnum):
        kind, _, vaddr, paddr, filesz, memsz = struct.unpack_from("<IIIIII", data, phoff + i * phsize)
        if kind == PT_LOAD and memsz:
            loads += filesz > 0
            place(f"segment {i}, loaded", paddr, filesz)
            place(f"segment {i}, run", vaddr, memsz)
    for i in range(shnum):
        _, kind, flags, at, _, size = struct.unpack_from("<IIIIII", data, shoff + i * shsize)
        if flags & SHF_ALLOC and size and kind != SHN_NOBITS:
            place(f"section {i}", at, size)
    if not loads:
        out.append("nothing to load")
    if not RAM[0] <= entry < RAM[1]:
        out.append(f"the entry point {entry:#010x} is not in RAM")
    return out


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    bad = wrong(Path(sys.argv[1]).read_bytes())
    for line in bad:
        print(f"check_ram.py: {line}", file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
