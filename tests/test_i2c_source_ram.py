"""bench/i2c-source/check_ram.py: an image with anything in flash is refused, one in RAM taken."""
import importlib.util
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1] / "bench/i2c-source/check_ram.py"
spec = importlib.util.spec_from_file_location("check_ram", TOOL)
check_ram = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check_ram)
RAM, FLASH = 0x20000000, 0x10000000


def elf(segments, entry=RAM + 1, sections=()):
    """segments: (run at, load at, bytes in the file, bytes in memory); sections: (type, flags, at, size)"""
    ph = b"".join(struct.pack("<IIIIIIII", 1, 0, v, p, f, m, 7, 4) for v, p, f, m in segments)
    sh = b"".join(struct.pack("<IIIIIIIIII", 0, t, fl, at, 0, size, 0, 0, 4, 0) for t, fl, at, size in sections)
    head = b"\x7fELF\x01\x01\x01" + bytes(9)
    head += struct.pack("<HHIIIIIHHHHHH", 2, 40, 1, entry, 52, 52 + len(ph), 0, 52, 32, len(segments), 40, len(sections), 0)
    return head + ph + sh


class Ram(unittest.TestCase):
    def test_good(self):
        good = elf([(RAM, RAM, 100, 200), (0x20041000, 0x20041000, 0, 0x800)], sections=[(1, 2, RAM, 100), (1, 0, 0, 50)])
        self.assertEqual(check_ram.wrong(good), [])

    def test_bad(self):
        ok = (RAM, RAM, 100, 200)
        for name, data in {
            "loaded in flash": elf([(RAM, FLASH, 100, 100)]),
            "run in flash": elf([ok, (FLASH + 0x100, RAM, 4, 4)]),
            "the last byte in flash": elf([ok, (0x14FFFFFF, 0x14FFFFFF, 1, 1)]),
            "reaching into flash": elf([ok, (FLASH - 4, FLASH - 4, 8, 8)]),
            "a section in flash": elf([ok], sections=[(1, 2, FLASH, 4)]),
            "past RAM": elf([(0x20041FFF, 0x20041FFF, 2, 2)]),
            "entry in flash": elf([ok], entry=FLASH + 1),
            "nothing": elf([]),
            "no ELF": b"UF2\n" * 20,
        }.items():
            with self.subTest(name):
                self.assertTrue(check_ram.wrong(data))

    def test_exit(self):
        with tempfile.TemporaryDirectory() as d:
            for data, code in ((elf([(RAM, RAM, 9, 9)]), 0), (elf([(FLASH, FLASH, 9, 9)]), 1)):
                (Path(d) / "x.elf").write_bytes(data)
                got = subprocess.run([sys.executable, TOOL, Path(d) / "x.elf"], capture_output=True, text=True, timeout=20)
                self.assertEqual(got.returncode, code, got.stderr)


if __name__ == "__main__":
    unittest.main()
