"""Offline test: c3update.py takes the hds25s lock before it talks to the bridge (review H5)."""
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
import c3update  # noqa: E402
import hds25s  # noqa: E402


class Lock(unittest.TestCase):
    def test_refuses_beside_a_session_and_takes_the_same_lock(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.object(hds25s, "LOCK_PATH", Path(d) / "hds25s.lock"):
            held = hds25s._lock()  # a session of another tool
            try:
                with self.assertRaises(SystemExit) as e:
                    c3update.take_lock()
                self.assertIn("in use by another process", str(e.exception))
            finally:
                held.close()
            c3update.take_lock().close()  # free again

    def test_main_takes_it_before_any_ble_traffic(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.object(hds25s, "LOCK_PATH", Path(d) / "hds25s.lock"):
            held = hds25s._lock()
            try:
                with mock.patch.object(sys, "argv", ["c3update.py", "--version"]), \
                        mock.patch.object(c3update, "version", side_effect=AssertionError("BLE touched")):
                    with self.assertRaises(SystemExit) as e:
                        c3update.main()
                self.assertIn("in use", str(e.exception))
            finally:
                held.close()


if __name__ == "__main__":
    unittest.main()
