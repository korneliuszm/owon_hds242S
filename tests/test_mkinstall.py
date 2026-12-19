#!/usr/bin/env python3
"""tools/mkinstall.py and mkslots.py on synthetic images: the install image's layout, and what they refuse.

    python3 test_mkinstall.py                 unit tests
    python3 test_mkinstall.py --write OUT     also write a fake install.bin for test_install_image.c
"""
import struct
import sys
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import mkinstall  # noqa: E402
import oslayout as L  # noqa: E402
V12 = L.board_defines() == {"BOARD_HDS242S_V12"}


def loader(slot: int, version: int = 4, size: int = 3000) -> bytes:
    img = bytearray((i * 7 + slot) & 0xFF for i in range(size))
    struct.pack_into("<II", img, 0, L.MAILBOX_ADDR, L.SLOT_BASES[slot] + 0x201)
    struct.pack_into("<II", img, L.LOADER_TAG_OFF, L.LOADER_TAG_MAGIC, version)
    return bytes(img)


def stage0(size: int = 1200, tag: int | None = L.STAGE0_VERSION) -> bytes:
    """A stage 0 of SIZE bytes (at least up to its version tag at the end of the page unless it is shorter)."""
    img = bytearray(max(size, L.STAGE0_TAG_OFF + 8) if tag else size)
    struct.pack_into("<II", img, 0, L.MAILBOX_ADDR, L.STAGE0_BASE + 0x19)
    if tag:
        struct.pack_into("<II", img, L.STAGE0_TAG_OFF, L.STAGE0_TAG_MAGIC, tag)
    return bytes(img)


def app(size: int = 9000) -> bytes:
    img = bytearray((i * 3) & 0xFF for i in range(size))
    struct.pack_into("<II", img, 0, L.MAILBOX_ADDR, L.APP_BASE + 0x101)
    return bytes(img)


def fake() -> bytes:
    return mkinstall.build(stage0(), loader(0), loader(1), app())


class Layout(unittest.TestCase):
    def test_layout(self):
        out = fake()
        self.assertEqual(len(out), L.COMMIT_PAGE - L.STAGE0_BASE + 16)
        at = lambda addr, n: out[addr - L.STAGE0_BASE:addr - L.STAGE0_BASE + n]  # noqa: E731
        self.assertEqual(at(L.STAGE0_BASE, len(stage0())), stage0())
        self.assertEqual(at(L.STAGE0_BASE + len(stage0()), 8), b"\xff" * 8)
        self.assertEqual(at(L.APP_BASE + 9000, 8), b"\xff" * 8)  # the main image's room up to slot A is FF
        for slot in (0, 1):
            base = L.SLOT_BASES[slot]
            self.assertEqual(at(base, 3000), loader(slot))
            self.assertEqual(at(base + 3000, 8), b"\xff" * 8)
            self.assertEqual(at(base + L.SLOT_HEADER_OFF, 20), L.slot_header(4, loader(slot)))
            self.assertEqual(at(base + L.SLOT_HEADER_OFF + 20, L.FLASH_PAGE - 20), b"\xff" * (L.FLASH_PAGE - 20))
        self.assertEqual(at(L.APP_BASE, 9000), app())
        self.assertEqual(at(L.COMMIT_PAGE, 16), L.commit_record(app()))
        self.assertEqual(at(L.SLOT_A_BASE - 8, 8), b"\xff" * 8)
        self.assertEqual(len(out), L.COMMIT_PAGE + 16 - L.STAGE0_BASE)  # stage 0 to the commit record
        if not V12:
            self.assertEqual(len(out), 458768)  # as in layout V1: the same bytes from stage 0 to the commit record

    def test_header_format(self):
        h = struct.unpack("<5I", L.slot_header(7, b"abc"))
        self.assertEqual(h[0], 0x4F534C53)
        self.assertEqual(h[1:4], (7, 3, zlib.crc32(b"abc")))
        self.assertEqual(h[4], ~(h[0] ^ h[1] ^ h[2] ^ h[3]) & 0xFFFFFFFF)

    def test_geometry(self):
        if V12:  # the newer HDS242S board: its bootloader jumps to 0x0800D000, ours stays in bank 0
            self.assertEqual(L.STAGE0_BASE, 0x0800D000)
            self.assertEqual(L.APP_MAX, 0x62000)
            self.assertEqual(L.SLOT_BASES, (0x0806F800, 0x08077800))
        else:
            self.assertEqual(L.STAGE0_BASE, 0x0800C800)  # where Owon's bootloader jumps
            self.assertEqual(L.APP_MAX, 0x5F800)
            self.assertEqual(L.SLOT_BASES, (0x0806C800, 0x08074800))
        self.assertEqual(L.APP_BASE, L.STAGE0_BASE + L.STAGE0_SIZE)  # the main image right after stage 0 (V2 on)
        self.assertEqual(L.SLOT_SIZE, 0x8000)  # V3: 32 KB slots (48 KB in V2)
        self.assertEqual(L.SLOT_BASES[0], L.APP_BASE + L.APP_MAX)
        self.assertEqual(L.SLOT_BASES[1], L.SLOT_BASES[0] + L.SLOT_SIZE)
        self.assertEqual(L.SLOT_BASES[1] + L.SLOT_SIZE, L.COMMIT_PAGE)  # slot B ends at the commit page
        self.assertEqual(L.SLOT_HEADER_OFF + L.FLASH_PAGE, L.SLOT_SIZE)
        self.assertEqual(L.FLASH_END, 0x08080000 if V12 else 0x0807D000)  # bank 0 ends / the per-unit pages follow
        self.assertLessEqual(L.FLASH_END, L.OWON_PAGES_BASE)
        for a in (L.STAGE0_BASE, *L.SLOT_BASES, L.APP_BASE, L.COMMIT_PAGE):
            self.assertEqual(a % L.FLASH_PAGE, 0)
        self.assertFalse(hasattr(L, "SETTINGS_BASE"))  # the settings pages are gone from V2

    def test_the_main_image_ends_at_slot_a(self):
        self.assertEqual(L.APP_LINK_BASE, L.APP_BASE)
        self.assertEqual(L.APP_LINK_END, L.SLOT_BASES[0])
        self.assertFalse(hasattr(L, "V1_APP_BASE"))  # the first layout is gone (tag layout-v1-migration)

    def test_stage0_tag(self):
        self.assertEqual(L.stage0_tag(stage0()), L.STAGE0_VERSION)
        self.assertEqual(L.stage0_tag(stage0(tag=None)), 1)  # the first build has no tag: version 1
        self.assertEqual(L.STAGE0_TAG_OFF + 8, 0x7F8)

    def test_refusals(self):
        bad = [
            (stage0(), loader(1), loader(0), app()),               # links swapped
            (stage0(), loader(0), loader(1, version=5), app()),    # versions differ
            (stage0(), loader(0, size=L.SLOT_IMAGE_MAX + 2), loader(1), app()),
            (b"\x00" * 100, loader(0), loader(1), app()),          # stage 0 without vectors
            (stage0(L.STAGE0_SIZE + 2), loader(0), loader(1), app()),
            (stage0(tag=None), loader(0), loader(1), app()),       # a stage 0 without its version tag (V1's)
            (stage0(tag=1), loader(0), loader(1), app()),
            (stage0(tag=2), loader(0), loader(1), app()),         # a stage 0 of layout V2: other slot addresses
            (stage0(), loader(0), loader(1), app()[:7]),
            (stage0(), loader(0), loader(1), app(L.APP_MAX + 2)),
        ]
        for args in bad:
            with self.assertRaises(ValueError):
                mkinstall.build(*args)
        no_tag = bytearray(loader(0))
        no_tag[L.LOADER_TAG_OFF] ^= 1
        with self.assertRaises(ValueError):
            mkinstall.build(stage0(), bytes(no_tag), loader(1), app())
        main_as_loader = bytearray(app())
        with self.assertRaises(ValueError):
            mkinstall.build(stage0(), bytes(main_as_loader), loader(1), app())

    def test_sizes_at_the_limits(self):
        mkinstall.build(stage0(L.STAGE0_TAG_OFF + 8), loader(0, size=L.SLOT_IMAGE_MAX), loader(1, size=L.SLOT_IMAGE_MAX),
                        app(L.APP_MAX))


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--write":
        Path(sys.argv[2]).write_bytes(fake())
        sys.exit(0)
    unittest.main()
