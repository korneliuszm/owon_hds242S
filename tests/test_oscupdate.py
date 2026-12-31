"""Offline tests: oscupdate's BLE send loop against a model of the loader's :LOADer:DATA? (update.c), with lines
damaged, replies lost and lines lost on the way."""
import base64
import contextlib
import io
import random
import re
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import oscupdate  # noqa: E402

LINE = re.compile(r"^:LOAD:DATA\? (\d+),([0-9A-F]+),([0-9A-F]{8})$")


class FakeLoader:
    """As update.c q_data: a whole, in-order line is stored; anything else only returns the count."""

    def __init__(self, length: int):
        self.data, self.length = bytearray(), length

    def handle(self, line: str) -> str:
        assert len(line) <= 256, len(line)  # SCPI_LINE_MAX
        m = LINE.match(line)
        if m:
            off, part = int(m[1]), bytes.fromhex(m[2])
            if zlib.crc32(part) == int(m[3], 16) and off == len(self.data):
                if off + len(part) > self.length:
                    return "error"
                self.data += part
        return str(len(self.data))


class Link:
    """Faults between host and loader: a line damaged (one digit), lost, or its reply lost."""

    def __init__(self, loader: FakeLoader, damage=0.0, lose_line=0.0, lose_reply=0.0, seed=1):
        self.loader, self.rng = loader, random.Random(seed)
        self.damage, self.lose_line, self.lose_reply = damage, lose_line, lose_reply

    def ask(self, line: str) -> str:
        if self.rng.random() < self.lose_line:
            raise TimeoutError
        if self.rng.random() < self.damage:
            i = self.rng.randrange(14, len(line) - 9)
            line = line[:i] + ("1" if line[i] == "0" else "0") + line[i + 1:]
        reply = self.loader.handle(line)
        if self.rng.random() < self.lose_reply:
            raise TimeoutError
        return reply


def image(n: int) -> bytes:
    return bytes((i * 7 + (i >> 8)) & 0xFF for i in range(n))


class SendAcked(unittest.TestCase):
    def test_clean(self):
        img = image(140_001)
        loader = FakeLoader(len(img))
        stats = oscupdate.send_acked(Link(loader).ask, img)
        self.assertEqual(bytes(loader.data), img)
        self.assertEqual(stats["lines"], -(-len(img) // oscupdate.CHUNK))
        self.assertEqual(stats["resent"], 0)

    def test_faults(self):
        img = image(50_000)
        loader = FakeLoader(len(img))
        link = Link(loader, damage=0.05, lose_line=0.03, lose_reply=0.03)
        stats = oscupdate.send_acked(link.ask, img)
        self.assertEqual(bytes(loader.data), img)
        self.assertGreater(stats["resent"], 10)
        self.assertGreater(stats["timeouts"], 5)

    def test_progress_ends_at_length(self):
        img, seen = image(1000), []
        oscupdate.send_acked(Link(FakeLoader(1000)).ask, img, seen.append)
        self.assertEqual(seen[-1], 1000)
        self.assertEqual(seen, sorted(seen))

    def test_gives_up(self):
        img = image(1000)
        with self.assertRaisesRegex(RuntimeError, "no progress after 8 tries"):
            oscupdate.send_acked(Link(FakeLoader(1000), lose_line=1.0).ask, img)

    def test_error_stops(self):
        img = image(1000)
        with self.assertRaisesRegex(RuntimeError, "'error'"):
            oscupdate.send_acked(Link(FakeLoader(500)).ask, img)  # announced shorter: the loader fails the job

    def test_line_fits_with_largest_offset(self):
        img = image(oscupdate.APP_MAX_512K)
        self.assertLessEqual(len(oscupdate.data_line(img, oscupdate.APP_MAX_512K - oscupdate.CHUNK)), 256)


PUT = re.compile(r"^:LOAD:PUT(\??)(?: (\d+),([A-Za-z0-9+/]+),([0-9A-F]{8}))?$")
FLASH_PAGE, LOADER_WINDOW = 2048, 8192


class FakeWindowLoader:
    """As update.c for PUT and PUT?: a whole, in-order line is kept in the window, anything else ignored; only
    PUT? (or a bare one) writes the complete pages and answers with the bytes received in order."""

    def __init__(self, length: int):
        self.data, self.length, self.flashed, self.erases = bytearray(), length, 0, 0
        self.lines, self.failed = 0, False

    def handle(self, line: str):
        assert len(line) <= 256, len(line)  # SCPI_LINE_MAX
        self.lines += 1
        m = PUT.match(line)
        if not m:
            return None
        ack, off, b64, crc = m.groups()
        if self.failed:
            return "error" if ack else None
        if off is not None and len(b64) % 4 != 1:
            part = base64.b64decode(b64 + "=" * (-len(b64) % 4))
            if zlib.crc32(part) == int(crc, 16) and int(off) == len(self.data):
                if len(self.data) + len(part) > self.length:
                    self.failed = True  # the job ends, as update.c fail()
                    return "error" if ack else None
                if len(self.data) + len(part) - self.flashed <= LOADER_WINDOW:
                    self.data += part
        if not ack:
            return None
        whole = (len(self.data) - self.flashed) // FLASH_PAGE
        self.erases += whole
        self.flashed += whole * FLASH_PAGE
        return str(len(self.data))


class WindowLink:
    """Faults per line: lost, or damaged (one character); and the acknowledgement lost."""

    def __init__(self, loader, damage=0.0, lose_line=0.0, lose_ack=0.0, seed=1):
        self.loader, self.rng, self.asks = loader, random.Random(seed), []
        self.damage, self.lose_line, self.lose_ack = damage, lose_line, lose_ack

    def ask(self, lines):
        self.asks.append(list(lines))
        reply = None
        for line in lines:
            if self.rng.random() < self.lose_line:
                continue
            if self.rng.random() < self.damage and len(line) > 30:  # not the bare PUT?
                i = self.rng.randrange(14, len(line) - 9)
                line = line[:i] + ("A" if line[i] == "B" else "B") + line[i + 1:]
            got = self.loader.handle(line)
            reply = got if got is not None else reply
        if reply is None or self.rng.random() < self.lose_ack:
            raise TimeoutError
        return reply


class SendWindowed(unittest.TestCase):
    LINE = 171

    def run_send(self, n, window=4096, seed=1, **faults):
        img = image(n)
        loader = FakeWindowLoader(n)
        link = WindowLink(loader, seed=seed, **faults)
        stats = oscupdate.send_windowed(link.ask, img, window, self.LINE)
        return img, loader, link, stats

    def test_clean(self):
        img, loader, link, stats = self.run_send(140_001)
        self.assertEqual(bytes(loader.data), img)
        self.assertEqual(stats["resent"], 0)
        self.assertEqual(stats["timeouts"], 0)
        self.assertEqual(stats["windows"], -(-len(img) // 4096))
        self.assertEqual(loader.erases, len(img) // FLASH_PAGE)  # whole pages only; END? writes the tail

    def test_window_shape(self):
        img, loader, link, _ = self.run_send(140_001, window=4096)
        for lines in link.asks:
            self.assertTrue(all(not line.startswith(":LOAD:PUT?") for line in lines[:-1]))
            self.assertTrue(lines[-1].startswith(":LOAD:PUT?"))
            offs = [int(re.match(r"^:LOAD:PUT\?? (\d+),", line)[1]) for line in lines]
            self.assertEqual(offs, sorted(offs))
            self.assertLessEqual(offs[-1] // 4096, (offs[0]) // 4096 + 0)  # one window of the image
            self.assertLessEqual(len(lines), -(-4096 // self.LINE))

    def test_base64_is_unpadded_and_short(self):
        img = image(300)
        for n in (170, 171, 172, 1, 2, 3):
            line = oscupdate.put_line(img, 0, n, True)
            self.assertNotIn("=", line)
            m = PUT.match(line)
            self.assertEqual(base64.b64decode(m[3] + "=" * (-len(m[3]) % 4)), img[:n])
        biggest = oscupdate.put_line(image(oscupdate.APP_MAX_512K), oscupdate.APP_MAX_512K - self.LINE, self.LINE, True)
        self.assertLessEqual(len(biggest), 256)

    def test_faults(self):
        for seed in range(5):
            img, loader, link, stats = self.run_send(60_000, seed=seed, damage=0.03, lose_line=0.03, lose_ack=0.1)
            self.assertEqual(bytes(loader.data), img)
            self.assertGreater(stats["resent"], 3)
            self.assertGreater(stats["timeouts"], 1)

    def test_window_sizes(self):
        for window in (2048, 4096, 8192):
            img, loader, _, stats = self.run_send(70_000, window=window, lose_line=0.02, seed=3)
            self.assertEqual(bytes(loader.data), img)

    def test_progress_ends_at_length(self):
        img, seen = image(5000), []
        oscupdate.send_windowed(WindowLink(FakeWindowLoader(5000)).ask, img, 4096, self.LINE, seen.append)
        self.assertEqual(seen[-1], 5000)
        self.assertEqual(seen, sorted(seen))

    def test_gives_up(self):
        img = image(5000)
        link = WindowLink(FakeWindowLoader(5000), lose_line=1.0)
        with self.assertRaisesRegex(RuntimeError, "no progress after 8 tries"):
            oscupdate.send_windowed(link.ask, img, 4096, self.LINE)

    def test_error_stops(self):
        img = image(5000)
        with self.assertRaisesRegex(RuntimeError, "'error'"):
            oscupdate.send_windowed(WindowLink(FakeWindowLoader(3000)).ask, img, 4096, self.LINE)

    def test_lost_ack_asks_instead_of_resending(self):
        img = image(4096)
        link = WindowLink(FakeWindowLoader(4096), lose_ack=0.0)
        calls = []

        def ask(lines):
            calls.append(lines)
            if len(calls) == 1:
                link.ask(lines)  # the loader got the window, its reply was lost
                raise TimeoutError
            return link.ask(lines)

        stats = oscupdate.send_windowed(ask, img, 4096, self.LINE)
        self.assertEqual(calls[1], [":LOAD:PUT?"])
        self.assertEqual((stats["timeouts"], stats["windows"], stats["resent"]), (1, 1, 0))


def linked(base: int, n: int = 5000) -> bytes:
    """A main image of N bytes linked at BASE (vectors only)."""
    img = bytearray(image(n))
    img[0:8] = (0x2000FFF0).to_bytes(4, "little") + (base + 0x101).to_bytes(4, "little")
    return bytes(img)


# Independent expected layouts (src/layout.h): what the loader of each board says
REPLY_512K, REPLY_1M = "0800D000,391168,3,", "0800D800,389120,3,"
PR11_REPLY = "0800D800,401408,3"  # the first build for the 1 MB board (PR #11): its slots lie elsewhere


def app_bin(n: int = 20000) -> bytes:
    """A new app.bin: the 2 KB lead page, then N bytes of image linked at 0x0800D800 with its tag."""
    img = bytearray(linked(0x0800D800, n))
    img[0x100:0x108] = b"TASO" + (0x0800D800).to_bytes(4, "little")
    lead = bytearray(b"\xff" * 2048)
    lead[:8] = img[:8]
    lead[0x10:0x1C] = b"PLSO" + (1).to_bytes(4, "little") + (0x0800D800).to_bytes(4, "little")
    return bytes(lead + img)


class Layouts(unittest.TestCase):
    """One layout, V3 (loader V21 on), at two places: the loader must say so, and the image must be linked for it."""

    def test_constants(self):
        self.assertEqual((oscupdate.LAYOUT_512K.base, oscupdate.LAYOUT_512K.max), (0x0800D000, 0x5F800))
        self.assertEqual((oscupdate.LAYOUT_1M.base, oscupdate.LAYOUT_1M.max), (0x0800D800, 0x5F000))
        self.assertEqual((oscupdate.SLOT_A_BASE, oscupdate.SLOT_B_BASE), (0x0806C800, 0x08074800))
        self.assertFalse(hasattr(oscupdate, "V1_APP_BASE"))

    def test_parse_layout(self):
        self.assertEqual(oscupdate.parse_layout(REPLY_512K + "0"), oscupdate.LAYOUT_512K)
        self.assertEqual(oscupdate.parse_layout(REPLY_1M + "0"), oscupdate.LAYOUT_1M)
        self.assertEqual(oscupdate.parse_layout(REPLY_512K + "1\r\n"),
                         oscupdate.Layout(3, 0x0800D000, 391168, True))

    def test_a_loader_that_does_not_say_is_refused(self):  # review H1: no guess of V1 from a failed reply
        asked = []

        class Old:
            def query(self, cmd):
                asked.append(cmd)
                raise oscupdate.hds25s.HDS25SError("scope rejected")

        class Late:  # over BLE, the first reply read can be another query's
            def __init__(self):
                self.n = 0

            def query(self, cmd):
                self.n += 1
                return "OpenScopemeter,HDS25S,1,loader V10" if self.n == 1 else REPLY_512K + "0"

        with self.assertRaises(SystemExit) as e:
            oscupdate.loader_layout(Old())
        self.assertIn("first layout", str(e.exception))
        self.assertEqual(asked, [":LOADer:LAYout?"] * 2)
        self.assertEqual(oscupdate.loader_layout(Late()), oscupdate.LAYOUT_512K)

    def test_image_must_match_the_loader(self):
        self.assertIsNone(oscupdate.check_image(linked(oscupdate.APP_BASE_512K), oscupdate.LAYOUT_512K))
        why = oscupdate.check_image(linked(0x08025000), oscupdate.LAYOUT_512K)  # an old build of the first layout
        self.assertIn("not a main image linked at 0x800d000", why)
        self.assertIn("not a main image", oscupdate.check_image(linked(0x08100000), oscupdate.LAYOUT_512K))
        v1 = oscupdate.Layout(1, 0x08025000, 0x56800)
        self.assertIn("this tool knows V3", oscupdate.check_image(linked(0x08025000), v1))

    def test_a_v2_loader_gets_nothing(self):  # 48 KB slots: the unit moves to V3 first, once, with M3 from its tag
        v2 = oscupdate.Layout(2, oscupdate.APP_BASE_512K, 0x57800)
        for img in (linked(oscupdate.APP_BASE_512K), linked(oscupdate.APP_BASE_512K, 0x57800)):
            self.assertIn("layout V2", oscupdate.check_image(img, v2))
            self.assertIn("tag layout-v2-migration", oscupdate.check_image(img, v2))

    def test_sizes(self):
        self.assertIsNone(oscupdate.check_image(linked(oscupdate.APP_BASE_512K, oscupdate.APP_MAX_512K), oscupdate.LAYOUT_512K))
        self.assertIn("takes 8 to", oscupdate.check_image(linked(oscupdate.APP_BASE_512K, oscupdate.APP_MAX_512K + 2),
                                                          oscupdate.LAYOUT_512K))
        self.assertIsNotNone(oscupdate.check_image(b"\x00" * 4, oscupdate.LAYOUT_512K))

    def test_a_loader_that_writes_nothing_is_refused(self):
        dry = oscupdate.Layout(3, oscupdate.APP_BASE_512K, oscupdate.APP_MAX_512K, True)
        self.assertIn("rehearsal", oscupdate.check_image(linked(oscupdate.APP_BASE_512K), dry))


class FakeScope:
    """A scope in its loader as update.c answers over USB: LAYout?, BEGin, DATA, END?, RUN."""

    def __init__(self, layout: str):
        self.layout, self.base = layout, int(layout.split(",")[0], 16)
        self.data, self.length, self.crc, self.begun, self.running = bytearray(), 0, 0, 0, False

    def idn(self):
        return "FreeHDS,HDS242S,SER," + ("0.25.0" if self.running else "loader V28 slot A")

    def query(self, cmd):
        return {":LOADer:LAYout?": self.layout, ":SYSTem:ERRor?": '0,"No error"', "*IDN?": self.idn()}.get(cmd, "IDLE")

    def write(self, cmd):
        head, _, arg = cmd.partition(" ")
        if head == ":LOADer:BEGin":
            n, crc = arg.split(",")
            self.data, self.length, self.crc, self.begun = bytearray(), int(n), int(crc, 16), self.begun + 1
        self.running |= head == ":LOADer:RUN"

    def _send(self, cmd):
        off, part = cmd.removeprefix(":LOADer:DATA ").split(",")
        assert int(off) == len(self.data)
        self.data += bytes.fromhex(part)

    def query_raw(self, cmd, timeout_ms=0):
        assert cmd == ":LOADer:END?"
        reset, tag, link = (int.from_bytes(self.data[o:o + 4], "little") for o in (4, 0x100, 0x104))
        ok = (len(self.data) == self.length and zlib.crc32(self.data) == self.crc
              and self.base <= reset - 1 < self.base + self.length
              and (link == self.base if tag == 0x4F534154 else self.base == 0x0800D000))
        return b"OK\n" if ok else b"error\n"

    def close(self):
        pass


class BothBoards(unittest.TestCase):
    """One app.bin to either board, older files to the 512 KB one alone (docs/models.md)."""

    def send(self, scope: FakeScope, img: bytes) -> str:
        """update() of IMG over USB; what it was refused with, or "" and SCOPE runs it."""
        fake = mock.Mock(time=oscupdate.time.time, sleep=lambda s: None, monotonic=oscupdate.time.monotonic)
        with tempfile.NamedTemporaryFile() as f, mock.patch.object(oscupdate, "connect", lambda *a: scope), \
                mock.patch.object(oscupdate, "time", fake), mock.patch("builtins.print"):
            f.write(img)
            f.flush()
            try:
                oscupdate.update(Path(f.name))
            except SystemExit as e:
                self.assertFalse(scope.running)
                return str(e)
        self.assertTrue(scope.running)
        return ""

    def test_new_file(self):
        img = app_bin()
        small, big = FakeScope(REPLY_512K + "0"), FakeScope(REPLY_1M + "0")
        self.assertEqual((self.send(small, img), self.send(big, img)), ("", ""))
        self.assertEqual(bytes(small.data), img)  # whole, as released tools send it
        self.assertEqual(bytes(big.data), img[2048:])
        self.assertEqual(big.crc, zlib.crc32(img[2048:]))  # the commit record covers what is there

    def test_down_and_up_again(self):
        scope = FakeScope(REPLY_512K + "0")
        for img in (app_bin(), linked(0x0800D000, 30001), app_bin()):  # to a 0.24 file and back
            scope.running = False
            self.assertEqual(self.send(scope, img), "")
            self.assertEqual(bytes(scope.data), img)

    def test_what_the_1mb_board_refuses(self):
        old = linked(0x0800D000, 30001)
        broken = bytearray(app_bin())
        broken[0x10] ^= 1
        untagged = bytearray(app_bin())
        untagged[2048 + 0x100] ^= 1
        for img in (old, old[2048:], app_bin()[2048:], bytes(broken), bytes(untagged), linked(0x0800D800, 30001)):
            scope = FakeScope(REPLY_1M + "0")
            self.assertIn("1 MB MCU", self.send(scope, img))
            self.assertEqual(scope.begun, 0)

    def test_what_the_512k_boards_refuse(self):
        stage0 = bytearray(linked(0x0800D000, 2040))
        stage0[0x7F0:0x7F8] = b"0SSO" + (4).to_bytes(4, "little")  # stage0-1mb.bin: linked where the main image goes
        for img, why in ((app_bin()[2048:], "without its first 2048 bytes"), (bytes(stage0), "Take app.bin")):
            scope = FakeScope(REPLY_512K + "0")
            self.assertIn(why, self.send(scope, img))
            self.assertEqual(scope.begun, 0)

    def test_the_first_1mb_build_takes_app_bin(self):  # PR #11's layout, this repository's until 2026-12-31
        first = oscupdate.parse_layout(PR11_REPLY)
        self.assertEqual(first, oscupdate.LAYOUT_1M_FIRST)
        img = app_bin(9000)
        self.assertIsNone(oscupdate.check_image(img, first))
        self.assertEqual(oscupdate.to_send(img, first), img[2048:])
        for bad in (linked(0x0800D800), app_bin()[2048:]):  # without the lead page: refused, as on any 1 MB board
            scope = FakeScope(PR11_REPLY)
            self.assertIn("1 MB MCU", self.send(scope, bad))
            self.assertEqual(scope.begun, 0)

    def test_sizes(self):
        for layout, n in ((oscupdate.LAYOUT_512K, 0x5F800), (oscupdate.LAYOUT_1M, 0x5F800)):  # the same most for the file
            self.assertIsNone(oscupdate.check_image(app_bin(n - 2048), layout))
            self.assertIn("takes 8 to", oscupdate.check_image(app_bin(n - 2046), layout))

    def test_ble_strips_too(self):
        img = app_bin(9000)
        for reply, want in ((REPLY_512K, img), (REPLY_1M, img[2048:])):
            loader, said = FakeWindowLoader(len(want)), {}

            class Ble(FakeScope):
                def query(self, cmd):
                    if cmd == ":LOADer:WINdow?":
                        return "8192,171"
                    if cmd.startswith(":LOADer:BEGin "):
                        said["begin"] = cmd.split(" ")[1].split(";")[0]
                        return '0,"No error"'
                    return super().query(cmd)

                def burst(self, lines):
                    for line in lines:
                        said["reply"] = loader.handle(line)

                def reply(self, ms):
                    return said["reply"].encode()

                def query_raw(self, cmd, timeout_ms=0):
                    return b"OK\n"

            scope = Ble(reply + "0")
            with mock.patch.object(oscupdate.hds25s, "HDS25S", lambda **k: scope), mock.patch("builtins.print"), \
                    mock.patch.object(oscupdate.time, "sleep", lambda s: None):
                oscupdate.update_ble(img, "x")
            self.assertEqual(bytes(loader.data), want)
            self.assertEqual(said["begin"], f"{len(want)},{zlib.crc32(want):08X}")


class WindowLimit(unittest.TestCase):
    """The loader's own limit is 8192 bytes: 4 pages, 3.2 s of flash work at worst, past the 2 s the bridge stays awake (H3)."""

    def test_clamped_to_what_the_bridge_waits_for(self):
        self.assertEqual(oscupdate.WINDOW_MAX, 4096)
        self.assertEqual(oscupdate.effective_window(8192, 8192), 4096)
        self.assertEqual(oscupdate.effective_window(1 << 20, 8192), 4096)

    def test_smaller_requests_and_loaders_win(self):
        self.assertEqual(oscupdate.effective_window(2048, 8192), 2048)
        self.assertEqual(oscupdate.effective_window(4096, 2048), 2048)
        self.assertEqual(oscupdate.effective_window(3000, 8192), 2048)  # whole pages
        self.assertEqual(oscupdate.effective_window(10, 8192), 2048)  # at least one
        self.assertEqual(oscupdate.effective_window(oscupdate.WINDOW, 8192), oscupdate.WINDOW)  # the default is untouched


class RunCheck(unittest.TestCase):
    """:LOADer:RUN has no reply: only the identity afterwards says whether the image started (review H2)."""

    LOADER = "OpenScopemeter,HDS25S,SER,loader V10 slot A"
    MAIN = "OpenScopemeter,HDS25S,SER,0.6"

    @staticmethod
    def clock():
        t = [0.0]

        def sleep(s):
            t[0] += s
        return (lambda: t[0]), sleep

    def test_image_started(self):
        replies = iter([oscupdate.hds25s.HDS25SError("no reply"), self.LOADER, self.MAIN])

        def get():
            r = next(replies)
            if isinstance(r, Exception):
                raise r
            return r
        clock, sleep = self.clock()
        self.assertEqual(oscupdate.wait_running(get, 15.0, sleep, clock), self.MAIN)

    def test_image_started_as_freehds(self):  # main image and loader on 1209:0002, never OpenOSC's 0483:572A
        main = "FreeHDS,HDS25S,SER,0.19.0"
        replies = iter(["FreeHDS,HDS25S,SER,loader V25 slot A", main])
        clock, sleep = self.clock()
        self.assertEqual(oscupdate.wait_running(lambda: next(replies), 15.0, sleep, clock), main)
        self.assertIn((0x1209, 0x0002), oscupdate.hds25s.OPEN_IDS)  # connect() finds the started image there
        self.assertNotIn((0x0483, 0x572A), oscupdate.hds25s.OPEN_IDS)
        self.assertFalse(oscupdate.hds25s.is_open_idn("OpenOSC,DS1052,SER,0.23.7+FreeHDS.0.19.0"))

    def test_loader_still_answering_fails(self):
        clock, sleep = self.clock()
        with self.assertRaises(SystemExit) as e:
            oscupdate.wait_running(lambda: self.LOADER, 5.0, sleep, clock)
        self.assertIn("did not start", str(e.exception))
        self.assertIn("loader V10", str(e.exception))

    def test_usb_errors_while_it_comes_back(self):
        """pyusb's own errors from a device caught leaving or arriving are no end, a lasting one is raised."""
        clock, sleep = self.clock()
        tries = iter([OSError(5, "Input/Output Error"), oscupdate.hds25s.HDS25SError("not found"), "scope"])

        def opened():
            r = next(tries)
            if isinstance(r, Exception):
                raise r
            return r
        fake = mock.Mock(time=clock, sleep=sleep)
        with mock.patch.object(oscupdate.hds25s, "HDS25S", opened), mock.patch.object(oscupdate, "time", fake):
            self.assertEqual(oscupdate.connect(), "scope")
        with mock.patch.object(oscupdate.hds25s, "HDS25S", mock.Mock(side_effect=OSError(13, "Access denied"))), \
                mock.patch.object(oscupdate, "time", fake), self.assertRaisesRegex(OSError, "Access denied"):
            oscupdate.connect()
        replies = iter([OSError(19, "No such device"), self.MAIN])

        def get():
            r = next(replies)
            if isinstance(r, Exception):
                raise r
            return r
        self.assertEqual(oscupdate.wait_running(get, 15.0, sleep, clock), self.MAIN)

    def test_no_answer_fails(self):
        def get():
            raise TimeoutError("none")
        clock, sleep = self.clock()
        with self.assertRaises(SystemExit) as e:
            oscupdate.wait_running(get, 3.0, sleep, clock)
        self.assertIn("no answer", str(e.exception))


class OnlyFreeHds(unittest.TestCase):
    """As update.ts isFreeHds: stock or OpenOSC gets *IDN? and nothing else, over either link and for every job."""

    def test_others_get_nothing(self):
        img = b"OSGW" + bytes(60)
        for idn in ("OWON,HDS25S,123,V8.8.0", "OpenOSC,2C53T,1,2", "XFreeHDS,HDS25S,1,2"):
            s = mock.Mock(**{"idn.return_value": idn})
            for job in (oscupdate.into_loader, lambda: oscupdate.into_loader_ble(s), lambda: oscupdate.store_fpga(s, img),
                        lambda: oscupdate.fpga_stock(s)):
                with mock.patch.object(oscupdate, "connect", lambda *a: s), mock.patch.object(oscupdate, "fpga_package", lambda d: (d, 1, 1)), \
                        mock.patch.object(oscupdate.time, "sleep"), self.assertRaisesRegex(SystemExit, "not a FreeHDS scope"):
                    job()
            self.assertFalse(s.write.called or s.query.called or s.burst.called)
        for idn in ("FreeHDS,HDS25S,1,0.26.0", "OpenHDS,HDS25S,1,0.9", "OpenScopemeter,HDS25S,1,0.6", "OpenOSC,HDS25S,1,loader V24 slot A"):
            oscupdate.only_freehds(idn)

    def test_a_stale_reply_is_no_identity(self):
        with mock.patch.object(oscupdate.time, "sleep"):
            s = mock.Mock(**{"idn.side_effect": ['0,"No error"', "50000,FD0A36C7,8D942482,1", "FreeHDS,HDS25S,1,0.26.0"]})
            self.assertEqual(oscupdate.idn_retry(s), "FreeHDS,HDS25S,1,0.26.0")
            self.assertEqual(oscupdate.idn_retry(mock.Mock(**{"idn.return_value": "OWON,X"})), "OWON,X")  # stays: refused by name

    def test_says_the_firmware_went(self):
        said = io.StringIO()
        with mock.patch.object(sys, "argv", ["oscupdate.py", "app.bin", "x.fpga"]), mock.patch.object(oscupdate, "sort_files", lambda p: p), \
                mock.patch.object(oscupdate, "update", side_effect=[None, SystemExit("kept")]), contextlib.redirect_stdout(said), \
                self.assertRaisesRegex(SystemExit, "kept"):
            oscupdate.main()
        self.assertIn("firmware is updated", said.getvalue())


class Pair(unittest.TestCase):
    """Firmware and FPGA image in one command: the firmware first, nothing at all when they don't belong together."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        d = Path(self.dir.name)
        self.app, self.old, self.fpga, self.bad = d / "app.bin", d / "old.bin", d / "fpga.bin", d / "fpga2.bin"
        self.app.write_bytes(bytes(100) + b"FPGA-MAP:1\0" + bytes(9))
        self.old.write_bytes(bytes(100))
        for path, version in ((self.fpga, 1), (self.bad, 2)):
            img = bytes(range(256))
            w = [int.from_bytes(b"OSGW", "little"), 1, len(img), zlib.crc32(img), 7, version]
            head = b"".join(v.to_bytes(4, "little") for v in w).ljust(60, b"\0")
            path.write_bytes(head + zlib.crc32(head).to_bytes(4, "little") + img)

    def test_order(self):
        for given in ([self.app, self.fpga], [self.fpga, self.app]):
            self.assertEqual(oscupdate.sort_files(given), [self.app, self.fpga])
            sent = []
            with mock.patch.object(oscupdate, "update", lambda p, *a: sent.append(p)), \
                    mock.patch.object(sys, "argv", ["oscupdate.py", *map(str, given)]):
                self.assertEqual(oscupdate.main(), 0)
            self.assertEqual(sent, [self.app, self.fpga])
        for one in (self.app, self.fpga, self.old):
            self.assertEqual(oscupdate.sort_files([one]), [one])

    def test_stock_goes_alone(self):
        for more in (["--status"], [str(self.app)]):
            with mock.patch.object(sys, "argv", ["oscupdate.py", "--fpga-stock", *more]), mock.patch.object(sys, "stderr"), \
                    mock.patch.object(oscupdate, "connect", side_effect=AssertionError), self.assertRaises(SystemExit):
                oscupdate.main()

    def test_refused(self):
        for given, why in (([self.app, self.bad], "map 2"), ([self.old, self.fpga], "takes no FPGA image"),
                           ([self.app, self.app], "one of each"), ([self.fpga, self.fpga], "one of each"),
                           ([self.app, self.fpga, self.fpga], "one of each")):
            with self.assertRaisesRegex(SystemExit, why):
                oscupdate.sort_files(given)

    def test_firmware_says_its_map(self):  # the text main.c's build carries, from the header itself
        head = (Path(oscupdate.__file__).resolve().parent.parent / "src/gwinstall.h").read_text()
        version = re.search(r"#define GWI_MAP_VERSION (\d+)\b", head)[1]
        self.assertIn('"FPGA-MAP:" GWI_STR(GWI_MAP_VERSION)', head)
        self.assertEqual(oscupdate.firmware_map(f"FPGA-MAP:{version}\0".encode()), int(version))


if __name__ == "__main__":
    unittest.main()
