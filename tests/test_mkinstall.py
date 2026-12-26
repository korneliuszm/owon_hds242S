#!/usr/bin/env python3
"""tools/mkinstall.py and mkslots.py on synthetic images: the install image's layout, and what they refuse.

    python3 test_mkinstall.py                 unit tests
    python3 test_mkinstall.py --write OUT OUT_1MB     fake install images of both boards for test_install_image.c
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

BOARDS = (L.BOARD_512K, L.BOARD_1M)


def loader(slot: int, version: int = 4, size: int = 3000) -> bytes:
    img = bytearray((i * 7 + slot) & 0xFF for i in range(size))
    struct.pack_into("<II", img, 0, L.MAILBOX_ADDR, L.SLOT_BASES[slot] + 0x201)
    struct.pack_into("<II", img, L.LOADER_TAG_OFF, L.LOADER_TAG_MAGIC, version)
    return bytes(img)


def stage0(board: L.Board = L.BOARD_512K, size: int = 1200, tag: int | None = -1) -> bytes:
    """BOARD's stage 0 of SIZE bytes (at least up to its version tag at the end of the page unless it has none)."""
    tag = board.stage0_version if tag == -1 else tag
    img = bytearray(max(size, L.STAGE0_TAG_OFF + 8) if tag else size)
    struct.pack_into("<II", img, 0, L.MAILBOX_ADDR, board.stage0_base + 0x19)
    if tag:
        struct.pack_into("<II", img, L.STAGE0_TAG_OFF, L.STAGE0_TAG_MAGIC, tag)
    return bytes(img)


def payload(size: int = 9000) -> bytes:
    """The main image, linked at APP_LINK_BASE with its tag."""
    img = bytearray((i * 3) & 0xFF for i in range(size))
    struct.pack_into("<II", img, 0, L.MAILBOX_ADDR, L.APP_LINK_BASE + 0x141)
    struct.pack_into("<II", img, L.APP_TAG_OFF, L.APP_TAG_MAGIC, L.APP_LINK_BASE)
    return bytes(img)


def app(size: int = 9000) -> bytes:
    """app.bin: the lead page (src/lead.c), then SIZE bytes of image."""
    lead = bytearray(b"\xff" * L.LEAD_SIZE)
    lead[:8] = payload()[:8]
    struct.pack_into("<3I", lead, L.LEAD_TAG_OFF, L.LEAD_TAG_MAGIC, L.LEAD_VERSION, L.APP_LINK_BASE)
    return bytes(lead) + payload(size)


def old_app(size: int = 9000) -> bytes:
    """An app.bin up to 0.24: linked at 0x0800D000, no lead page."""
    img = bytearray((i * 3) & 0xFF for i in range(size))
    struct.pack_into("<II", img, 0, L.MAILBOX_ADDR, L.APP_BASE_512K + 0x101)
    return bytes(img)


def fake(board: L.Board = L.BOARD_512K) -> bytes:
    return mkinstall.build(stage0(board), loader(0), loader(1), app())


class Layout(unittest.TestCase):
    def test_layout(self):
        for board, there in ((L.BOARD_512K, app()), (L.BOARD_1M, payload())):  # what lies at the board's app base
            with self.subTest(board.name):
                out, base = fake(board), board.stage0_base
                self.assertEqual(len(out), L.COMMIT_PAGE - base + 16)
                at = lambda addr, n: out[addr - base:addr - base + n]  # noqa: B023, E731
                s0 = stage0(board)
                self.assertEqual(at(base, L.STAGE0_SIZE), s0 + b"\xff" * (L.STAGE0_SIZE - len(s0)))
                self.assertEqual(at(board.app_base, len(there)), there)
                self.assertEqual(at(L.APP_LINK_BASE, 9000), payload())  # the image where it is linked, on both
                self.assertEqual(set(at(L.APP_LINK_BASE + 9000, L.SLOT_BASES[0] - L.APP_LINK_BASE - 9000)), {0xFF})
                for slot in (0, 1):
                    b = L.SLOT_BASES[slot]
                    self.assertEqual(at(b, 3000), loader(slot))
                    self.assertEqual(at(b + 3000, 8), b"\xff" * 8)
                    self.assertEqual(at(b + L.SLOT_HEADER_OFF, 20), L.slot_header(4, loader(slot)))
                    self.assertEqual(at(b + L.SLOT_HEADER_OFF + 20, L.FLASH_PAGE - 20), b"\xff" * (L.FLASH_PAGE - 20))
                self.assertEqual(at(L.COMMIT_PAGE, 16), L.commit_record(there))
        if not V12:
            self.assertEqual((len(fake()), len(fake(L.BOARD_1M))), (458768, 456720))  # 458768 as in layout V1

    def test_only_the_1mb_board_has_a_stage0_tag_at_its_place(self):
        """boardmap.c's rule on both images: the tag in the page at 0x0800D000."""
        for board in BOARDS:
            out = fake(board)
            word = struct.unpack_from("<I", out, L.STAGE0_BASE_1M - board.stage0_base + L.STAGE0_TAG_OFF)[0]
            self.assertEqual(word == L.STAGE0_TAG_MAGIC, board is L.BOARD_1M)

    def test_lead_page(self):
        good = app()
        self.assertTrue(L.lead_ok(good))
        self.assertFalse(L.lead_ok(old_app()) or L.lead_ok(payload()) or L.lead_ok(good[:L.LEAD_SIZE]) or L.lead_ok(b""))
        spoil = {"tag": L.LEAD_TAG_OFF, "version": L.LEAD_TAG_OFF + 4, "link": L.LEAD_TAG_OFF + 8, "vectors": 4,
                 "image's tag": L.LEAD_SIZE + L.APP_TAG_OFF, "image's link": L.LEAD_SIZE + L.APP_TAG_OFF + 4}
        for what, off in spoil.items():
            bad = bytearray(good)
            bad[off] ^= 4
            self.assertFalse(L.lead_ok(bytes(bad)), what)
            with self.assertRaises(ValueError, msg=what):
                mkinstall.build(stage0(), loader(0), loader(1), bytes(bad))
        bad = bytearray(good)  # stage 0's magic where boardmap.c looks: the scope would take itself for the 1 MB board
        struct.pack_into("<I", bad, L.STAGE0_TAG_OFF, L.STAGE0_TAG_MAGIC)
        self.assertFalse(L.lead_ok(bytes(bad)))

    def test_header_format(self):
        h = struct.unpack("<5I", L.slot_header(7, b"abc"))
        self.assertEqual(h[0], 0x4F534C53)
        self.assertEqual(h[1:4], (7, 3, zlib.crc32(b"abc")))
        self.assertEqual(h[4], ~(h[0] ^ h[1] ^ h[2] ^ h[3]) & 0xFFFFFFFF)

    def test_geometry(self):
        self.assertEqual([b.stage0_base for b in BOARDS], [0x0800C800, 0x0800D000])  # where Owon's bootloaders jump
        if V12:  # this fork's build: its slots lie 12 KB higher, under the stage 0 its first SWD install left
            self.assertEqual((L.BOARD_1M.app_max, L.BOARD_1M.stage0_version), (0x62000, 3))
            self.assertEqual(L.SLOT_BASES, (0x0806F800, 0x08077800))
        else:
            self.assertEqual([b.app_max for b in BOARDS], [0x5F800, 0x5F000])
            self.assertEqual([b.stage0_version for b in BOARDS], [3, 4])
            self.assertEqual(L.SLOT_BASES, (0x0806C800, 0x08074800))
        for b in BOARDS:
            self.assertEqual(b.app_base, b.stage0_base + L.STAGE0_SIZE)  # the main image right after stage 0 (V2 on)
            self.assertEqual(L.SLOT_BASES[0], b.app_base + b.app_max)
        self.assertEqual(L.SLOT_SIZE, 0x8000)  # V3: 32 KB slots (48 KB in V2)
        self.assertEqual(L.SLOT_BASES[1], L.SLOT_BASES[0] + L.SLOT_SIZE)
        self.assertEqual(L.SLOT_BASES[1] + L.SLOT_SIZE, L.COMMIT_PAGE)  # slot B ends at the commit page
        self.assertEqual(L.SLOT_HEADER_OFF + L.FLASH_PAGE, L.SLOT_SIZE)
        self.assertEqual(L.FLASH_END, 0x08080000 if V12 else 0x0807D000)  # bank 0 ends / the 512 KB board's pages follow
        self.assertLessEqual(L.FLASH_END, L.OWON_PAGES_BASE_1M)
        if not V12:
            self.assertLessEqual(L.FLASH_END, L.OWON_PAGES_BASE_512K)
        for a in (*L.SLOT_BASES, L.APP_LINK_BASE, L.COMMIT_PAGE, *(b.stage0_base for b in BOARDS)):
            self.assertEqual(a % L.FLASH_PAGE, 0)
        self.assertFalse(hasattr(L, "SETTINGS_BASE"))  # the settings pages are gone from V2

    def test_the_main_image_ends_at_slot_a(self):
        self.assertEqual(L.APP_LINK_BASE, L.BOARD_1M.app_base)
        self.assertEqual(L.APP_LINK_END, L.SLOT_BASES[0])
        self.assertFalse(hasattr(L, "V1_APP_BASE"))  # the first layout is gone (tag layout-v1-migration)

    def test_stage0_tag(self):
        self.assertEqual(L.stage0_tag(stage0()), 3)
        self.assertEqual(L.stage0_tag(stage0(L.BOARD_1M)), 3 if V12 else 4)
        self.assertEqual(L.stage0_tag(stage0(tag=None)), 1)  # the first build has no tag: version 1
        self.assertEqual(L.STAGE0_TAG_OFF + 8, 0x7F8)

    def test_refusals(self):
        bad = [
            (stage0(), loader(1), loader(0), app()),               # links swapped
            (stage0(), loader(0), loader(1, version=5), app()),    # versions differ
            (stage0(), loader(0, size=L.SLOT_IMAGE_MAX + 2), loader(1), app()),
            (b"\x00" * 100, loader(0), loader(1), app()),          # stage 0 without vectors
            (stage0(size=L.STAGE0_SIZE + 2), loader(0), loader(1), app()),
            (stage0(tag=None), loader(0), loader(1), app()),       # a stage 0 without its version tag (V1's)
            (stage0(tag=1), loader(0), loader(1), app()),
            (stage0(tag=2), loader(0), loader(1), app()),         # a stage 0 of layout V2: other slot addresses
            (stage0(L.BOARD_1M, tag=2 if V12 else 3), loader(0), loader(1), app()),  # older than this build's; upstream: PR #11's
            (stage0(), loader(0), loader(1), app()[:7]),
            (stage0(), loader(0), loader(1), old_app()),          # an image of before the lead page
            (stage0(L.BOARD_1M), loader(0), loader(1), old_app()),
            (stage0(L.BOARD_1M), loader(0), loader(1), payload()),
            (stage0(), loader(0), loader(1), app(L.BOARD_1M.app_max + 2)),
            (stage0(L.BOARD_1M), loader(0), loader(1), app(L.BOARD_1M.app_max + 2)),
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
        for board in BOARDS:
            mkinstall.build(stage0(board, L.STAGE0_TAG_OFF + 8), loader(0, size=L.SLOT_IMAGE_MAX),
                            loader(1, size=L.SLOT_IMAGE_MAX), app(L.BOARD_1M.app_max))


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--write":
        for path, board in zip(sys.argv[2:], BOARDS):
            Path(path).write_bytes(fake(board))
        sys.exit(0)
    unittest.main()
