#!/usr/bin/env python3
"""tools/gen_key_svg.py: the committed docs/keys-*.svg match its data, and every one is well-formed XML."""
import sys
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import gen_key_svg  # noqa: E402


class KeysSvg(unittest.TestCase):
    def test_up_to_date(self):
        for name, svg in gen_key_svg.render_all().items():
            path = gen_key_svg.DOCS / name
            self.assertTrue(path.exists(), f"{name} missing: run tools/gen_key_svg.py")
            self.assertEqual(path.read_text(), svg, f"{name} out of date: run tools/gen_key_svg.py")

    def test_well_formed(self):
        for name, svg in gen_key_svg.render_all().items():
            self.assertEqual(ET.fromstring(svg).tag, "{http://www.w3.org/2000/svg}svg", name)

    def test_known_keys_only(self):
        for name, d in gen_key_svg.DIAGRAMS.items():
            for k in list(d["keys"]) + list(d.get("off", {})):
                self.assertIn(k, gen_key_svg.NAMES, f"{name}: unknown key {k}")


if __name__ == "__main__":
    unittest.main()
