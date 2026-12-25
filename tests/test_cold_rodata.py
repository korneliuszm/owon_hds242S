"""check_cold_rodata.py on a small linker map: a constant of a file with fast code past the fast flash fails unless listed."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import check_cold_rodata  # noqa: E402

MAP = """Linker script and memory map

 .text.battery_poll
                0x08010000       0x40 CMakeFiles/app.dir/src/battery.c.obj
 .fast.text.12  0x08010040       0x10 CMakeFiles/app.dir/src/settings.c.obj
                0x08038000                        _fast_end = .
 .rodata.str1.1
                0x08039000       0x80 CMakeFiles/app.dir/src/battery.c.obj
 .rodata.kinds  0x08039080       0x1c CMakeFiles/app.dir/src/settings.c.obj
 .rodata.palette
                0x080390a0       0x1c CMakeFiles/app.dir/src/lcd.c.obj
 .text.lcd_draw
                0x08010050       0x40 CMakeFiles/app.dir/src/lcd.c.obj
"""


class ColdRodata(unittest.TestCase):
    def missing(self, extra=""):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "app.map"
            p.write_text(MAP + extra)
            return check_cold_rodata.missing(str(p))

    def test_strings_cold_files_and_listed_pass(self):
        self.assertEqual(self.missing(), [])

    def test_planted_table(self):
        obj = "CMakeFiles/app.dir/src/battery.c.obj\n"
        self.assertEqual(self.missing(f" .rodata.planted.0\n                0x080390c0       0x10 {obj}"), ["battery.c: planted, 16 B"])
        self.assertEqual(self.missing(f" .rodata        0x080390c0       0x10 {obj}"), ["battery.c: (unnamed constants), 16 B"])


if __name__ == "__main__":
    unittest.main()
