"""Offline tests: mcuflash's check of what write-app may flash, on synthetic images in FreeHDS's layout V3
(stage 0 with its version tag, the main image, loader slots A and B with headers, commit record), the refusal of the
first layout's images, and write-stage0's page check, slot check and script order. Nothing touches a probe."""
import argparse
import contextlib
import io
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools" / "re"))
import mcuflash as M  # noqa: E402

RAM_TOP = 0x2000FFF0


def vec(size: int, base: int, entry: int, fill: int = 7) -> bytearray:
    img = bytearray((i * fill) & 0xFF for i in range(size))
    struct.pack_into("<II", img, 0, RAM_TOP, base + entry)
    return img


def loader(slot: int, version: int = 4, size: int = 3000, bases=None) -> bytes:
    base = (bases or (M.SLOT_A_BASE, M.SLOT_B_BASE))[slot]
    img = vec(size, base, 0x41)
    struct.pack_into("<II", img, M.LOADER_TAG_OFF, M.LOADER_TAG_MAGIC, version)
    return bytes(img)


def slot(img: bytes, version: int = 4, size: int = M.SLOT_SIZE) -> bytes:
    crc, n = zlib.crc32(img), len(img)
    hdr = struct.pack("<5I", M.SLOT_MAGIC, version, n, crc, ~(M.SLOT_MAGIC ^ version ^ n ^ crc) & 0xFFFFFFFF)
    out = img + b"\xff" * (size - M.PAGE - n) + hdr  # the header page is the slot's last
    return out + b"\xff" * (size - len(out))


def stage0_page(size: int = 1200, version: int | None = -1, board: M.Board = M.BOARDS[0]) -> bytes:
    version = board.stage0_version if version == -1 else version
    img = vec(max(size, M.STAGE0_TAG_OFF + 8) if version else size, board.stage0_base, 0x19)
    if version:
        struct.pack_into("<II", img, M.STAGE0_TAG_OFF, M.STAGE0_TAG_MAGIC, version)
        img[size:M.STAGE0_TAG_OFF] = b"\xff" * (M.STAGE0_TAG_OFF - size)
    return bytes(img)


def commit_of(app: bytes) -> bytes:
    return struct.pack("<4I", M.COMMIT_MAGIC, len(app), zlib.crc32(app),
                       ~(M.COMMIT_MAGIC ^ len(app) ^ zlib.crc32(app)) & 0xFFFFFFFF)


def main_image(board: M.Board, size: int = 9000) -> bytes:
    """What lies at BOARD's app base: app.bin with its lead page (512 KB), or the image alone (1 MB)."""
    img = vec(size, M.APP_BASE_1M, 0x141, 3)
    struct.pack_into("<II", img, M.APP_TAG_OFF, M.APP_TAG_MAGIC, M.APP_BASE_1M)
    return bytes(img) if board is M.B1M else bytes(img[:8]).ljust(0x800, b"\xff") + bytes(img)


def install(slot_a: bytes | None = None, slot_b: bytes | None = None, stage0: bytes | None = None,
            board: M.Board = M.BOARDS[0], app: bytes | None = None) -> bytearray:
    s0 = stage0 if stage0 is not None else stage0_page(board=board)
    app = app if app is not None else main_image(board)
    a = slot_a if slot_a is not None else slot(loader(0))
    b = slot_b if slot_b is not None else slot(loader(1))
    out = s0 + b"\xff" * (M.STAGE0_SIZE - len(s0)) + app + b"\xff" * (board.app_max - len(app)) + a + b
    return bytearray(out + commit_of(app))


def install_v1() -> bytearray:
    """An install image of the first layout: stage 0 (no tag), slots A and B, the main image, FF, commit."""
    s0 = stage0_page(1200, None)
    a = slot(loader(0, bases=(M.V1_SLOT_A_BASE, M.V1_SLOT_B_BASE)), size=M.V1_SLOT_SIZE)
    b = slot(loader(1, bases=(M.V1_SLOT_A_BASE, M.V1_SLOT_B_BASE)), size=M.V1_SLOT_SIZE)
    app = bytes(vec(9000, M.V1_APP_BASE, 0x101, 3))
    out = s0 + b"\xff" * (M.STAGE0_SIZE - len(s0)) + a + b + app
    return bytearray(out + b"\xff" * (M.V1_COMMIT_PAGE - M.V1_APP_BASE - len(app)) + commit_of(app))


class CheckInstall(unittest.TestCase):
    def test_complete_image(self):
        for board in M.BOARDS:
            with self.subTest(board.name):
                img = bytes(install(board=board))
                self.assertEqual(M.check_install(img), [])
                self.assertIs(M.install_board(img), board)
        if M.B512K in M.BOARDS:  # one up to 0.24
            self.assertEqual(M.check_install(bytes(install(app=bytes(vec(9000, M.APP_BASE_512K, 0x101, 3))))), [])

    @unittest.skipIf(M.BOARD != "HDS25S", "that build knows one board")
    def test_an_image_for_the_other_board(self):
        """The board is stage 0's; the rest must be for the same one, by length, link and tag."""
        for board, other in (M.BOARDS, M.BOARDS[::-1]):
            why = M.check_install(bytes(install(board=board, app=main_image(other))))
            self.assertTrue(any("main image" in w for w in why), (board.name, why))
            self.assertTrue(M.check_install(bytes(install(board=board, stage0=stage0_page(board=other)))))
        old = bytes(vec(9000, M.APP_BASE_1M, 0x101, 3))  # linked there but untagged: not one of ours for the 1 MB board
        self.assertTrue(any("not for the 1 MB board" in w for w in M.check_install(bytes(install(board=M.B1M, app=old)))))

    @unittest.skipIf(M.BOARD != "HDS25S", "PR #11's layout is this build's own")
    def test_the_first_1mb_build_is_refused(self):  # PR #11: stage 0 tagged 3, slots 12 KB higher, a longer file
        first = install(board=M.B1M, stage0=stage0_page(1200, 3, M.B1M))
        self.assertTrue(any("version tag of 4" in w for w in M.check_install(bytes(first))))
        self.assertTrue(M.check_install(bytes(first[:-16]) + b"\xff" * 0x3000 + bytes(first[-16:])))

    def test_a_bad_slot_is_reported_and_two_are_fatal(self):
        bad = bytearray(slot(loader(1)))
        bad[100] ^= 1
        self.assertEqual(len(M.check_install(bytes(install(slot_b=bytes(bad))))), 1)  # reported: write-app refuses any problem
        both = M.check_install(bytes(install(slot_a=bytes(bad), slot_b=bytes(bad))))
        self.assertTrue(any("no valid loader slot" in w for w in both))

    def test_bare_images(self):
        self.assertTrue(M.check_install(bytes(loader(0))))                        # a bare loader
        self.assertTrue(M.check_install(bytes(vec(140000, M.APP_BASE_512K, 0x101))))   # a bare main image
        self.assertTrue(M.check_install(bytes(install())[:-16]))                  # no commit record
        self.assertTrue(M.check_install(b""))

    @unittest.skipIf(M.BOARD != "HDS25S", "layout V1 existed only on the HDS25S board")
    def test_first_layout_is_refused_and_named(self):
        v1 = install_v1()
        self.assertEqual(len(v1), len(install()))  # the same size: only the contents tell
        why = M.check_install(bytes(v1))
        self.assertEqual(len(why), 1)
        self.assertIn("first layout", why[0])
        # and a V3 image is not taken for a V1 one
        self.assertFalse(any("first layout" in w for w in M.check_install(bytes(install()))))

    def test_stage0_needs_its_tag(self):
        why = M.check_install(bytes(install(stage0=stage0_page(1200, None))))
        self.assertTrue(any("version tag" in w for w in why))
        why = M.check_install(bytes(install(stage0=stage0_page(1200, 1))))
        self.assertTrue(any("version tag" in w for w in why))
        self.assertTrue(any("version tag" in w for w in M.check_install(bytes(install(stage0=stage0_page(1200, 2))))))  # V2: other slots
        self.assertEqual(M.check_install(bytes(install(stage0=stage0_page(1200, 4)))), [])  # a later version is fine

    def test_damage(self):
        base = M.BOARDS[0].stage0_base
        for off, what in ((0, "stage 0 vectors"), (M.BOARDS[0].app_base - base + 500, "main image"),
                          (M.COMMIT_PAGE - base + 8, "commit crc"),
                          (M.SLOT_A_BASE - base + 100, "slot A image")):
            img = install()
            img[off] ^= 0x01
            self.assertTrue(M.check_install(bytes(img)), what)

    def test_slot_vectors_must_match_the_slot(self):
        b_linked_for_a = slot(loader(0))  # slot A's link offered as slot B
        self.assertTrue(any("slot B" in w for w in M.check_install(bytes(install(slot_b=b_linked_for_a)))))

    def test_layout(self):
        for b in M.BOARDS:
            self.assertEqual(b.app_base, b.stage0_base + M.STAGE0_SIZE)
            self.assertEqual(b.app_base + b.app_max, M.SLOT_A_BASE)
            self.assertLessEqual(b.restore_end, min(b.owon_pages, 0x08080000))  # flash bank 0
        self.assertEqual(M.SLOT_B_BASE + M.SLOT_SIZE, M.COMMIT_PAGE)
        if M.BOARD == "HDS242S_V12":  # this fork's build: the 1 MB board alone, ours to the end of bank 0
            self.assertEqual((M.SLOT_A_BASE, M.SLOT_B_BASE), (0x0806F800, 0x08077800))
            self.assertEqual(M.FLASH_END, 0x08080000)
            self.assertEqual(M.BOARDS, (M.B1M,))
            self.assertEqual((M.B1M.stage0_base, M.B1M.owon_pages, M.B1M.restore_end), (0x0800D000, 0x080FC000, 0x08080000))
            self.assertEqual((M.B1M.app_max, M.B1M.stage0_version), (0x62000, 3))
        else:
            self.assertEqual((M.SLOT_A_BASE, M.SLOT_B_BASE), (0x0806C800, 0x08074800))
            self.assertEqual(M.FLASH_END, 0x0807D000)  # Owon's per-unit pages start here on the 512 KB board
            self.assertEqual((M.B512K.stage0_base, M.B512K.owon_pages, M.B512K.restore_end), (0x0800C800, 0x0807D000, 0x0807D000))
            self.assertEqual((M.B1M.stage0_base, M.B1M.owon_pages, M.B1M.restore_end), (0x0800D000, 0x080FC000, 0x08080000))
            self.assertEqual((M.B512K.app_max, M.B1M.app_max, M.V1_APP_MAX), (0x5F800, 0x5F000, 0x56800))


class Model(unittest.TestCase):
    YES = ("HDS2-25-2S_1", "HDS2-25-2_1", "HDS242_1", "HDS242S_1", "HDS252S_1", "HDS272_1", "HDS272S_1")
    NO = ("HDS2102S_1", "HDS2102S_LS", "HDS2102_LS", "HDS2202S_LS", "HDS272SE_1", "HDS272S", "HDS272S_LS", "", "\xff" * 20)

    def test_rule(self):
        for m in self.YES:
            self.assertTrue(re.search(M.MODEL_RE, m), m)
        for m in self.NO:
            self.assertFalse(re.search(M.MODEL_RE, m), m)

    @unittest.skipUnless(shutil.which("tclsh"), "no tclsh")
    def test_script_refuses_and_resumes(self):
        for m in self.YES + self.NO:
            rec = " ".join(f"{b:#x}" for b in m.encode("latin-1").ljust(20, b"\0"))
            tcl = (f"proc read_memory {{a w n}} {{ return {{{rec}}} }}\nproc echo {{s}} {{ puts $s }}\n"
                   "proc halt {} {}\n"
                   "proc reading {b} { if {[catch {uplevel #0 $b} e]} { puts RESUMED; error $e } }\n" + M.check_model(M.B512K) + "puts GOES-ON\n")
            p = subprocess.run(["tclsh"], input=f"if {{[catch {{{tcl}}} e]}} {{ puts $e }}\n", capture_output=True, text=True,
                               timeout=20, errors="replace")
            self.assertEqual("GOES-ON" in p.stdout, m in self.YES, (m, p.stdout, p.stderr))
            self.assertEqual("RESUMED" in p.stdout and "refused: FreeHDS does not run" in p.stdout, m in self.NO, m)


class WriteStage0(unittest.TestCase):
    def test_page_check(self):
        self.assertEqual(M.check_stage0(stage0_page()), [])
        self.assertEqual(M.check_stage0(stage0_page()[:M.STAGE0_TAG_OFF + 8]), [])
        self.assertTrue(M.check_stage0(stage0_page(1200, None)))        # the first build: no tag
        self.assertTrue(M.check_stage0(stage0_page(1200, 2)))           # layout V2: 48 KB slots
        self.assertTrue(M.check_stage0(b"\x00" * 100))                  # no vectors
        self.assertTrue(M.check_stage0(stage0_page() + b"\x00" * 16))  # over a page
        self.assertTrue(M.check_stage0(bytes(loader(0))))               # a loader is not a stage 0
        late = bytearray(stage0_page())
        struct.pack_into("<I", late, 4, M.STAGE0_BASE_512K + M.STAGE0_TAG_OFF + 1)  # entry in the tag
        self.assertTrue(M.check_stage0(bytes(late)))
        self.assertEqual(M.check_stage0(stage0_page(board=M.B1M)), [])
        older = M.B1M.stage0_version - 1
        self.assertTrue(M.check_stage0(stage0_page(1200, older, M.B1M)))  # an older tag (upstream: PR #11's): other slot addresses

    def test_script_order_and_range(self):
        for board in M.BOARDS:
            with self.subTest(board.name):
                self.script_order_and_range(board)

    def script_order_and_range(self, board):
        page, base = stage0_page(board=board), board.stage0_base
        script = M.write_stage0_script(page, 500, Path("/tmp/after.bin"))
        writes = [(int(m[1], 16), int(m[2], 16)) for m in re.finditer(r"^mwh (0x[0-9a-f]+) (0x[0-9a-f]+);", script, re.M)]
        addrs = [a for a, _ in writes]
        self.assertTrue(all(base <= a < base + M.STAGE0_SIZE for a in addrs))  # nothing else is written
        self.assertEqual(addrs[-4:], [base + 4, base + 6, base, base + 2])
        body = addrs[:-4]
        self.assertEqual(body, sorted(body))
        self.assertTrue(all(a >= base + 8 for a in body))  # the vectors come after the body
        # what is written is the page's non-FF half-words, exactly
        want = {base + o: struct.unpack_from("<H", page.ljust(M.STAGE0_SIZE, b"\xff"), o)[0]
                for o in range(0, M.STAGE0_SIZE, 2)}
        self.assertEqual(dict(writes), {a: v for a, v in want.items() if v != 0xFFFF})
        self.assertEqual(script.count("page_erase"), 2)  # the proc's definition and its one call
        self.assertIn(f"page_erase {base:#x}", script)
        self.assertNotIn("flash write_bank", script)  # no ascending bulk write: the stack word must come last
        self.assertLess(script.index("hold_power\nreset halt"), script.index(f"page_erase {base:#x}"))
        # the slots are judged first, with the core halted and nothing else touched yet
        order = [script.index(x) for x in ("reading {\nhalt\nset a [slot_fault", "\nhold_power\nreset halt", "\nfmc_unlock\n")]
        self.assertEqual(order, sorted(order))
        # the stack word is the last write, its high half the very last
        self.assertEqual(writes[-1], (base + 2, 0x2000))
        self.assertEqual(writes[-2], (base, 0xFFF0))

    def test_a_later_stage0_needs_its_own_tool(self):
        with tempfile.NamedTemporaryFile() as f, contextlib.redirect_stdout(io.StringIO()) as said, \
                mock.patch.object(M, "openocd", side_effect=AssertionError("a session was opened")):
            f.write(stage0_page(1200, M.STAGE0_VERSION_512K + 1))
            f.flush()
            self.assertEqual(M.write_stage0(argparse.Namespace(image=f.name, interface="x", speed=500)), 2)
        self.assertIn("later layout", said.getvalue())


@unittest.skipUnless(shutil.which("tclsh"), "no tclsh")
class SlotFault(unittest.TestCase):
    """The slot check of write-stage0's session, run on simulated flash, against _slot_ok (slots.c's rules)."""

    def judge(self, pairs: list[tuple[bytes, bytes]]) -> list[tuple[str, str]]:
        """slot_fault of slots A and B in each simulated flash."""
        with tempfile.TemporaryDirectory() as d:
            tcl = "proc feed {} {}\n" + M.SLOT_PROCS + f"""proc read_memory {{a w n}} {{
  global mem
  binary scan [string range $mem [expr {{$a - {M.SLOT_A_BASE}}}] [expr {{$a - {M.SLOT_A_BASE} + 4 * $n - 1}}]] iu$n v
  return $v
}}
"""
            for i, (a, b) in enumerate(pairs):
                (Path(d) / f"{i}").write_bytes(a + b)
                tcl += (f"set f [open {{{d}/{i}}} rb]; set mem [read $f]; close $f\n"
                        f"puts \"[slot_fault {M.SLOT_A_BASE:#x}]|[slot_fault {M.SLOT_B_BASE:#x}]\"\n")
            p = subprocess.run(["tclsh"], input=tcl, capture_output=True, text=True, timeout=60)
        self.assertEqual((p.returncode, p.stderr), (0, ""))
        return [tuple(line.split("|")) for line in p.stdout.splitlines()]

    @staticmethod
    def header(s: bytearray, **over):
        """S's header with fields changed and the check word made right again."""
        f = dict(zip(("magic", "version", "length", "crc"), struct.unpack_from("<4I", s, M.SLOT_HEADER_OFF))) | over
        struct.pack_into("<5I", s, M.SLOT_HEADER_OFF, *f.values(), ~(f["magic"] ^ f["version"] ^ f["length"] ^ f["crc"]) & 0xFFFFFFFF)

    def test_named_faults(self):
        good = slot(loader(0))
        blank = b"\xff" * M.SLOT_SIZE

        def changed(**over):
            s = bytearray(good)
            self.header(s, **over)
            return bytes(s)

        def poked(off, v):  # an image word changed, the header's CRC with it
            img = bytearray(loader(0))
            struct.pack_into("<I", img, off, v)
            return slot(bytes(img))
        flipped, check, body = bytearray(good), bytearray(good), bytearray(good)
        flipped[M.SLOT_HEADER_OFF] ^= 1
        check[M.SLOT_HEADER_OFF + 16] ^= 1
        body[2999] ^= 0x80  # the image's last byte
        cases = [(good, ""), (slot(loader(0, 27, 3001), 27), ""), (slot(loader(0, 1, M.SLOT_IMAGE_MAX), 1), ""),
                 (blank, "no slot header"), (bytes(flipped), "no slot header"), (bytes(check), "damaged header"),
                 (changed(version=0), "bad version or length"), (changed(length=0x107), "bad version or length"),
                 (changed(length=M.SLOT_IMAGE_MAX + 1), "bad version or length"),
                 (slot(loader(1)), "vectors not for this slot"),  # slot B's image, or one linked for another layout
                 (slot(loader(0, bases=(M.V1_SLOT_A_BASE, 0))), "vectors not for this slot"),
                 (poked(0, 0x20010000), "vectors not for this slot"), (poked(0, 0x2000FFEC), "vectors not for this slot"),
                 (poked(4, M.SLOT_A_BASE + 0x40), "vectors not for this slot"),  # not Thumb
                 (poked(M.LOADER_TAG_OFF, 0), "no matching loader tag"), (changed(version=5), "no matching loader tag"),
                 (bytes(body), "damaged image"), (changed(length=2999), "damaged image")]
        for (img, want), (got, b) in zip(cases, self.judge([(img, blank) for img, _ in cases]), strict=True):
            self.assertEqual((got, b), (want, "no slot header"))
            self.assertEqual(M._slot_ok(img, M.SLOT_A_BASE) is not None, want == "", want)

    def test_agrees_with_slot_ok(self):
        rnd = random.Random(20261221)
        pairs = []
        for _ in range(60):
            pair = []
            for i in (0, 1):
                v = rnd.randrange(1, 40)
                s = bytearray(slot(loader(i, v, rnd.randrange(M.LOADER_TAG_OFF + 8, 4000)), v))
                for _ in range(rnd.randrange(3)):  # bits flipped anywhere that counts, or in the unused rest
                    o = rnd.choice((rnd.randrange(8), rnd.randrange(0x100, 0x108), rnd.randrange(5000), M.SLOT_HEADER_OFF + rnd.randrange(24)))
                    s[o] ^= 1 << rnd.randrange(8)
                if rnd.random() < 0.3:
                    self.header(s, magic=M.SLOT_MAGIC)
                pair.append(bytes(s))
            pairs.append(tuple(pair))
        want = [(M._slot_ok(a, M.SLOT_A_BASE) is not None, M._slot_ok(b, M.SLOT_B_BASE) is not None) for a, b in pairs]
        self.assertEqual([(a == "", b == "") for a, b in self.judge(pairs)], want)
        self.assertTrue({(True, True), (True, False), (False, True), (False, False)} <= set(want))  # the cases mean something


if __name__ == "__main__":
    unittest.main()
