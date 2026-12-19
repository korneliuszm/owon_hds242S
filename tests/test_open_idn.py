"""The open firmware's identities in the host tools (hds25s.is_open_idn, blelog's check). The bridge's own set (its
update self-test, bridge/main/idn.h) is tested in FreeHDS (ctest bridge_idn), where the bridge moved on 2026-12-03."""
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "host"))


class HostIdn(unittest.TestCase):
    def test_all_names(self):
        import hds25s
        for ok in ("OpenScopemeter,HDS25S,SER,0.5", "OpenHDS,HDS25S,SER,0.6", "OpenHDS,HDS25S,SER,0.15.0",
                   "OpenHDS,HDS25S,SER,loader V9 slot A", "FreeHDS,HDS25S,SER,0.16.0",
                   "FreeHDS,HDS25S,SER,loader V17 slot B"):  # X.Y.Z from 0.15.0, X.Y before
            self.assertTrue(hds25s.is_open_idn(ok), ok)
        for bad in ("OWON,HDS25S,1,V8.8.0", "", "error", "OpenHDX,HDS25S,1,2"):
            self.assertFalse(hds25s.is_open_idn(bad), bad)
        self.assertEqual(sorted(hds25s.OPEN_NAMES), ["FreeHDS", "OpenHDS", "OpenScopemeter"])

    def test_not_openosc(self):
        """No OpenOSC form is ours: a genuine unit, nor the main image's brief OpenOSC identity (2026-12-11, reverted)."""
        import hds25s
        for bad in ("OpenOSC,ZT703S,SER,0.22.5", "OpenOSC,DS1052,SER,0.23.7+FreeHDS.0.19.0",
                    "OpenOSC,XDM1041,SER,0.23.7+FreeHDS.0.19.0\r\n"):
            self.assertFalse(hds25s.is_open_idn(bad), bad)
        self.assertEqual(hds25s.OPEN_IDS, [(0x1209, 0x0002)])  # main image and loaders
        self.assertNotIn((0x0483, 0x572A), hds25s.OPEN_IDS)

    def test_blelog_check(self):
        import blelog
        import hds25s

        class Scope:
            def __init__(self, idn):
                self.idn = idn

            def query(self, cmd):
                return self.idn

        self.assertEqual(blelog.check_identity(Scope("OpenHDS,HDS25S,S,1")), "OpenHDS,HDS25S,S,1")
        self.assertEqual(blelog.check_identity(Scope("FreeHDS,HDS25S,S,1")), "FreeHDS,HDS25S,S,1")
        self.assertEqual(blelog.check_identity(Scope("OpenScopemeter,HDS25S,S,1")), "OpenScopemeter,HDS25S,S,1")
        for bad in ("OpenOSC,ZT703S,S,0.22.5", "OpenOSC,DS1052,S,0.23.7+FreeHDS.1"):
            with self.assertRaises(SystemExit):
                blelog.check_identity(Scope(bad))
        with self.assertRaises(SystemExit):
            blelog.check_identity(Scope("OWON,HDS25S,S,V8.8.0"))


if __name__ == "__main__":
    sys.exit(unittest.main())
