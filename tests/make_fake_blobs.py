#!/usr/bin/env python3
"""Writes a loader_blobs.c for the host tests through the real tools/mkslots.py: fake loaders, version 5, 3000 bytes,
slot B's link differing from A's in its entry point, a run of 400 bytes across a page edge, a byte every so often
and the last byte; and slot B's image itself, for the tests to compare the rebuilt one with.

    make_fake_blobs.py OUT.c OUT_B.bin
"""
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

TOOLS = Path(__file__).resolve().parent.parent / "tools"
sys.path.insert(0, str(TOOLS))
import oslayout as L  # noqa: E402


def loader(slot: int, version: int = 5, size: int = 3000) -> bytes:
    img = bytearray((i * 5) & 0xFF for i in range(size))
    if slot:
        for i in range(300, size, 61):
            img[i] ^= 0xA5
        for i in range(1900, 2300):
            img[i] ^= 0x3C
        img[-1] ^= 1
    struct.pack_into("<II", img, 0, L.MAILBOX_ADDR, L.SLOT_BASES[slot] + 0x41)
    struct.pack_into("<II", img, L.LOADER_TAG_OFF, L.LOADER_TAG_MAGIC, version)
    return bytes(img)


with tempfile.TemporaryDirectory() as d:
    a, b = Path(d, "a.bin"), Path(d, "b.bin")
    a.write_bytes(loader(0))
    b.write_bytes(loader(1))
    subprocess.run([sys.executable, str(TOOLS / "mkslots.py"), str(a), str(b), sys.argv[1]], check=True)
    shutil.copy(b, sys.argv[2])
