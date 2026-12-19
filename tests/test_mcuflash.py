"""Offline tests: mcuflash's check of what write-app may flash, on synthetic images in FreeHDS's layout V3
(stage 0 with its version tag, the main image, loader slots A and B with headers, commit record), the refusal of the
first layout's images, and write-stage0's page check and script order. Nothing touches a probe."""
import re
import shutil
import struct
import subprocess
import sys
import unittest
import zlib
from pathlib import Path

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


def stage0_page(size: int = 1200, version: int | None = M.STAGE0_VERSION) -> bytes:
    img = vec(max(size, M.STAGE0_TAG_OFF + 8) if version else size, M.STAGE0_BASE, 0x19)
    if version:
        struct.pack_into("<II", img, M.STAGE0_TAG_OFF, M.STAGE0_TAG_MAGIC, version)
        img[size:M.STAGE0_TAG_OFF] = b"\xff" * (M.STAGE0_TAG_OFF - size)
    return bytes(img)


def commit_of(app: bytes) -> bytes:
    return struct.pack("<4I", M.COMMIT_MAGIC, len(app), zlib.crc32(app),
                       ~(M.COMMIT_MAGIC ^ len(app) ^ zlib.crc32(app)) & 0xFFFFFFFF)


def install(slot_a: bytes | None = None, slot_b: bytes | None = None, app_len: int = 9000,
            stage0: bytes | None = None) -> bytearray:
    s0 = stage0 if stage0 is not None else stage0_page()
    app = bytes(vec(app_len, M.APP_BASE, 0x101, 3))
    a = slot_a if slot_a is not None else slot(loader(0))
    b = slot_b if slot_b is not None else slot(loader(1))
    out = s0 + b"\xff" * (M.STAGE0_SIZE - len(s0)) + app + b"\xff" * (M.APP_MAX - len(app)) + a + b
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
        self.assertEqual(M.check_install(bytes(install())), [])

    def test_a_bad_slot_is_reported_and_two_are_fatal(self):
        bad = bytearray(slot(loader(1)))
        bad[100] ^= 1
        self.assertEqual(len(M.check_install(bytes(install(slot_b=bytes(bad))))), 1)  # reported: write-app refuses any problem
        both = M.check_install(bytes(install(slot_a=bytes(bad), slot_b=bytes(bad))))
        self.assertTrue(any("no valid loader slot" in w for w in both))

    def test_bare_images(self):
        self.assertTrue(M.check_install(bytes(loader(0))))                        # a bare loader
        self.assertTrue(M.check_install(bytes(vec(140000, M.APP_BASE, 0x101))))   # a bare main image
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
        for off, what in ((0, "stage 0 vectors"), (M.APP_BASE - M.STAGE0_BASE + 500, "main image"),
                          (M.COMMIT_PAGE - M.STAGE0_BASE + 8, "commit crc"),
                          (M.SLOT_A_BASE - M.STAGE0_BASE + 100, "slot A image")):
            img = install()
            img[off] ^= 0x01
            self.assertTrue(M.check_install(bytes(img)), what)

    def test_slot_vectors_must_match_the_slot(self):
        b_linked_for_a = slot(loader(0))  # slot A's link offered as slot B
        self.assertTrue(any("slot B" in w for w in M.check_install(bytes(install(slot_b=b_linked_for_a)))))

    def test_layout(self):
        self.assertEqual(M.APP_BASE, M.STAGE0_BASE + M.STAGE0_SIZE)
        self.assertEqual(M.APP_BASE + M.APP_MAX, M.SLOT_A_BASE)
        self.assertEqual(M.SLOT_B_BASE + M.SLOT_SIZE, M.COMMIT_PAGE)
        self.assertEqual(M.APP_START, M.STAGE0_BASE)
        if M.BOARD == "HDS242S_V12":
            self.assertEqual((M.SLOT_A_BASE, M.SLOT_B_BASE), (0x0806F800, 0x08077800))
            self.assertEqual(M.FLASH_END, 0x08080000)  # the end of flash bank 0
            self.assertEqual(M.OWON_PAGES, 0x080FC000)  # Owon's flag page, record and calibration: never written
            self.assertEqual(M.FLASH_SIZE, 0x100000)
        else:
            self.assertEqual((M.SLOT_A_BASE, M.SLOT_B_BASE), (0x0806C800, 0x08074800))
            self.assertEqual(M.FLASH_END, 0x0807D000)  # Owon's per-unit pages start here: never written
            self.assertEqual(M.OWON_PAGES, M.FLASH_END)  # nothing between: restore-app checks no other range
            self.assertEqual(M.APP_MAX, 0x5F800)
            self.assertEqual(M.V1_APP_MAX, 0x56800)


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
                   "proc resume {} { puts RESUMED }\n" + M.CHECK_MODEL + "puts GOES-ON\n")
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
        struct.pack_into("<I", late, 4, M.STAGE0_BASE + M.STAGE0_TAG_OFF + 1)  # entry in the tag
        self.assertTrue(M.check_stage0(bytes(late)))

    def test_script_order_and_range(self):
        page = stage0_page()
        script = M.write_stage0_script(page, 500, Path("/tmp/after.bin"))
        writes = [(int(m[1], 16), int(m[2], 16)) for m in re.finditer(r"^mwh (0x[0-9a-f]+) (0x[0-9a-f]+);", script, re.M)]
        addrs = [a for a, _ in writes]
        self.assertTrue(all(M.STAGE0_BASE <= a < M.STAGE0_BASE + M.STAGE0_SIZE for a in addrs))  # nothing else is written
        self.assertEqual(addrs[-4:], [M.STAGE0_BASE + 4, M.STAGE0_BASE + 6, M.STAGE0_BASE, M.STAGE0_BASE + 2])
        body = addrs[:-4]
        self.assertEqual(body, sorted(body))
        self.assertTrue(all(a >= M.STAGE0_BASE + 8 for a in body))  # the vectors come after the body
        # what is written is the page's non-FF half-words, exactly
        want = {M.STAGE0_BASE + o: struct.unpack_from("<H", page.ljust(M.STAGE0_SIZE, b"\xff"), o)[0]
                for o in range(0, M.STAGE0_SIZE, 2)}
        self.assertEqual(dict(writes), {a: v for a, v in want.items() if v != 0xFFFF})
        self.assertEqual(script.count("page_erase"), 2)  # the proc's definition and its one call
        self.assertIn(f"page_erase {M.STAGE0_BASE:#x}", script)
        self.assertNotIn("flash write_bank", script)  # no ascending bulk write: the stack word must come last
        self.assertLess(script.index("hold_power\nreset halt"), script.index(f"page_erase {M.STAGE0_BASE:#x}"))
        # the stack word is the last write, its high half the very last
        self.assertEqual(writes[-1], (M.STAGE0_BASE + 2, 0x2000))
        self.assertEqual(writes[-2], (M.STAGE0_BASE, 0xFFF0))


if __name__ == "__main__":
    unittest.main()
