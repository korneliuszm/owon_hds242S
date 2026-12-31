"""The SWD tools' sessions, run whole against fake_openocd.tcl: the watchdog held before anything halts the core, a failed
read or a probe that stopped the core leaves it running, an unfinished write stays halted with its power held."""
import argparse
import contextlib
import hashlib
import io
import os
import shutil
import struct
import subprocess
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
SPI_WORDS = (0x4D184C17, 0xA060F8DF, 0x2BAAF64A, 0x2E10F04F)  # spi_xfer.S as it starts
B512K, B1M = mcuflash.BOARDS
CHIPS = {B512K: {"chip": "0x25040414", "kb": 512}, B1M: {"chip": "0x21040430", "kb": 1024}}


@unittest.skipUnless(shutil.which("tclsh"), "no tclsh")
class Sessions(unittest.TestCase):
    """On the 512 KB board; Sessions1M runs all of it on the other."""
    board, other = B512K, B1M

    def install(self, *a, **k):
        return install(*a, board=self.board, **k)

    def stage0_page(self):
        return stage0_page(board=self.board)

    def setUp(self):
        self.app, self.end = self.board.stage0_base - mcuflash.FLASH, self.board.restore_end - mcuflash.FLASH
        self.model = self.board.rec_model - mcuflash.FLASH
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.dir = Path(d.name)
        (self.dir / "bin").mkdir()
        shutil.copy(HERE / "fake_openocd.tcl", self.dir / "bin/openocd")
        (self.dir / "bin/openocd").chmod(0o755)
        self.flash = bytearray(good(self.board)["gd32f303-flash-a.bin"])
        struct.pack_into("<I", self.flash, 4, ENTRY | 1)
        (self.dir / "x.bin").write_bytes(struct.pack("<4I", *SPI_WORDS))

    def run_tool(self, fn, *args, **fake):
        """fn(*args) on the fake scope; (its result, [(events, state), one for each session], what it printed)."""
        (self.dir / "flash.bin").write_bytes(self.flash)
        log = self.dir / "log"
        log.unlink(missing_ok=True)
        env = {"PATH": f"{self.dir / 'bin'}:{os.environ['PATH']}", "FAKE_FLASH": str(self.dir / "flash.bin"), "FAKE_LOG": str(log)}
        env |= {f"FAKE_{k.upper()}": str(v) for k, v in (CHIPS[self.board] | fake).items()}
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
        """With a backup of the scope as it is now: write-app wants one."""
        (self.dir / "backup.bin").write_bytes(self.flash)
        return argparse.Namespace(**{"interface": "x", "speed": 500, "out": None, "force": False, "no_precheck": False,
                                     "backup": str(self.dir / "backup.bin"), "no_backup": False} | over)

    def image(self, data) -> str:
        (self.dir / "image").write_bytes(data)
        return str(self.dir / "image")

    def read_mcu(self):
        with mock.patch.object(backup.spiflash, "dump", lambda *a: 1):  # the MCU's part alone
            return backup.backup(self.args())

    def test_failed_reads_let_the_core_run(self):
        restore = self.args(image=self.image(self.flash))
        app = self.args(image=self.image(self.install()))
        same = self.args(image=self.image(bytes(self.flash)))
        page = 0x0806C000
        cases = [(self.read_mcu, (), f) for f in ("dump_image:1", "dump_image:4", "read_memory:6")]
        cases += [(mcuflash.restore_app, (restore,), "dump_image:1"), (mcuflash.restore_app, (same,), "dump_image:1")]
        cases += [(mcuflash.write_app, (app,), "read_memory:6")]
        cases += [(mcuflash.openocd, ("x", mcuflash.selftest_script(page, 500)), "read_memory:6")]
        for fn, a, fail in cases:
            for found in ({}, {"halted": 1}, {"halted": 1, "primask": 1}):
                with self.subTest(fn.__name__, fail=fail, **found):
                    if fn is mcuflash.write_app:
                        self.image(self.install())
                    _, runs, said = self.run_tool(fn, *a, fail=fail, **found)
                    self.assertIn("injected failure", said + str(_))
                    self.assertEqual(len(runs), 1)
                    self.assertEqual(runs[0][1]["halted"], 0, runs)
                    self.assertFalse({"erase", "write"} & set(runs[0][0]))

    def test_one_garbled_transfer_around_the_reads(self):
        for fail in ("read_memory:1", "read_memory:2", "read_memory:3", "read_memory:4", "read_memory:5", "read_memory:7", "read_memory:8", "mww:1", "resume:1"):
            for found in ({}, {"halted": 1}):
                with self.subTest(fail, **found):
                    _, runs, _ = self.run_tool(self.read_mcu, fail=fail, **found)
                    self.assertEqual((runs[0][1]["halted"], runs[0][0][-1]), (0, "resume"))

    def test_good_reads_end_running(self):
        for found in ({}, {"halted": 1}):
            r, runs, _ = self.run_tool(self.read_mcu, **found)
            self.assertEqual((r, runs[0][1]["halted"], runs[0][0][-1]), (1, 0, "resume"))  # 1: on to the SPI flashes, left out here
            other = bytearray(self.flash)
            other[self.app:self.end] = b"\0" * (self.end - self.app)
            r, runs, _ = self.run_tool(mcuflash.restore_app, self.args(image=self.image(other)), **found)
            self.assertEqual((r, len(runs), runs[0][1]["halted"]), (1, 1, 0))  # it differs: not written without --force

    def test_restore_needs_this_units_bank_1(self):
        if self.board is not B1M:
            self.skipTest("stock's program reaches flash bank 1 on the 1 MB board alone")
        other = bytearray(self.flash)
        other[self.end] ^= 1  # the first byte this tool never writes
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
        blank[self.app:self.end] = b"\xff" * (self.end - self.app)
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
        self.flash[self.app:self.end] = bytes(app).ljust(self.end - self.app, b"\xff")

    def test_stage0_needs_a_slot_it_can_start(self):
        blank = b"\xff" * mcuflash.SLOT_SIZE
        torn = bytearray(slot(loader(0)))
        torn[200] ^= 1
        gone = b"\xff" * mcuflash.STAGE0_SIZE  # stage 0 itself erased: the repair this command is for
        write = ["hold", "halt", "pa1", "reset-halt", "pa1", "erase", "write", "dump", "reset-run"]
        for what, app, names in (("both slots", self.install(), ("A: valid", "B: valid")),
                                 ("stage 0 erased", gone + self.install()[len(gone):], ("A: valid", "B: valid")),
                                 ("slot B erased", self.install(slot_b=blank), ("A: valid", "B: no slot header")),
                                 ("slot A damaged", self.install(slot_a=bytes(torn)), ("A: damaged image", "B: valid"))):
            self.hold(app)
            for found in ({}, {"halted": 1}, {"halted": 1, "pc": hex(ENTRY), "primask": 1}):
                with self.subTest(what, **found):
                    r, runs, said = self.run_tool(mcuflash.write_stage0, self.args(image=self.image(self.stage0_page())), **found)
                    self.assertEqual(r, 0, said)
                    want = [e for e in write if not (e == "halt" and found)]
                    self.assertEqual([e for e in runs[0][0] if e != "feed"], want)
                    after = bytearray(self.flash)
                    after[self.app:self.app + 0x800] = self.stage0_page().ljust(0x800, b"\xff")
                    self.assertEqual((self.dir / "flash.bin").read_bytes(), after)  # stage 0's page and nothing else
                    self.assertTrue(all(f"loader slot {n}" in said for n in names), said)
        for what, app, reason in (("no slots", self.install(slot_a=blank, slot_b=blank), f"A at {mcuflash.SLOT_A_BASE:#010x}: no slot header; B at {mcuflash.SLOT_B_BASE:#010x}: no slot header"),
                                  *([("layout V1", install_v1(), "no slot header")] if self.board is B512K else []),
                                  ("slots of other places", self.install(slot(loader(1)), slot(loader(0))), "vectors not for this slot"),
                                  ("one torn, one erased", self.install(slot_a=bytes(torn), slot_b=blank), f"A at {mcuflash.SLOT_A_BASE:#010x}: damaged image")):
            self.hold(app)
            for found, state in (({}, "runs"), ({"halted": 1}, "runs"), ({"halted": 1, "pc": hex(ENTRY), "primask": 1}, "halted")):
                with self.subTest(what, **found):
                    r, runs, said = self.run_tool(mcuflash.write_stage0, self.args(image=self.image(self.stage0_page())), **found)
                    self.assertEqual((r, len(runs)), (2, 1))
                    self.assertFalse({"erase", "write", "reset-halt", "reset-run", "pa1"} & set(runs[0][0]), runs)
                    self.assertEqual(runs[0][1]["halted"], state == "halted")  # as found: it ran, or an unfinished write
                    self.assertEqual((self.dir / "flash.bin").read_bytes(), self.flash)
                    self.assertIn(reason, said)
                    self.assertIn("nothing was written", said)
                    self.assertIn("with write-app", said)
        self.hold(self.install())  # a read that fails in the check: nothing written, the core runs on
        r, runs, said = self.run_tool(mcuflash.write_stage0, self.args(image=self.image(self.stage0_page())), fail="read_memory:12")
        self.assertEqual((r, runs[0][1]["halted"], "erase" in runs[0][0]), (1, 0, False))
        self.assertNotIn("holds another flash layout", said)

    def test_failed_write_stays_halted_with_power(self):
        self.hold(self.install())  # write_stage0 wants a slot to start
        for fn, data in ((mcuflash.write_app, bytes(self.install())), (mcuflash.write_stage0, self.stage0_page())):
            for fail in (("erase:1", "write:3", "dump_image:1") if fn is mcuflash.write_app else ("mwh:2", "dump_image:1")):
                with self.subTest(fn.__name__, fail=fail):
                    r, runs, said = self.run_tool(fn, self.args(image=self.image(data)), fail=fail)
                    self.assertEqual(r, 1)
                    self.assertEqual((runs[0][1]["halted"], runs[0][1]["pa1"]), (1, 1))
                    self.assertFalse({"resume", "reset-run"} & set(runs[0][0]))
                    self.assertIn("halted with its power held", said)

    def test_write_order(self):
        _, runs, _ = self.run_tool(mcuflash.write_app, self.args(image=self.image(bytes(self.install()))))
        ev = [e for e in runs[0][0] if e != "feed"]
        self.assertEqual(ev[:6], ["hold", "halt", "pa1", "reset-halt", "pa1", "erase"])
        self.assertEqual(ev[-3:], ["write", "dump", "reset-run"])

    def test_other_model_runs_on(self):
        self.flash[self.model:self.model + 12] = b"HDS2202S_LS\0"
        r, runs, said = self.run_tool(mcuflash.write_app, self.args(image=self.image(bytes(self.install()))))
        self.assertEqual((r, runs[0][1]["halted"], runs[0][1]["pa1"]), (2, 0, 0))
        self.assertIn("nothing was written", said)

    def refuse(self, chip: dict, starts_with_unfinished: bool, flash: bytes | None = None):
        """Every tool with a file for this board refuses CHIP before a halt or a write. A core the probe stopped runs on,
        but for an unfinished write on a board we know."""
        self.hold(self.install())
        image, dump, page = self.image(bytes(self.install())), self.dir / "dump", self.dir / "page"
        dump.write_bytes(self.flash)
        page.write_bytes(self.stage0_page())
        if flash is not None:
            self.flash = bytearray(flash)
            struct.pack_into("<I", self.flash, 4, ENTRY | 1)
        kb, dev = chip["kb"], chip["chip"][-3:]
        for what, fn, args in (
                ("write-app", mcuflash.write_app, self.args(image=image)),
                ("write-stage0", mcuflash.write_stage0, self.args(image=str(page))),
                ("restore", mcuflash.restore_app, self.args(image=str(dump), force=True)),
                *([("restore, no precheck", mcuflash.restore_app, self.args(image=str(dump), force=True, no_precheck=True))]
                  if self.board is B512K else []),
                *([] if flash is not None else [
                    ("SPI flash", lambda a: spiflash.dump(a, spiflash.BUSES["spi1"]), self.args()),
                    ("backup", backup.backup, self.args())])):  # they take either board
            for found, runs_on in (({}, True), ({"halted": 1, "pc": "0x08020000"}, True),
                                   ({"halted": 1, "pc": hex(ENTRY), "primask": 1}, starts_with_unfinished)):
                with self.subTest(what, **chip, **found):
                    r, runs, said = self.run_tool(fn, args, **chip, **found)
                    self.assertEqual((r, len(runs), runs[0][1]["halted"]), (2, 1, int(not runs_on)), said)
                    self.assertFalse({"erase", "write", "dump", "xfer", "reset-halt", "reset-run", "pa1"} & set(runs[0][0]), runs)
                    self.assertEqual((self.dir / "flash.bin").read_bytes(), self.flash)
                    self.assertIn(f"{kb} KB of flash (device ID 0x{dev})", said)
                    self.assertIn("nothing was written", said)

    def test_the_other_boards_mcu_is_refused(self):
        self.refuse(CHIPS[self.other], False, good(self.other)["gd32f303-flash-a.bin"])

    def test_an_unknown_mcu_is_refused(self):
        for chip in ({"chip": "0x25040414", "kb": 1024}, {"chip": "0x25040414", "kb": 256}, {"chip": "0x21040430", "kb": 512},
                     {"chip": "0x21040430", "kb": 0}, {"chip": "0x21040430", "kb": 65535}, {"chip": "0x25040414", "kb": 0}, {"chip": "0x20036410", "kb": 128}):
            self.refuse(chip, True)
        self.assertTrue(self.run_tool(mcuflash.let_go, "x", 500, halted=1, chip="0x20036410", kb=128)[0])  # resume starts any

    def test_a_read_protected_mcu_is_refused(self):
        """Before a halt or a look at the flash, wherever the core stands; nothing of ours is on it, so it runs on."""
        self.hold(self.install())
        image, page, dump = self.image(bytes(self.install())), self.dir / "page", self.dir / "dump"
        page.write_bytes(self.stage0_page())
        dump.write_bytes(self.flash)
        for fn, args in ((backup.backup, self.args()), (mcuflash.write_app, self.args(image=image)),
                         (mcuflash.write_stage0, self.args(image=str(page))), (mcuflash.restore_app, self.args(image=str(dump), force=True)),
                         (lambda a: spiflash.dump(a, spiflash.BUSES["spi1"]), self.args())):
            for found in ({}, {"halted": 1}, {"halted": 1, "pc": "0xfffffffe"}):
                with self.subTest(str(fn), **found):
                    r, runs, said = self.run_tool(fn, args, obstat="0x03fffffe", **found)
                    self.assertEqual((r, len(runs), runs[0][1]["halted"]), (2, 1, 0), said)
                    self.assertFalse({"erase", "write", "dump", "xfer", "reset-halt", "reset-run", "pa1"} & set(runs[0][0]), runs)
                    self.assertEqual((self.dir / "flash.bin").read_bytes(), self.flash)
                    self.assertIn("(FMC_OBSTAT 0x03fffffe)", said)
                    self.assertIn("Don't let any tool unlock it", said)
                    self.assertIn("switch the scope off and on", said)
                    self.assertNotIn("unfinished write;", said)

        self.assertTrue(self.run_tool(mcuflash.let_go, "x", 500, halted=1, obstat="0x03fffffe")[0])  # resume

    def test_one_garbled_protection_read_starts_nothing(self):
        held = {"halted": 1, "pc": hex(ENTRY), "primask": 1}
        for obstat in ("0xffffffff 0x03fffffc", "0x03fffffc 0xffffffff 0x03fffffc"):
            with self.subTest(obstat):
                ran, runs, _ = self.run_tool(mcuflash.let_go, "x", 500, obstat=obstat, **held)
                self.assertEqual((ran, runs[0][1]["halted"]), (False, 1), runs)
                r, runs, said = self.run_tool(self.read_mcu, obstat=obstat, **held)
                self.assertEqual(runs[0][1]["halted"], 1, said)

    def test_an_unfinished_write_without_a_backup(self):
        """As gd32.ts pageBackup: the MCU's part is kept and named, no search takes it, and write-app goes on with it."""
        self.flash[self.app:self.end] = b"\xff" * (self.end - self.app)
        held = {"halted": 1, "pc": hex(ENTRY), "primask": 1}
        r, runs, said = self.run_tool(backup.backup, argparse.Namespace(out=None, interface="x", speed=500), **held)
        self.assertEqual((r, [s["halted"] for _, s in runs]), (1, [1, 1]), said)
        kept = Path(said.split("--backup ")[1].split()[0])
        self.assertEqual(kept.read_bytes(), self.flash)
        self.assertIn(self.board is B1M and "build/install-1mb.bin " or "build/install.bin ", said)
        image = self.image(bytes(self.install()))
        r, runs, said = self.run_tool(mcuflash.write_app, self.args(image=image, backup=None), **held)
        self.assertEqual((r, runs[0][1]["halted"]), (2, 1), said)
        self.assertFalse({"erase", "write"} & set(runs[0][0]), runs)
        self.assertIn("backup.py keeps the MCU's flash alone", said)
        _, runs, said = self.run_tool(mcuflash.write_app, self.args(image=image, backup=str(kept)), **held)
        self.assertIn("write", runs[0][0], said)

    def untouched(self, fn, args, why: str, **found):
        r, runs, said = self.run_tool(fn, args, **found)
        self.assertEqual((r, len(runs)), (2, 1), said)
        self.assertFalse({"erase", "write", "reset-halt", "reset-run", "pa1"} & set(runs[0][0]), runs)
        self.assertEqual(runs[0][1]["halted"], 0)
        self.assertIn(why, said)
        self.assertIn("nothing was written", said)

    def test_restore_needs_this_scopes_bootloader(self):
        """As gd32.ts restore, --force or not."""
        for at in (0x100, self.app - 1):
            other = bytearray(self.flash)
            other[at] ^= 1
            for over in ({}, {"force": True}, *([{"force": True, "no_precheck": True}] if self.board is B512K else [])):
                with self.subTest(at, **over):
                    self.untouched(mcuflash.restore_app, self.args(image=self.image(other), **over), "another bootloader")
        app = bytearray(self.flash)
        app[self.app + 0x900] ^= 1
        r, runs, said = self.run_tool(mcuflash.restore_app, self.args(image=self.image(app), force=True))
        self.assertTrue(len(runs) == 2 and "erase" in runs[1][0], said)

    def test_write_app_needs_a_backup_of_this_scope(self):
        """As gd32.ts programApp. Its record's page tells whose it is, so an older firmware in the backup is fine."""
        image = self.image(bytes(self.install()))
        other, older = bytearray(self.flash), bytearray(self.flash)
        other[self.model + 0x40] ^= 1
        older[self.app + 0x900] ^= 1
        folder = self.dir / "out/backup/unit"
        folder.mkdir(parents=True)
        files = good(self.board) | {"gd32f303-flash-a.bin": bytes(older)}
        for n, d in files.items():
            (folder / n).write_bytes(d)
        lone = self.dir / "lone.bin"
        no = "no complete backup of this scope"
        for what, data in (("another scope's", other), ("half a dump", self.flash[:0x40000]), ("nothing", b"")):
            lone.write_bytes(data)
            with self.subTest(what):
                self.untouched(mcuflash.write_app, self.args(image=image, backup=str(lone)), no)
        self.untouched(mcuflash.write_app, self.args(image=image, backup=None), no)  # no SHA256SUMS yet: not complete
        self.untouched(mcuflash.write_app, self.args(image=image, backup=str(folder)), "SHA256SUMS: missing")
        (folder / backup.SUMS).write_text("".join(f"{hashlib.sha256(d).hexdigest()}  {n}\n" for n, d in files.items()))
        lone.write_bytes(older)
        for over in ({"backup": None}, {"backup": str(folder)}, {"backup": str(lone)}, {"backup": None, "no_backup": True}):
            with self.subTest(**over):
                _, runs, said = self.run_tool(mcuflash.write_app, self.args(image=image, **over))
                self.assertIn("write", runs[0][0], said)
        (folder / "dataflash.bin").write_bytes(b"\x02".ljust(0x800000, b"\xff"))  # damaged since
        self.untouched(mcuflash.write_app, self.args(image=image, backup=None), no)

    def test_spi_flash_needs_a_firmware_to_start(self):
        """As spiflash.ts: its end is a reset. A read cut short is taken up again, the FPGA's bus floating."""
        dump = lambda a: spiflash.dump(a, spiflash.BUSES["spi1"])  # noqa: E731
        ram = " ".join(hex(w) for w in SPI_WORDS)
        ours = {"halted": 1, "pc": "0x20000048", "ram": ram}
        r, runs, said = self.run_tool(dump, self.args(), ctl1="0xB4B34444", **ours)  # its pins, as the cut-short read left them
        self.assertEqual((r, runs[0][0][-1], runs[0][1]["ctl1"]), (0, "reset-run", 0x44444444), said)
        full = self.flash
        blank = bytearray(full)
        blank[self.app:self.end] = b"\xff" * (self.end - self.app)
        for what, flash, found, why in (("no app", blank, {}, "no firmware"), ("no app, halted", blank, {"halted": 1}, "no firmware"),
                                        ("no app, our code", blank, ours, "no firmware"),
                                        ("unfinished write", full, {"halted": 1, "pc": hex(ENTRY), "primask": 1}, "unfinished write"),
                                        ("other code in RAM", full, {"halted": 1, "pc": "0x20000048"}, "unfinished write")):
            with self.subTest(what):
                self.flash = flash
                r, runs, said = self.run_tool(dump, self.args(), **found)
                self.assertEqual((r, runs[0][1]["halted"]), (1, found.get("halted", 0)), said)
                self.assertFalse({"halt", "xfer", "pa1", "reset-run"} & set(runs[0][0]), runs)
                self.assertIn(why, said)

    def test_spi_flash_ends_in_a_reset(self):
        """RAM is overwritten, so a failure resets the core too, PA1 high first."""
        for bus in spiflash.BUSES.values():
            for fail in ("dump_image:1", "dump_image:70", "read_memory:12", "halt:1", None):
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


class Sessions1M(Sessions):
    board, other = B1M, B512K


@unittest.skipUnless(shutil.which("tclsh"), "no tclsh")
class GuardAlone(unittest.TestCase):
    """swd_guard.tcl loaded by itself with the commands docs/hardware/README.md shows: no tool sets anything for it."""

    def session(self, board, body: str, **fake) -> tuple[int, str, str, bytes | None]:
        with tempfile.TemporaryDirectory() as d:
            t = Path(d)
            flash = bytearray(good(board)["gd32f303-flash-a.bin"])
            struct.pack_into("<I", flash, 4, ENTRY | 1)
            (t / "flash.bin").write_bytes(flash)
            env = os.environ | {"FAKE_FLASH": str(t / "flash.bin"), "FAKE_LOG": str(t / "log")}
            env |= {f"FAKE_{k.upper()}": str(v) for k, v in (CHIPS[board] | fake).items()}
            guard = (HERE.parent / "tools/re/swd_guard.tcl").read_text()
            cmds = [guard, "init", "contact", f"reading {{{body.format(t=t)}}}", "let_go", "shutdown"]
            p = subprocess.run(["tclsh", str(HERE / "fake_openocd.tcl"), *(x for c in cmds for x in ("-c", c))], env=env,
                               capture_output=True, text=True, timeout=60)
            got = (t / "dump").read_bytes() if (t / "dump").exists() else None
            return p.returncode, p.stdout + p.stderr, (t / "log").read_text(), got

    def test_the_documented_commands(self):
        script = (HERE.parent / "docs/hardware/README.md").read_text()
        self.assertGreaterEqual(script.count("-f tools/re/swd_guard.tcl -c init -c contact"), 2)
        for board in mcuflash.BOARDS:
            for found in ({}, {"halted": 1}, {"halted": 1, "pc": "0x0800D100"}):
                for body in ("dump_image {t}/dump 0x08000000 0x80000", "rd32 0xE0042000"):
                    with self.subTest(board.name, body=body, **found):
                        rc, said, log, got = self.session(board, body, **found)
                        self.assertEqual(rc, 0, said)
                        self.assertNotIn("can't read", said)
                        self.assertIn("halted 0 hold 1", log)  # it runs again, whatever board it is
                        self.assertEqual(got is not None, "dump" in body)

    def test_a_failed_read_lets_go(self):
        for board in mcuflash.BOARDS:
            rc, said, log, _ = self.session(board, "halt; error broken", halted=1)
            self.assertEqual(rc, 1)
            self.assertIn("broken", said)
            self.assertIn("halted 0 hold 1", log)

    def test_the_boards_ends_are_known_to_it(self):
        """A core found halted in flash bank 1 is stock's on the 1 MB board, and no place at all on the other."""
        self.assertIn("halted 0", self.session(B1M, "rd32 0xE0042000", halted=1, pc="0x08090000")[2])
        self.assertIn("halted 1", self.session(B512K, "rd32 0xE0042000", halted=1, pc="0x08090000")[2])

    def test_an_unfinished_write_stays_halted(self):
        for board in mcuflash.BOARDS:
            self.assertIn("halted 1", self.session(board, "rd32 0xE0042000", halted=1, pc=hex(ENTRY), primask=1)[2])


if __name__ == "__main__":
    unittest.main()
