"""The SWD tools' sessions, run whole against fake_openocd.tcl: the watchdog held before anything halts the core, a failed
read or a probe that stopped the core leaves it running, an unfinished write stays halted with its power held."""
import argparse
import contextlib
import io
import os
import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / "tools/re")]
import backup  # noqa: E402
import mcuflash  # noqa: E402
import meterlink  # noqa: E402
import spiflash  # noqa: E402
from test_backup import good  # noqa: E402
from test_mcuflash import install, install_v1, loader, slot, stage0_page  # noqa: E402

ENTRY = 0x08000144
APP, END = mcuflash.APP_START - mcuflash.FLASH, mcuflash.APP_END - mcuflash.FLASH  # the board's app range in the flash
MODEL = mcuflash.REC_MODEL - mcuflash.FLASH
V12 = mcuflash.BOARD == "HDS242S_V12"
CHIPS = {"HDS25S": {"chip": "0x25040414", "kb": 512}, "HDS242S_V12": {"chip": "0x21040430", "kb": 1024}}
THIS, OTHER = (CHIPS["HDS242S_V12"], CHIPS["HDS25S"]) if V12 else (CHIPS["HDS25S"], CHIPS["HDS242S_V12"])


@unittest.skipUnless(shutil.which("tclsh"), "no tclsh")
class Sessions(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        (self.dir / "bin").mkdir()
        shutil.copy(HERE / "fake_openocd.tcl", self.dir / "bin/openocd")
        (self.dir / "bin/openocd").chmod(0o755)
        self.flash = bytearray(good()["gd32f303-flash-a.bin"])
        struct.pack_into("<I", self.flash, 4, ENTRY | 1)

    def run_tool(self, fn, *args, **fake):
        """fn(*args) on the fake scope; (its result, [(events, state), one for each session], what it printed)."""
        (self.dir / "flash.bin").write_bytes(self.flash)
        log = self.dir / "log"
        log.unlink(missing_ok=True)
        env = {"PATH": f"{self.dir / 'bin'}:{os.environ['PATH']}", "FAKE_FLASH": str(self.dir / "flash.bin"), "FAKE_LOG": str(log)}
        env |= {f"FAKE_{k.upper()}": str(v) for k, v in (THIS | fake).items()}
        said = io.StringIO()
        with mock.patch.dict(os.environ, env), mock.patch.object(mcuflash, "OUT", self.dir / "restore"), \
                mock.patch.object(backup, "ROOT", self.dir), mock.patch.object(spiflash, "OUT", self.dir), \
                mock.patch.object(spiflash, "assemble", lambda bus: self.dir / "x.bin"), contextlib.redirect_stdout(said):
            try:
                r = fn(*args)
            except SystemExit as e:
                r = e.code
        lines = log.read_text().splitlines()
        runs = [(e.split()[1:], dict(zip(s.split()[::2], map(int, s.split()[1::2])))) for e, s in zip(lines[::2], lines[1::2])]
        for events, state in runs:
            self.assertEqual(events[:2], ["hold", "feed"], events)  # before any halt
            self.assertNotIn("UNHELD", events)
            self.assertEqual(state["hold"], 1)
        return r, runs, said.getvalue()

    def args(self, **over):
        return argparse.Namespace(**{"interface": "x", "speed": 500, "out": None, "force": False, "no_precheck": False} | over)

    def image(self, data) -> str:
        (self.dir / "image").write_bytes(data)
        return str(self.dir / "image")

    def read_mcu(self):
        with mock.patch.object(backup.spiflash, "dump", lambda *a: 1):  # the MCU's part alone
            return backup.backup(self.args())

    def test_failed_reads_let_the_core_run(self):
        restore = self.args(image=self.image(self.flash))
        app = self.args(image=self.image(install()))
        same = self.args(image=self.image(bytes(self.flash)))
        page = 0x0806C000
        cases = [(self.read_mcu, (), f) for f in ("dump_image:1", "dump_image:4", "read_memory:5")]
        cases += [(mcuflash.restore_app, (restore,), "dump_image:1"), (mcuflash.restore_app, (same,), "dump_image:1")]
        cases += [(mcuflash.write_app, (app,), "read_memory:5")]
        cases += [(mcuflash.openocd, ("x", mcuflash.selftest_script(page, 500)), "read_memory:5")]
        for fn, a, fail in cases:
            for found in ({}, {"halted": 1}, {"halted": 1, "primask": 1}):
                with self.subTest(fn.__name__, fail=fail, **found):
                    if fn is mcuflash.write_app:
                        self.image(install())
                    _, runs, said = self.run_tool(fn, *a, fail=fail, **found)
                    self.assertIn("injected failure", said + str(_))
                    self.assertEqual(len(runs), 1)
                    self.assertEqual(runs[0][1]["halted"], 0, runs)
                    self.assertFalse({"erase", "write"} & set(runs[0][0]))

    def test_one_garbled_transfer_around_the_reads(self):
        for fail in ("read_memory:1", "read_memory:2", "read_memory:3", "read_memory:4", "read_memory:6", "read_memory:7", "mww:1", "resume:1"):
            for found in ({}, {"halted": 1}):
                with self.subTest(fail, **found):
                    _, runs, _ = self.run_tool(self.read_mcu, fail=fail, **found)
                    self.assertEqual((runs[0][1]["halted"], runs[0][0][-1]), (0, "resume"))

    def test_good_reads_end_running(self):
        for found in ({}, {"halted": 1}):
            r, runs, _ = self.run_tool(self.read_mcu, **found)
            self.assertEqual((r, runs[0][1]["halted"], runs[0][0][-1]), (1, 0, "resume"))  # 1: on to the SPI flashes, left out here
            other = bytearray(self.flash)
            other[APP:END] = b"\0" * (END - APP)
            r, runs, _ = self.run_tool(mcuflash.restore_app, self.args(image=self.image(other)), **found)
            self.assertEqual((r, len(runs), runs[0][1]["halted"]), (1, 1, 0))  # it differs: not written without --force

    @unittest.skipUnless(V12, "stock's program reaches flash bank 1 on the 1 MB board alone")
    def test_restore_needs_this_units_bank_1(self):
        other = bytearray(self.flash)
        other[END] ^= 1  # the first byte this tool never writes
        r, runs, said = self.run_tool(mcuflash.restore_app, self.args(image=self.image(other), force=True))
        self.assertEqual((r, len(runs), runs[0][1]["halted"]), (2, 1, 0), said)
        self.assertFalse({"erase", "write"} & set(runs[0][0]))
        self.assertIn("flash bank 1", said)
        said = io.StringIO()  # and it can't be told to skip the look
        with contextlib.redirect_stdout(said):
            self.assertEqual(mcuflash.restore_app(self.args(image=self.image(self.flash), force=True, no_precheck=True)), 2)
        self.assertIn("no --no-precheck", said.getvalue())

    def test_unfinished_write_stays_halted(self):
        blank = bytearray(self.flash)
        blank[APP:END] = b"\xff" * (END - APP)
        for what, flash, found in (("our session", self.flash, {"pc": hex(ENTRY), "primask": 1}),
                                   ("code in RAM", self.flash, {"pc": "0x20000040"}), ("no app", blank, {})):
            self.flash = flash
            with self.subTest(what):
                for fail in ({}, {"fail": "dump_image:2"}):
                    _, runs, said = self.run_tool(self.read_mcu, halted=1, **found, **fail)
                    self.assertEqual(runs[0][1]["halted"], 1)
                    self.assertNotIn("resume", runs[0][0])
                r, runs, said = self.run_tool(mcuflash.let_go, "x", 500, halted=1, **found)
                self.assertEqual((r, runs[0][1]["halted"]), (False, 1))
                self.assertIn("unfinished write", said)

    def test_resume(self):
        for found in ({}, {"halted": 1}):
            r, runs, _ = self.run_tool(mcuflash.let_go, "x", 500, **found)
            self.assertEqual((r, runs[0][1]["halted"]), (True, 0))
            self.assertEqual("halt" in runs[0][0] or "resume" in runs[0][0], bool(found))  # a running core isn't touched

    def hold(self, app: bytes):
        """The fake scope holds APP (from stage 0's page on) in the app range, the rest of it erased."""
        self.flash[APP:END] = bytes(app).ljust(END - APP, b"\xff")

    def test_stage0_needs_a_slot_it_can_start(self):
        blank = b"\xff" * mcuflash.SLOT_SIZE
        torn = bytearray(slot(loader(0)))
        torn[200] ^= 1
        gone = b"\xff" * mcuflash.STAGE0_SIZE  # stage 0 itself erased: the repair this command is for
        write = ["hold", "halt", "pa1", "reset-halt", "pa1", "erase", "write", "dump", "reset-run"]
        for what, app, names in (("both slots", install(), ("A: valid", "B: valid")),
                                 ("stage 0 erased", gone + install()[len(gone):], ("A: valid", "B: valid")),
                                 ("slot B erased", install(slot_b=blank), ("A: valid", "B: no slot header")),
                                 ("slot A damaged", install(slot_a=bytes(torn)), ("A: damaged image", "B: valid"))):
            self.hold(app)
            for found in ({}, {"halted": 1}, {"halted": 1, "pc": hex(ENTRY), "primask": 1}):
                with self.subTest(what, **found):
                    r, runs, said = self.run_tool(mcuflash.write_stage0, self.args(image=self.image(stage0_page())), **found)
                    self.assertEqual(r, 0, said)
                    want = [e for e in write if not (e == "halt" and found)]
                    self.assertEqual([e for e in runs[0][0] if e != "feed"], want)
                    after = bytearray(self.flash)
                    after[APP:APP + 0x800] = stage0_page().ljust(0x800, b"\xff")
                    self.assertEqual((self.dir / "flash.bin").read_bytes(), after)  # stage 0's page and nothing else
                    self.assertTrue(all(f"loader slot {n}" in said for n in names), said)
        for what, app, reason in (("no slots", install(slot_a=blank, slot_b=blank), f"A at {mcuflash.SLOT_A_BASE:#010x}: no slot header; B at {mcuflash.SLOT_B_BASE:#010x}: no slot header"),
                                  ("layout V1", install_v1(), "no slot header"),
                                  ("slots of other places", install(slot(loader(1)), slot(loader(0))), "vectors not for this slot"),
                                  ("one torn, one erased", install(slot_a=bytes(torn), slot_b=blank), f"A at {mcuflash.SLOT_A_BASE:#010x}: damaged image")):
            self.hold(app)
            for found, state in (({}, "runs"), ({"halted": 1}, "runs"), ({"halted": 1, "pc": hex(ENTRY), "primask": 1}, "halted")):
                with self.subTest(what, **found):
                    r, runs, said = self.run_tool(mcuflash.write_stage0, self.args(image=self.image(stage0_page())), **found)
                    self.assertEqual((r, len(runs)), (2, 1))
                    self.assertFalse({"erase", "write", "reset-halt", "reset-run", "pa1"} & set(runs[0][0]), runs)
                    self.assertEqual(runs[0][1]["halted"], state == "halted")  # as found: it ran, or an unfinished write
                    self.assertEqual((self.dir / "flash.bin").read_bytes(), self.flash)
                    self.assertIn(reason, said)
                    self.assertIn("nothing was written", said)
                    self.assertIn("install.bin with write-app", said)
        self.hold(install())  # a read that fails in the check: nothing written, the core runs on
        r, runs, said = self.run_tool(mcuflash.write_stage0, self.args(image=self.image(stage0_page())), fail="read_memory:11")
        self.assertEqual((r, runs[0][1]["halted"], "erase" in runs[0][0]), (1, 0, False))
        self.assertNotIn("holds another flash layout", said)

    def test_failed_write_stays_halted_with_power(self):
        self.hold(install())  # write_stage0 wants a slot to start
        for fn, data in ((mcuflash.write_app, bytes(install())), (mcuflash.write_stage0, stage0_page())):
            for fail in (("erase:1", "write:3", "dump_image:1") if fn is mcuflash.write_app else ("mwh:2", "dump_image:1")):
                with self.subTest(fn.__name__, fail=fail):
                    r, runs, said = self.run_tool(fn, self.args(image=self.image(data)), fail=fail)
                    self.assertEqual(r, 1)
                    self.assertEqual((runs[0][1]["halted"], runs[0][1]["pa1"]), (1, 1))
                    self.assertFalse({"resume", "reset-run"} & set(runs[0][0]))
                    self.assertIn("halted with its power held", said)

    def test_write_order(self):
        _, runs, _ = self.run_tool(mcuflash.write_app, self.args(image=self.image(bytes(install()))))
        ev = [e for e in runs[0][0] if e != "feed"]
        self.assertEqual(ev[:6], ["hold", "halt", "pa1", "reset-halt", "pa1", "erase"])
        self.assertEqual(ev[-3:], ["write", "dump", "reset-run"])

    def test_other_model_runs_on(self):
        self.flash[MODEL:MODEL + 12] = b"HDS2202S_LS\0"
        r, runs, said = self.run_tool(mcuflash.write_app, self.args(image=self.image(bytes(install()))))
        self.assertEqual((r, runs[0][1]["halted"], runs[0][1]["pa1"]), (2, 0, 0))
        self.assertIn("nothing was written", said)

    def test_the_other_boards_mcu_is_refused(self):
        """The 1 MB board's MCU in an HDS25S session, and the other way round: every tool refuses it before a halt or a write, and a core the probe stopped runs on."""
        self.hold(install())
        image, dump = self.image(bytes(install())), self.dir / "dump"
        dump.write_bytes(self.flash)
        page = self.dir / "page"
        page.write_bytes(stage0_page())
        for what, fn, args in (
                ("write-app", mcuflash.write_app, self.args(image=image)),
                ("write-stage0", mcuflash.write_stage0, self.args(image=str(page))),
                ("restore", mcuflash.restore_app, self.args(image=str(dump), force=True)),
                *([] if V12 else [("restore, no precheck", mcuflash.restore_app, self.args(image=str(dump), force=True, no_precheck=True))]),
                ("SPI flash", lambda a: spiflash.dump(a, spiflash.BUSES["spi1"]), self.args()),
                ("backup", backup.backup, self.args())):
            for found in ({}, {"halted": 1, "pc": "0x08090000"}, {"halted": 1, "pc": hex(ENTRY), "primask": 1}):
                with self.subTest(what, **found):
                    r, runs, said = self.run_tool(fn, args, **OTHER, **found)
                    self.assertEqual((r, len(runs), runs[0][1]["halted"]), (2, 1, 0), said)
                    self.assertFalse({"erase", "write", "dump", "xfer", "reset-halt", "reset-run", "pa1"} & set(runs[0][0]), runs)
                    self.assertEqual((self.dir / "flash.bin").read_bytes(), self.flash)
                    self.assertIn(f"{OTHER['kb']} KB of flash (device ID 0x{OTHER['chip'][-3:]})", said)
                    self.assertIn("nothing was written", said)
        # Either alone is enough; the 1 MB board goes by the ID alone (its size register was never read)
        for odd in ({"chip": OTHER["chip"]},) if V12 else ({"kb": 1024}, {"chip": OTHER["chip"]}):
            self.assertEqual(self.run_tool(mcuflash.write_app, self.args(image=image), **odd)[0], 2)
        with self.subTest("resume starts any chip"):
            self.assertTrue(self.run_tool(mcuflash.let_go, "x", 500, halted=1, **OTHER)[0])

    def test_spi_flash_ends_in_a_reset(self):
        """RAM is overwritten, so a failure resets the core too, PA1 high first."""
        for bus in spiflash.BUSES.values():
            for fail in ("dump_image:1", "dump_image:70", "read_memory:11", "halt:1", None):
                with self.subTest(bus["name"], fail=fail):
                    r, runs, _ = self.run_tool(spiflash.dump, self.args(), bus, **({"fail": fail} if fail else {}))
                    self.assertEqual(r, 1 if fail else 0)
                    self.assertEqual((runs[0][0][-2:], runs[0][1]["halted"], runs[0][1]["pa1"]), (["pa1", "reset-run"], 0, 1))

    def test_meterlink_holds_the_watchdog(self):
        """Its OpenOCD, with the Tcl port: contact right after init, and a core the probe stopped runs again."""
        real = meterlink.subprocess.Popen
        with mock.patch.object(meterlink.socket, "create_connection"):
            def start():
                ocd = meterlink.Ocd("x")
                ocd.proc.wait(timeout=20)
            with mock.patch.object(meterlink.subprocess, "Popen", side_effect=real):
                for found in ({}, {"halted": 1}):
                    _, runs, _ = self.run_tool(start, **found)
                    self.assertEqual(runs[0][1]["halted"], 0)
                    self.assertNotIn("halt", runs[0][0])

    def test_killed_backup_lets_go(self):
        real = mcuflash.subprocess.run
        first = [True]

        def run(cmd, **k):
            if first.pop() if first else False:
                raise mcuflash.subprocess.TimeoutExpired(cmd, 900)
            return real(cmd, **k)
        with mock.patch.object(mcuflash.subprocess, "run", run):
            r, runs, _ = self.run_tool(self.read_mcu, halted=1)
        self.assertIn("runs again", r)
        self.assertEqual(runs[0][1]["halted"], 0)


if __name__ == "__main__":
    unittest.main()
