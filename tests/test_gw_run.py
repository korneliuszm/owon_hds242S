"""gateware/sim/run.py's tool runs, offline with a fake Verilator: a timeout fails and keeps the tool's last lines,
`%` lines among them, with "no end after" naming the bench; a failing --version builds nothing."""
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "gateware" / "sim"))
import run  # noqa: E402

# Answers --version as told by FAKE_VERSION_EXIT, else prints a % line and hangs (a build that never ends)
FAKE = """#!{python}
import os, sys, time
if "--version" in sys.argv:
    print("Verilator 5.055 fake")
    sys.exit(int(os.environ.get("FAKE_VERSION_EXIT", "0")))
print("%Warning-FAKE: a line before the hang", flush=True)
time.sleep(60)
"""


class Timeout(unittest.TestCase):
    def test_run_keeps_the_tail(self):
        with mock.patch.object(run, "TIMEOUT", 1):
            r = run.run([sys.executable, "-c", "print('%Error: here', flush=True); import time; time.sleep(60)"],
                        bench="tb_x")
        self.assertTrue(r.timed_out)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("%Error: here", r.stdout)
        self.assertTrue(r.stdout.endswith(f"{Path(sys.executable).name} on tb_x: no end after 1 s\n"), r.stdout)

    def test_run_ends(self):
        r = run.run([sys.executable, "-c", "print('ok')"])
        self.assertFalse(r.timed_out)
        self.assertEqual((r.returncode, r.stdout), (0, "ok\n"))


class VerilatorBuild(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        d = Path(self.tmp.name)
        (d / "bin").mkdir()
        fake = d / "bin" / "verilator"
        fake.write_text(FAKE.format(python=sys.executable))
        fake.chmod(0o755)
        (d / "build_id.vh").write_text("`define FH_BUILD_ID 32'h00000000\n")
        self.patches = [mock.patch.object(run, "TIMEOUT", 1), mock.patch.object(run, "OUT", d),
                        mock.patch.object(run, "tool", lambda name: str(fake))]
        for p in self.patches:
            p.start()

    def tearDown(self):
        for p in self.patches:
            p.stop()
        self.tmp.cleanup()

    def test_timeout_says_so(self):
        binary, text = run.vl_build("acq", 1)
        self.assertIsNone(binary)
        self.assertIn("%Warning-FAKE", text)
        self.assertIn("verilator on tb_acq: no end after 1 s", text)

    def test_version_checked(self):
        with mock.patch.dict(os.environ, {"FAKE_VERSION_EXIT": "1"}):
            binary, text = run.vl_build("acq", 1)
        self.assertIsNone(binary)
        self.assertIn("--version FAILED", text)


if __name__ == "__main__":
    unittest.main()
