"""Run with PYTHONPATH=tools/host python tests/test_autouart_host.py."""
import unittest
import sys
from pathlib import Path
from unittest.mock import Mock
import numpy as np
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "host"))
from autouart import analyze
from hds25s import HDS25S, HDS25SError


class AutoUART(unittest.TestCase):
    def test_fractional_clock(self):
        payload = bytes(range(30, 55))
        bits = [1] * 16
        for byte in payload:
            bits.extend([0, *((byte >> i) & 1 for i in range(8)), 1])
        bits.extend([1] * 16)
        spb = 21.375
        x = np.array(bits)[((np.arange(int(len(bits)*spb)) + .3) / spb).astype(int)]
        x = x * 3.3 + np.random.default_rng(42).normal(0, .025, size=len(x))
        for baud in (9600, 115200, 62500):
            report = analyze(x, baud * spb, deep=baud == 62500)
            best = report["candidates"][0]
            self.assertLess(abs(best["measured"] / baud - 1), .01)
            self.assertEqual(bytes.fromhex(best["preview"]), payload[:12])

    def test_session(self):
        scope = HDS25S.__new__(HDS25S)
        scope.write = Mock()
        scope.query = Mock(side_effect=[
            "IDLE,0,0,", "SCAN,7,0,", "READY,7,1,", "9600,9599,8,NONE,1,NORM,100,0,1",
            "24,24,0,0,0,1,0,0,2e5,0,3.3,1.65", "00FF", "READY,7,1,",
            "READY,7,1,", "READY,7,1,", "IDLE,0,0,"])
        self.assertEqual(scope.uart_scan(), 7)
        self.assertEqual(scope.uart_scan_results()[0]["preview"], b"\x00\xff")
        with self.assertRaises(HDS25SError):
            scope.uart_scan_apply(6, 1)
        scope.uart_scan_apply(7, 1)
        scope.write.assert_called_with("DEC:UART:SCAN:APPL 7,1")


if __name__ == "__main__":
    unittest.main()
