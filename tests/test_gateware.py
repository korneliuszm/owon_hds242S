"""tools/gateware.py against the firmware's own commands (gateware_server.c: gateware_scpi.c on a fake flash chip).

Usage: test_gateware.py <gateware_server>
"""
import argparse
import contextlib
import io
import random
import re
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path
from unittest import mock

sys.path[:0] = [str(Path(__file__).resolve().parents[1] / "tools"), str(Path(__file__).resolve().parents[1] / "tools/host")]
import gateware  # noqa: E402
import hds25s  # noqa: E402
import oscupdate  # noqa: E402

SERVER = sys.argv.pop(1) if len(sys.argv) > 1 else None
gateware.time.sleep = lambda s: None  # nothing to wait for: the fake scope's clock moves with each line
NONE, STOCK, FREEHDS = "0", "1", "2"
REAL_CHECK = gateware.balls_refused
MADE = gateware.ROOT / "out"


def image(n, seed):
    r = random.Random(seed)
    return (b"\xff" * 32 + gateware.START + r.randbytes(n))[:n]


class Link:
    """The server as a USB link; every LOSE-th reply is lost and every DAMAGE-th line of the image arrives wrong."""
    binary = True

    def __init__(self, chip, what, cut=-1, lose=0, damage=0):
        self.p = subprocess.Popen([SERVER, str(chip), what, str(cut)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.asked, self.lose, self.n = False, lose, 0
        self.damage, self.lines = damage, 0

    def write(self, data, timeout_ms, response=True):
        self.asked = b"?" in data
        if b"PUT?" in data:
            self.lines += 1
            if self.damage and self.lines % self.damage == 0:
                data = data[:60] + (b"A" if data[60:61] != b"A" else b"B") + data[61:]
        try:
            self.p.stdin.write(data)
            self.p.stdin.flush()
        except BrokenPipeError:
            pass

    def reply(self, timeout_ms):
        head = self.p.stdout.read(4) if self.asked else b""
        self.asked = False
        if len(head) < 4:
            raise TimeoutError
        data = self.p.stdout.read(struct.unpack("<I", head)[0])
        self.n += 1
        if self.lose and self.n % self.lose == 0:
            raise TimeoutError
        return data

    more = reply

    def drain(self):
        pass

    def close(self):
        try:
            self.p.stdin.close()
        except BrokenPipeError:  # the power was cut
            pass
        self.code = self.p.wait(20)
        self.p.stdout.close()


class ScopeTest(unittest.TestCase):
    def setUp(self):
        gateware.balls_refused = lambda img, path: []  # the images here are random bytes; test_balls has the real check
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        d = Path(self.dir.name)
        self.chip, self.backup, self.ours = d / "chip", d / "fpgaflash.bin", d / "ours.bin"
        self.stock = image(0xB5425, 1).ljust(gateware.SLOT, b"\xff")
        self.backup.write_bytes(self.stock.ljust(gateware.SIZE, b"\xff"))
        self.chip.write_bytes(self.backup.read_bytes())
        self.ours.write_bytes(image(50000, 2))
        self.said = []

    def run_tool(self, cmd, file=None, what=STOCK, **kw):
        a = argparse.Namespace(cmd=cmd, file=str(file) if file else None, backup=str(self.backup))
        links = []

        def connect():
            links.append(Link(self.chip, what, **kw))
            return hds25s.HDS25S(link=links[-1], lock=False)
        try:
            return gateware.command(a, connect, self.said.append)
        finally:
            for link in links:
                if not hasattr(link, "code"):
                    link.close()
                self.assertEqual(link.code, 0)  # no write outside the slots, no command while busy

    def slot(self, base, n=gateware.SLOT):
        return self.chip.read_bytes()[base:base + n]

    def refused(self, text, *a, **kw):
        with self.assertRaisesRegex(hds25s.HDS25SError, text):
            self.run_tool(*a, **kw)


class GatewareTest(ScopeTest):
    def test_the_first_day(self):
        self.refused("prove first", "write", self.ours)
        self.refused("keep first", "prove")
        self.refused("keep first", "test-golden")
        self.run_tool("keep")
        self.assertEqual(self.slot(gateware.GOLDEN), self.stock)
        self.refused("prove first", "write", self.ours)
        self.refused("test-golden and restore first", "prove")
        self.run_tool("restore")                            # not after a test: it shows nothing
        self.refused("test-golden and restore first", "prove")
        self.run_tool("test-golden")
        self.assertEqual(self.slot(0, 4096), b"\xff" * 4096)
        self.refused("test-golden and restore first", "prove")
        self.run_tool("restore", what=NONE)
        self.assertEqual(self.slot(0), self.stock)
        self.refused("prove first", "write", self.ours)
        self.run_tool("prove")
        self.assertEqual(self.slot(0), self.stock)
        self.run_tool("write", self.ours)
        self.assertIn("off and on", self.said[-1])
        self.assertEqual(self.slot(0, 50000), self.ours.read_bytes())
        self.assertEqual(self.slot(50000, gateware.SLOT - 50000).strip(b"\xff"), b"")
        self.run_tool("status", what=FREEHDS)
        self.assertIn("primary slot: not the stock image", self.said)
        self.assertIn("golden slot: stock image, as in the backup", self.said)
        self.run_tool("write", self.ours, what=FREEHDS, lose=23, damage=17)  # replies lost and lines damaged: again
        self.assertEqual(self.slot(0, 50000), self.ours.read_bytes())
        out = Path(self.dir.name) / "read.bin"
        self.run_tool("read", out)
        self.assertEqual(out.read_bytes(), self.chip.read_bytes())
        self.run_tool("restore", what=FREEHDS)
        self.assertEqual(self.chip.read_bytes()[:gateware.SLOT], self.stock)

    def ready(self):
        for cmd in ("keep", "test-golden", "restore", "prove"):
            self.run_tool(cmd)

    def test_sizes(self):
        self.ready()
        for n in (60, 128, 129, 300, 4096, 4097):
            self.ours.write_bytes(image(n, n))
            self.run_tool("write", self.ours, damage=3)
            self.assertEqual(self.slot(0, n), self.ours.read_bytes())

    def test_balls(self):
        gateware.balls_refused = REAL_CHECK
        self.ready()
        before = self.slot(0)
        self.refused("can't be read", "write", self.ours)  # not an image that can be read
        self.assertEqual(self.slot(0), before)
        self.ours.write_bytes(self.stock[:0xB5425])
        self.run_tool("write", self.ours)                   # stock's own may drive what it drives

    @unittest.skipUnless((MADE / "pinmap/pinmap.bin").exists(), "no pinmap.bin: gateware/pinmap/run.py --bitstream")
    def test_balls_of_real_images(self):
        self.assertEqual(REAL_CHECK((MADE / "pinmap/pinmap.bin").read_bytes(), None), [])
        for other in sorted(MADE.glob("fabric/designs/logic/s*/x.bin"))[::10]:
            self.assertTrue(REAL_CHECK(other.read_bytes(), other), other)
        for other in MADE.glob("fabric/designs-tri/s*/x.bin"):   # only an output and the data balls, enabled by others
            self.assertTrue(REAL_CHECK(other.read_bytes(), other), other)

    def test_another_golden(self):
        self.backup.write_bytes(self.stock.ljust(gateware.GOLDEN, b"\xff") + b"\x00".ljust(gateware.SIZE - gateware.GOLDEN, b"\xff"))
        self.refused("something else", "keep")

    def test_power_cut_then_again(self):
        self.ready()
        for cut in (0, 1, 40, 230):
            with self.assertRaises(hds25s.HDS25SError):
                self.run_tool("write", self.ours, cut=cut)
            self.assertEqual(self.slot(gateware.GOLDEN), self.stock)
            self.assertNotEqual(self.slot(0, 4096), self.ours.read_bytes()[:4096])
        self.run_tool("restore", what=NONE)
        self.assertEqual(self.slot(0), self.stock)

    def test_refusals(self):
        self.refused("refused", "reload")                   # stock's gateware can't
        self.refused("refused", "map")
        self.ours.write_bytes(b"\xff" * 40 + b"not a bitstream")
        self.ready()
        self.refused("not a flash image", "write", self.ours)
        self.ours.write_bytes(image(gateware.SLOT + 1, 3))
        self.refused("bytes", "write", self.ours)
        self.backup.write_bytes(image(gateware.SLOT, 4).ljust(gateware.SIZE, b"\xff"))  # another unit's backup
        self.refused("another CRC", "keep")
        self.refused("another CRC", "restore")
        self.refused("another CRC", "write", self.ours.parent / self.stock_file())
        self.assertEqual(self.slot(0), self.stock)
        self.backup.unlink()
        self.refused("no backup", "keep")
        self.assertEqual(self.run_tool("status"), 0)

    def stock_file(self):
        (self.ours.parent / "other.bin").write_bytes(image(gateware.SLOT, 4))
        return "other.bin"


class StoreTest(ScopeTest):
    """gateware.py pack, and oscupdate.py sending the file to the data flash (src/gwstore.c), as over USB and over BLE"""

    def setUp(self):
        super().setUp()
        self.file = Path(self.dir.name) / "fpga.bin"
        a = argparse.Namespace(cmd="pack", file=str(self.ours), out=str(self.file), build="8d942482", map_version=1)
        self.assertEqual(gateware.pack(a, self.said.append), 0)

    def send(self, window, **kw):
        link = Link(self.chip, STOCK, **kw)
        s = hds25s.HDS25S(link=link, lock=False)
        try:
            oscupdate.store_fpga(s, self.file.read_bytes(), window, self.said.append, lambda t: None)
            held = s.query(":SYST:GATE:STOR?")
            self.said.clear()
            oscupdate.store_fpga(s, self.file.read_bytes(), window, self.said.append, lambda t: None)
            self.assertIn("already", self.said[0])
        finally:
            link.close()
        self.assertEqual(link.code, 0)
        img = self.ours.read_bytes()
        self.assertEqual(held, f"{len(img)},{zlib.crc32(img):08X},8D942482,1")

    def test_a_line_at_a_time(self):
        self.send(oscupdate.FPGA_LINE, damage=9)

    def test_windows(self):
        self.send(4096)

    def test_a_lasting_choice_is_kept(self):
        """As fpga.ts sendAll: AUTO? 0 (Restore Stock) means nothing is sent, but for --anyway."""
        link = Link(self.chip, STOCK)
        s = hds25s.HDS25S(link=link, lock=False)
        try:
            s.write(":SYST:GATE:AUTO OFF")
            self.assertEqual(s.query(":SYST:GATE:AUTO?").split(",")[0], "0")
            before = s.query(":SYST:GATE:STOR?")
            with self.assertRaisesRegex(SystemExit, "earlier choice.*--anyway"):
                oscupdate.store_fpga(s, self.file.read_bytes(), 4096, self.said.append, lambda t: None)
            self.assertEqual((s.query(":SYST:GATE:STOR?"), s.query(":SYST:GATE:AUTO?").split(",")[0]), (before, "0"))
            oscupdate.store_fpga(s, self.file.read_bytes(), 4096, self.said.append, lambda t: None, anyway=True)
            self.assertIn("8D942482", s.query(":SYST:GATE:STOR?"))
            s.write(":SYST:GATE:AUTO OFF")
            for anyway in (False, True):  # stored already: sending it again would not end the choice
                with self.assertRaisesRegex(SystemExit, "earlier choice.*Install FreeHDS"):
                    oscupdate.store_fpga(s, self.file.read_bytes(), 4096, self.said.append, lambda t: None, anyway=anyway)
        finally:
            link.close()

    def stock_back(self, **kw):
        link = Link(self.chip, kw.pop("what", STOCK), **kw)
        s = hds25s.HDS25S(link=link, lock=False)
        try:
            oscupdate.fpga_stock(s, self.said.append, lambda t: None)
        finally:
            link.close()
        self.assertEqual(link.code, 0)

    def test_fpga_stock(self):
        """Nothing answers on the FPGA's bus, the screen is dark: stock's image back over the link alone. The server knows
        the owner's stock image by GWI_STOCK_CRC, so the random one here is refused and the tool has to say so"""
        self.chip.write_bytes(self.ours.read_bytes().ljust(gateware.GOLDEN, b"\xff") + self.stock.ljust(
            gateware.SIZE - gateware.GOLDEN, b"\xff"))
        with self.assertRaisesRegex(SystemExit, "No good copy of stock's image"):
            self.stock_back(what=NONE)
        patched = self.forge(self.stock)
        self.chip.write_bytes(self.ours.read_bytes().ljust(gateware.GOLDEN, b"\xff") + patched.ljust(
            gateware.SIZE - gateware.GOLDEN, b"\xff"))
        self.stock_back(what=NONE)
        self.assertIn("Stock's FPGA image is back. Switch the scope off and on", self.said)
        self.assertEqual(self.slot(0), patched)

    @staticmethod
    def forge(slot):
        """The slot with its last four bytes chosen so that its CRC is WANT (GWI_STOCK_CRC)"""
        want = int(re.search(r"GWI_STOCK_CRC 0x(\w{8})U", (gateware.ROOT / "src/gwinstall.h").read_text())[1], 16)
        step = []
        for i in range(256):
            v = i
            for _ in range(8):
                v = v >> 1 ^ (0xEDB88320 if v & 1 else 0)
            step.append(v)
        back = {v >> 24: i for i, v in enumerate(step)}
        reg = want ^ 0xFFFFFFFF
        for _ in range(4):
            i = back[reg >> 24]
            reg = (reg ^ step[i]) << 8 & 0xFFFFFFFF | i
        now = zlib.crc32(slot[:-4]) ^ 0xFFFFFFFF
        out = slot[:-4] + (reg ^ now).to_bytes(4, "little")
        assert zlib.crc32(out) == want
        return out

    def test_check_crc(self):
        with contextlib.redirect_stdout(io.StringIO()) as said:
            self.assertEqual(gateware.main(["check-crc", "--backup", str(self.backup)]), 1)
            self.backup.write_bytes(self.forge(self.stock).ljust(gateware.SIZE, b"\xff"))
            self.assertEqual(gateware.main(["check-crc", "--backup", str(self.backup)]), 0)
        self.assertEqual(said.getvalue(), "no match\nmatch\n")

    def test_damaged_file(self):
        data = bytearray(self.file.read_bytes())
        for at in (10, 61, 5000):
            data[at] ^= 1
            with self.assertRaises(SystemExit):
                oscupdate.fpga_package(bytes(data))
            data[at] ^= 1
        with self.assertRaises(SystemExit):
            oscupdate.fpga_package(bytes(data[:-1]))
        self.assertEqual(oscupdate.fpga_package(bytes(data))[1:], (0x8D942482, 1))

    def test_pack_refuses(self):
        bad = Path(self.dir.name) / "bad.bin"
        bad.write_bytes(b"\x00" * 5000)
        a = argparse.Namespace(cmd="pack", file=str(bad), out=str(self.file), build="0" * 8, map_version=1)
        with self.assertRaisesRegex(hds25s.HDS25SError, "not a flash image"):
            gateware.pack(a)
        bad.write_bytes(b"\xff" * 0x78 + gateware.START + bytes(5000))  # a start the firmware takes, past HEAD
        with self.assertRaisesRegex(hds25s.HDS25SError, "past the first 0x80"):
            gateware.pack(a)
        a.file = str(self.ours)
        rec = self.ours.with_suffix(".json")  # gw_build.py's summary beside the image: its ID decides
        rec.write_text('{"build": "8D942480"}')
        a.build = "8d942482"
        with self.assertRaisesRegex(hds25s.HDS25SError, "says BUILD 8D942480"):
            gateware.pack(a)
        rec.unlink()
        gateware.balls_refused = lambda img, path: ["A1 (out)"]
        with self.assertRaisesRegex(hds25s.HDS25SError, "can drive balls"):
            gateware.pack(a)


class Clock:
    """gateware.py's time: it passes only in sleep() and by what a try costs."""
    def __init__(self):
        self.t, self.strftime = 1000.0, time.strftime

    def monotonic(self):
        return self.t

    def sleep(self, s):
        self.t += s


class ReloadLink(Link):
    """A scope that leaves USB when it takes the reload, as src/main.c does: before it answers ERR?."""
    def __init__(self, scope, chip, what):
        super().__init__(chip, what)
        self.scope, self.gone, self.status, self.kept = scope, False, False, None

    def ask(self, line):
        super().write(line, 0)
        return super().reply(0)

    def write(self, data, timeout_ms, response=True):
        if self.gone:
            raise OSError(5, "Input/Output Error")
        if b"GATE:REL" in data:
            if self.scope.cable:
                raise OSError(5, "Input/Output Error")
            super().write(data, timeout_ms)
            self.kept = self.ask(b":SYST:ERR?\n")
            if self.kept.startswith(b"0"):
                self.gone, self.kept = self.scope.usb, None
                self.silent = not self.scope.usb  # over BLE the link stays, and nothing answers
                self.scope.reloaded(b"GOLD" in data)
            return
        self.status = b":DEB:STAT?" in data
        if not self.status and self.kept is None and not getattr(self, "silent", False):
            super().write(data, timeout_ms)

    def reply(self, timeout_ms):
        if self.gone:
            raise OSError(5, "Input/Output Error")
        if getattr(self, "silent", False):
            raise TimeoutError
        if self.kept is not None:
            kept, self.kept = self.kept, None
            return kept
        if self.status:
            up = int((gateware.time.monotonic() - self.scope.started) * 1000)
            return b"#3160" + struct.pack("<III", 0x4F53434D, 7, up).ljust(160, b"\0") + b"\n"
        return super().reply(timeout_ms)

    def close(self):
        super().close()
        if self.gone:
            raise OSError(19, "No such device")


class ReloadTest(ScopeTest):
    """reload: the disconnect is expected only once the command was taken; what then runs is checked."""
    def setUp(self):
        super().setUp()
        self.clock, self.what = Clock(), FREEHDS
        self.started = self.clock.t - 60
        self.usb, self.cable, self.away, self.restarts, self.runs = True, False, 3.0, True, {True: STOCK, False: FREEHDS}
        self.until = 0.0
        self.links = []
        for patch in (mock.patch.object(gateware, "time", self.clock),
                      mock.patch.object(gateware, "PINMAP", Path(self.dir.name) / "pinmap.bin", create=True)):
            patch.start()
            self.addCleanup(patch.stop)
        chip = bytearray(self.chip.read_bytes())  # golden stock's, ours in the primary slot
        chip[gateware.GOLDEN:gateware.GOLDEN + gateware.SLOT] = self.stock
        chip[:gateware.SLOT] = self.ours.read_bytes().ljust(gateware.SLOT, b"\xff")
        self.chip.write_bytes(chip)

    def reloaded(self, golden):
        self.until = self.clock.t + self.away
        if self.restarts:
            self.started = self.until - 0.5
            self.what = self.runs[golden]

    def connect(self):
        if self.clock.t < self.until:
            raise (OSError(5, "Input/Output Error") if len(self.links) % 2 else hds25s.HDS25SError("HDS25S not found"))
        self.links.append(ReloadLink(self, self.chip, self.what))
        return hds25s.HDS25S(link=self.links[-1], lock=False)

    def reload(self, which=None):
        try:
            r = gateware.command(argparse.Namespace(cmd="reload", file=which, backup="none"), self.connect, self.said.append)
            self.assertTrue(all(hasattr(link, "code") for link in self.links), "a link left open")
            return r
        finally:
            for link in self.links:
                if not hasattr(link, "code"):
                    link.gone = False
                    link.close()

    def fails(self, text, which=None, kind=hds25s.HDS25SError):
        with self.assertRaisesRegex(kind, text):
            self.reload(which)

    def test_golden(self):
        self.assertEqual(self.reload("golden"), 0)
        self.assertIn("gateware running: stock", self.said[-1])

    def test_primary(self):
        self.assertEqual(self.reload(), 0)
        self.assertIn("gateware running: freehds", self.said[-1])

    def test_over_ble_nothing_answers(self):
        self.usb = False
        self.assertEqual(self.reload("golden"), 0)

    def test_another_image_than_asked(self):
        self.runs[True] = FREEHDS
        self.fails("freehds runs, but the golden slot holds stock's image", "golden")
        self.runs[True] = NONE
        self.fails("none runs, but the golden slot holds stock's image", "golden")

    def test_primary_fell_back(self):
        self.runs[False] = STOCK
        self.fails("stock runs, but the primary slot holds another image than stock's: the FPGA fell back on golden")

    def test_primary_is_dark(self):
        self.runs[False] = NONE
        self.fails("none runs, but the primary slot holds another image than stock's")
        gateware.PINMAP.write_bytes(self.ours.read_bytes())  # unless it is the mapping gateware
        self.what, self.started = FREEHDS, self.clock.t - 60
        self.assertEqual(self.reload(), 0)

    def test_primary_holds_stock(self):
        self.chip.write_bytes(self.stock.ljust(gateware.GOLDEN, b"\xff") + self.chip.read_bytes()[gateware.GOLDEN:])
        self.fails("freehds runs, but the primary slot holds stock's image")
        self.runs[False] = STOCK
        self.assertEqual(self.reload(), 0)

    def test_it_does_not_come_back(self):
        self.away = 1e6
        before = self.clock.t
        self.fails("not back after 25 s: .*as it left: .*Input/Output Error", "golden")
        self.assertLess(self.clock.t - before, 30)

    def test_it_did_not_start_over(self):
        self.restarts = False  # a link lost for another reason: the same firmware answers again
        self.fails("did not start over", "golden")

    def test_refused_is_no_disconnect(self):
        self.what = STOCK
        before = self.clock.t
        self.fails("the scope refused", "golden")
        self.assertLess(self.clock.t - before, 1)

    def test_an_error_before_the_command_arrived(self):
        self.cable = True
        self.fails("Input/Output Error", "golden", OSError)


if __name__ == "__main__":
    unittest.main()
