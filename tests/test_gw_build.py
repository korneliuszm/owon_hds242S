"""tools/gw_build.py's place seed sweep, with TD faked: seeds in turn until timing is met, the seed in BUILD and in
build.tcl's place, a failure other than timing ending the sweep, --seed alone. The summary each build writes. td()
itself on a faked TD process: each seed's outcome, and no bitstream left by a failed one, in OUT or the work folder."""
import contextlib
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import gw_build  # noqa: E402


class Sweep(unittest.TestCase):
    def test_order_and_stop(self):
        def attempts(outcomes):
            return lambda seed: (outcomes[seed], -0.1 if outcomes[seed] == "timing" else 0.2)
        tried = gw_build.sweep((0, 1, 2, 3), attempts({0: "timing", 1: "timing", 2: "met", 3: "met"}))
        self.assertEqual([(s, o) for s, o, _ in tried], [(0, "timing"), (1, "timing"), (2, "met")])
        tried = gw_build.sweep((0, 1, 2, 3), attempts({0: "met"}))
        self.assertEqual([s for s, _, _ in tried], [0])
        tried = gw_build.sweep((0, 1, 2, 3), attempts(dict.fromkeys(range(4), "timing")))
        self.assertEqual([s for s, _, _ in tried], [0, 1, 2, 3])
        tried = gw_build.sweep((0, 1, 2, 3), attempts({0: "timing", 1: "failed"}))   # not a placement's fault
        self.assertEqual([(s, o) for s, o, _ in tried], [(0, "timing"), (1, "failed")])

    def test_seed_in_build(self):
        self.assertEqual(gw_build.with_seed(0xABCDEF11, 3), 0xABCDEF17)    # the dirty bit kept
        self.assertEqual(gw_build.with_seed(0xABCDEF10, 0), 0xABCDEF10)    # seed 0: the commit's BUILD as before
        self.assertEqual(gw_build.with_seed(0xABCDEF1E, 1), 0xABCDEF12)

    def test_build_tcl_places_with_the_seed(self):
        tcl = (gw_build.GW / "build.tcl").read_text()
        self.assertLess(tcl.index("set_param place seed $seed"), re.search(r"^place$", tcl, re.M).start())
        self.assertLess(tcl.index("source sources.tcl"), tcl.index("set_param place seed $seed"))


class Main(unittest.TestCase):
    """main() with TD and Yosys faked: what each attempt staged, and what main returns."""

    def run_main(self, outcomes, *args):
        seen = []

        def fake_td(work, host, folder):
            seed = int(re.search(r"^set seed (\d+)$", (work / "sources.tcl").read_text(), re.M)[1])
            ident = int(re.search(r"32'h([0-9A-F]{8})", (work / "rtl/build_id.vh").read_text())[1], 16)
            seen.append((seed, ident))
            slack = 0.15 if outcomes[seed] == "met" else -0.2
            gw_build.LAST.update(luts=11460, slices=4342, registers=10255, eram9k=61, eram32k=16, multipliers=15,
                                 setup_slack_ns=slack, hold_slack_ns=0.08, fmax_mhz=127.4, io_faults=0)
            return outcomes[seed], slack
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(gw_build, "BUILD", Path(tmp)), \
                mock.patch.object(gw_build, "td", fake_td), \
                mock.patch.object(gw_build, "yosys", lambda work, files: True), \
                mock.patch.dict(os.environ, {"FREEHDS_TD_HOST": "localhost", "FREEHDS_TD_DIR": "/nowhere"}), \
                mock.patch.object(sys, "argv", ["gw_build.py", "--commit", "abcdef1", *args]), \
                contextlib.redirect_stdout(io.StringIO()) as out:
            code = gw_build.main()
            self.summary = json.loads((gw_build.OUT / gw_build.SUMMARY).read_text())
        self.assertEqual(gw_build.check_summary(self.summary), [])
        return code, seen, out.getvalue()

    def test_first_seed_that_meets(self):
        code, seen, out = self.run_main({0: "timing", 1: "timing", 2: "met", 3: "met"})
        self.assertFalse(code)
        self.assertEqual(seen, [(0, 0xABCDEF10), (1, 0xABCDEF12), (2, 0xABCDEF14)])
        self.assertIn("timing met with place seed 2", out)
        self.assertIn("--commit abcdef1 --seed 2", out)
        s = self.summary
        self.assertEqual((s["build"], s["commit"], s["seed"], s["outcome"], s["luts"], s["dirty"]),
                         ("ABCDEF14", "abcdef1", 2, "met", 11460, False))
        self.assertEqual([(x["seed"], x["outcome"]) for x in s["tried"]], [(0, "timing"), (1, "timing"), (2, "met")])

    def test_all_fail(self):
        code, seen, out = self.run_main(dict.fromkeys(range(4), "timing"))
        self.assertTrue(code)
        self.assertEqual([s for s, _ in seen], [0, 1, 2, 3])
        self.assertIn("no build met timing", out)
        self.assertEqual((self.summary["seed"], self.summary["outcome"]), (3, "timing"))

    def test_other_failure_stops(self):
        code, seen, _ = self.run_main({0: "failed"})
        self.assertTrue(code)
        self.assertEqual(seen, [(0, 0xABCDEF10)])

    def test_forced_seed(self):
        code, seen, out = self.run_main({5: "met"}, "--seed", "5")
        self.assertFalse(code)
        self.assertEqual(seen, [(5, 0xABCDEF1A)])
        code, seen, _ = self.run_main({5: "timing"}, "--seed", "5")
        self.assertTrue(code)
        self.assertEqual(len(seen), 1)

    def test_only_the_normal_form_is_loadable(self):
        regs = (gw_build.GW / "rtl/fh_regs.vh").read_text()
        own = [int(re.search(rf"^`define {n} \d'd(\d)$", regs[regs.index("`ifndef " + n):], re.M)[1])
               for n in ("FH_HIRES_ORDERS", "FH_I2C")]
        self.assertEqual(tuple(own), gw_build.NORMAL)
        seen = []

        def fake_td(work, host, folder):
            seen.append((re.search(r"^set loadable (\d)$", (work / "sources.tcl").read_text(), re.M)[1],
                         (work / "rtl/fh_regs.vh").read_text().removesuffix(regs)))
            return "failed", None
        bench = dict(gw_build.TOPS, fh_bench_top=dict(gw_build.TOPS["fh_bench_top"], pulls=False))
        for args in ((), ("--orders", "1"), ("--i2c", "1"), ("--orders", "1", "--i2c", "0")):
            with tempfile.TemporaryDirectory() as tmp, mock.patch.object(gw_build, "BUILD", Path(tmp)), \
                    mock.patch.object(gw_build, "TOPS", bench), mock.patch.object(gw_build, "td", fake_td), \
                    mock.patch.object(gw_build, "yosys", lambda work, files: True), \
                    mock.patch.dict(os.environ, {"FREEHDS_TD_HOST": "localhost", "FREEHDS_TD_DIR": "/nowhere"}), \
                    mock.patch.object(sys, "argv", ["gw_build.py", "--commit", "abcdef1", "--top", "fh_bench_top", *args]), \
                    contextlib.redirect_stdout(io.StringIO()):
                gw_build.main()
        orders = "`define FH_HIRES_ORDERS 3'd"
        self.assertEqual(seen, [("1", ""), ("0", orders + "1\n`define FH_I2C 2'd2\n"),
                                ("0", orders + "3\n`define FH_I2C 2'd1\n"), ("0", orders + "1\n`define FH_NO_I2C\n")])

    def test_bus_top_sweeps_too(self):
        with mock.patch.object(gw_build, "TOPS", dict(gw_build.TOPS, fh_bus_top=dict(gw_build.TOPS["fh_bus_top"],
                                                                                    pulls=False))):
            code, seen, _ = self.run_main({0: "timing", 1: "met"}, "--top", "fh_bus_top")
        self.assertFalse(code)
        self.assertEqual([s for s, _ in seen], [0, 1])


class Outcome(unittest.TestCase):
    """td() over a faked TD process (td_run) and its reports, per seed: {seed: (exit code, met, warnings, I/O
    faults)}. Its own classification and bitstream dropping run as they are."""

    FIG = dict(luts=11460, slices=4342, registers=10255, eram9k=61, eram32k=16, multipliers=15, setup_slack_ns=0.1,
               hold_slack_ns=0.08, fmax_mhz=127.4, io_faults=0)

    def run_main(self, results):
        def fake_td_run(work, host, folder):
            seed = int(re.search(r"^set seed (\d+)$", (work / "sources.tcl").read_text(), re.M)[1])
            for name in ("route.area", "route.timing", "check.timing", f"{gw_build.TOP}.bit", f"{gw_build.TOP}.bin"):
                (work / name).write_text(f"seed {seed}" if name == "route.timing" else "x")
            return subprocess.CompletedProcess([], results[seed][0], f"FREEHDS: build finished\nseed {seed}\n", "")

        def fake_report(log):
            _, met, warn, _ = results[int(re.search(r"^seed (\d+)$", log, re.M)[1])]
            gw_build.LAST.update(self.FIG, setup_slack_ns=0.1 if met else -0.2)
            return met, warn, 0.1 if met else -0.2

        def fake_checks(image, pin_text, drive):
            return results[int(re.search(r"^seed (\d+)$", (gw_build.OUT / "td.log").read_text(), re.M)[1])][3]
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(gw_build, "BUILD", Path(tmp)), \
                mock.patch.object(gw_build, "td_run", fake_td_run), \
                mock.patch.object(gw_build, "td_report", fake_report), \
                mock.patch.object(gw_build, "bit_checks", fake_checks), \
                mock.patch.object(gw_build, "image_io", lambda balls, pin_text: []), \
                mock.patch.object(gw_build, "read_image", lambda image: {}), \
                mock.patch.object(gw_build, "yosys", lambda work, files: True), \
                mock.patch.dict(os.environ, {"FREEHDS_TD_HOST": "localhost", "FREEHDS_TD_DIR": "/nowhere"}), \
                mock.patch.object(sys, "argv", ["gw_build.py", "--commit", "abcdef1"]), \
                contextlib.redirect_stdout(io.StringIO()):
            (Path(tmp) / "route-seed7.timing").write_text("an older build's")
            code = gw_build.main()
            self.reports = {f.name: f.read_text() for f in gw_build.OUT.glob("route*.timing")}
            summary = json.loads((gw_build.OUT / gw_build.SUMMARY).read_text())
            left = sorted(str(f.relative_to(tmp)) for f in Path(tmp).rglob(f"{gw_build.TOP}.bi[nt]"))
        self.assertEqual(gw_build.check_summary(summary), [])
        return code, [(x["seed"], x["outcome"]) for x in summary["tried"]], summary["bitstream"], left

    def test_timing_then_met(self):
        code, tried, bit, left = self.run_main({0: (0, False, [], []), 1: (0, True, [], [])})
        self.assertFalse(code)
        self.assertEqual(tried, [(0, "timing"), (1, "met")])
        self.assertTrue(bit)
        self.assertIn("fh_top.bin", left)
        self.assertEqual(self.reports, {"route-seed0.timing": "seed 0", "route.timing": "seed 1"})  # a miss's is kept

    def test_all_timing_leaves_no_bitstream(self):
        code, tried, bit, left = self.run_main(dict.fromkeys(range(4), (0, False, [], [])))
        self.assertTrue(code)
        self.assertEqual(tried, [(s, "timing") for s in range(4)])
        self.assertFalse(bit)
        self.assertEqual(left, [])          # not even the work folder's, which the last seed leaves

    def test_failures(self):
        for res in ((0, False, ["a check"], []),     # timing and a check: not placement's alone
                    (0, True, ["a check"], []),      # met, a check failed
                    (0, True, [], ["A1: pull"]),     # met, a ball read back wrong
                    (1, True, [], [])):              # TD itself failed
            code, tried, bit, left = self.run_main({0: (0, False, [], []), 1: res})
            self.assertTrue(code)
            self.assertEqual(tried, [(0, "timing"), (1, "failed")], res)
            self.assertFalse(bit)
            self.assertEqual(left, [], res)


class Slices(unittest.TestCase):
    """TD's slice count out of its log: the last line, the larger kind, the warning past 90 %."""

    LOG = ("PHY-1001 : 5950 luts, 11543 seqs, 1976 mslices, 1052 lslices, 109 pads, 80 brams, 15 dsps\n"
           "RUN-1001 : {} mslices, {} lslices, 109 pads, 80 brams, 15 dsps\n")

    def test_count(self):
        self.assertEqual(gw_build.slices(self.LOG.format(4383, 4384)), 4384)
        self.assertIsNone(gw_build.slices("nothing"))

    def test_warning(self):
        self.assertNotIn("over", gw_build.slices_line(4410))
        self.assertIn("over 90%", gw_build.slices_line(4411))

    def test_a_build_not_placed(self):
        log = self.LOG.format(5000, 5001) + "PHY-9009 ERROR: Design's mslice number = 5000, exceeds the limit 4900."
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(gw_build, "OUT", Path(tmp)), \
                mock.patch.object(gw_build, "td_run", lambda *a: subprocess.CompletedProcess([], 1, log, "")), \
                mock.patch.dict(gw_build.LAST, clear=True), contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(gw_build.td(Path(tmp) / "work", "localhost", "/nowhere"), ("failed", None))
            self.assertEqual(gw_build.LAST["slices"], 5001)
        self.assertIn("5001 of 4900 slices of a kind (102.1%): over 90%", out.getvalue())


class Summary(unittest.TestCase):
    """The record's form: every key, in order, with its type; the build ID made of commit, seed and dirty bit."""

    def setUp(self):
        self.good = gw_build.summary(
            0xABCDEF11, "abcdef1234567890abcdef1234567890abcdef12", [(0, "timing", -0.2), (1, "met", 0.12)],
            {1: dict(luts=11460, slices=4342, registers=10255, eram9k=61, eram32k=16, multipliers=15,
                     setup_slack_ns=0.12, hold_slack_ns=0.08, fmax_mhz=127.4, io_faults=0)}, False)

    def test_good(self):
        self.assertEqual(gw_build.check_summary(self.good), [])
        self.assertEqual(self.good["build"], "ABCDEF13")
        self.assertEqual(gw_build.check_summary(json.loads(json.dumps(self.good))), [])
        failed = gw_build.summary(0xABCDEF10, "abcdef1", [(0, "failed", None)], {0: {}}, False)
        self.assertEqual(gw_build.check_summary(failed), [])      # TD gave nothing: no figures, still the form
        self.assertIsNone(failed["td"])

    def test_refusals(self):
        def bad(why, **change):
            self.assertIn(why, " ".join(gw_build.check_summary(dict(self.good, **change))))
        bad("luts: None", luts=None)                 # a met build has every figure
        bad("luts: '11460'", luts="11460")
        bad("build ABCDEF15: not commit", build="ABCDEF15")
        bad("commit: 'HEAD'", commit="HEAD")
        bad("outcome: 'ok'", outcome="ok")
        bad("tried:", tried=[])
        bad("tried:", seed=0, build="ABCDEF11")      # the kept seed is the last one tried
        rec = dict(self.good)
        del rec["io_faults"]
        bad_keys = gw_build.check_summary(rec)
        self.assertIn("not ['format'", bad_keys[0])


if __name__ == "__main__":
    unittest.main()
