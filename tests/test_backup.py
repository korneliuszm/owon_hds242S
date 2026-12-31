"""tools/re/backup.py offline: what it accepts as a backup, and that it never replaces one."""
import argparse
import contextlib
import io
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/re"))
import backup  # noqa: E402


def good(board=backup.mcuflash.B512K):
    flash = bytearray(b"\xff" * (board.flash_top - backup.FLASH))
    struct.pack_into("<2I", flash, 0, 0x20001000, 0x08000101)
    app, model = board.stage0_base - backup.FLASH, board.rec_model - backup.FLASH
    flash[0xC000:app] = b"\x11" * (app - 0xC000)  # the bootloader reaches up to the app: a page further on the 1 MB board
    struct.pack_into("<2I", flash, app, 0x20002000, 0x08000101 + app)
    flash[model:model + 12] = b"HDS2-25-2S_1"
    flash[model + 12] = 0
    fpga = (b"\xff" * 32 + backup.FPGA_START + b"\x12" * 700000).ljust(0x200000, b"\xff")
    return {"gd32f303-flash-a.bin": bytes(flash), "gd32f303-optbytes.bin": b"\xa5\x5a" + b"\xff" * 14,
            "dataflash.bin": b"\x01".ljust(0x800000, b"\xff"), "fpgaflash.bin": fpga}


class BackupTest(unittest.TestCase):
    def test_faults(self):
        for board in backup.mcuflash.BOARDS:
            self.assertEqual(backup.faults(good(board)), [], board.name)
        fpga = good()["fpgaflash.bin"]
        self.assertEqual(backup.faults({**good(), "fpgaflash.bin": fpga[:0xD0000] + fpga[:0x130000]}), [])  # golden kept
        one = good(backup.mcuflash.B1M)["gd32f303-flash-a.bin"]
        self.assertTrue(backup.faults({**good(), "gd32f303-flash-a.bin": one[:0x80000]}))  # half of a 1 MB flash
        for name, change in (("gd32f303-flash-a.bin", b"\xff" * 0x80000), ("fpgaflash.bin", b"\xff" * 0x200000),
                             ("dataflash.bin", b"\xff" * 0x800000), ("fpgaflash.bin", b"short"),
                             ("fpgaflash.bin", good()["fpgaflash.bin"][:0xD0000].ljust(0x200000, b"\x00"))):
            self.assertTrue(backup.faults({**good(), name: change}), name)

    def run_backup(self, root, files, second=None):
        """backup() with OpenOCD and spiflash.py replaced by files that appear where the script says."""
        reading = root / "out/backup/reading"

        def openocd(args, script):
            self.assertNotIn("program", script)
            self.assertNotIn("erase", script)
            for k, src in (("a", files), ("b", second or files)):
                (reading / f"flash-{k}").write_bytes(src["gd32f303-flash-a.bin"])
                (reading / f"opt-{k}").write_bytes(src["gd32f303-optbytes.bin"])
            return "UID 0x1 0x2 0xabcdef01\n"

        def dump(args, bus):
            name = bus["name"] + ".bin"
            (backup.spiflash.OUT / name).write_bytes(files[name])
            return 0
        args = argparse.Namespace(out=None, interface="x", speed=500)
        with mock.patch.object(backup, "ROOT", root), mock.patch.object(backup, "openocd", openocd), \
                mock.patch.object(backup.spiflash, "dump", dump), contextlib.redirect_stdout(io.StringIO()):
            return backup.backup(args)

    def test_backup(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            out = root / "out/backup/0000000100000002abcdef01"
            self.assertEqual(self.run_backup(root, good()), 0)
            self.assertEqual({p.name for p in out.iterdir()}, {*backup.FILES, backup.SUMS})
            self.assertEqual(self.run_backup(root, good()), 0)  # the same again is no harm
            other = {**good(), "dataflash.bin": b"\x02".ljust(0x800000, b"\xff")}
            with self.assertRaisesRegex(SystemExit, "not replaced"):
                self.run_backup(root, other)
            self.assertEqual((out / "dataflash.bin").read_bytes(), good()["dataflash.bin"])
            with self.assertRaisesRegex(SystemExit, "differ"):
                self.run_backup(root, good(), {**good(), "gd32f303-optbytes.bin": b"\x00" * 16})
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(backup.check(out), 0)
                sums = (out / backup.SUMS).read_bytes()
                for odd in (b"\n" + sums, sums.replace(b"  ", b" *"), b"\xff\xfe" + sums):  # another tool's list: no traceback
                    (out / backup.SUMS).write_bytes(odd)
                    self.assertEqual(backup.problems(out), ["SHA256SUMS: unreadable"])
                (out / backup.SUMS).write_bytes(sums)
                (out / "fpgaflash.bin").write_bytes(b"\xff" * 0x200000)
                self.assertEqual(backup.check(out), 1)


if __name__ == "__main__":
    unittest.main()
