#!/usr/bin/env python3
"""Write the scope's GD32F303 internal flash over SWD, inside the app range only.

  selftest [--page ADDR]: on a blank page, program a pattern, verify, erase, verify blank. Drives the FMC
                          registers directly (no code on the target), so the stock firmware resumes afterwards.
  restore-app IMAGE:      write the app range from a full dump of this unit (512 KB, or 1 MB), verify it, reset.
                          First checks what is there; --force writes even when it differs from IMAGE. A dump whose
                          bootloader isn't this scope's is refused, --force or not.
  write-app BIN:          erase the app range and write FreeHDS's install.bin, or install-1mb.bin on the 1 MB board
                          (stage 0, loader slots A and B, main image, commit record), verify it, reset. Anything else
                          is refused, and so is a unit whose record names another board than the HDS25/242/272's (the
                          100 and 200 MHz ones). Needs a backup of this scope (backup.py; --backup, --no-backup).
  write-stage0 BIN:       erase and program only the stage 0 page from build/stage0.bin, or stage0-1mb.bin (or a
                          page image), body first and the stack word last, verify it, reset: the only way to change
                          stage 0 (the migration images that rewrote it are gone: tags layout-v1-migration and
                          layout-v2-migration). Refused before anything is erased unless the scope holds a loader slot
                          this stage 0 can start (slots.c's rules; one empty or damaged slot is no obstacle).
  hold-power:             with the power key held, halt the MCU and drive PA1 (power hold) high.
  resume:                 start a core found halted (a probe stops it on contact, a killed session leaves it so), where
                          that is safe (swd_guard.tcl).

Two boards (docs/models.md): the GD32F303 with 512 KB, and the newer HDS242S's with 1 MB. The file says which one it is
for (an install image or a stage 0 by where it is linked, a dump by its size), and every session but resume's reads the
MCU's device ID and flash size first and refuses another one, before anything is halted or written.
Every session holds the watchdog before it halts the core (swd_guard.tcl). A read that fails lets the core run on; once a
write has begun a failure leaves it halted, its power held: running half-written flash would switch the scope off.

Refuses any page outside the app range: 0x0800C800-0x0807CFFF, on the 1 MB board 0x0800D000-0x0807CFFF. The Owon
bootloader and the per-unit pages (0x0807D000-0x0807FFFF; 0x080FC000 up) are never written (docs/install-recovery.md).
Stock's app is longer on the 1 MB board: restore-app writes there up to 0x0807FFFF, the end of flash bank 0, after
checking that bank 1 (stock's app up to 0x080FBFFF), which nothing here writes, still matches the dump.
Layout V3 (src/layout.h); the V1 constants (V1_*) stay only so an install.bin of the first layout is refused by name.
"""
import argparse
import hashlib
import re
import struct
import subprocess
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[1] / "out" / "firmware" / "restore"
FLASH = 0x08000000
# The layout (V3), repeated from src/layout.h (tools/check_layout.py compares them): stage 0 where Owon's bootloader
# jumps, the main image right after it, the loader slots A and B (32 KB each) below the commit page
STAGE0_BASE_512K, STAGE0_BASE_1M = 0x0800C800, 0x0800D000
STAGE0_VERSION_512K, STAGE0_VERSION_1M = 3, 4
STAGE0_SIZE = 0x800
APP_BASE_512K, APP_BASE_1M = 0x0800D000, 0x0800D800
OWON_PAGES_BASE_512K, OWON_PAGES_BASE_1M = 0x0807D000, 0x080FC000  # flag page, unit record, calibration: never written
OWON_REC_512K, OWON_REC_1M = 0x0807D800, 0x080FD000
FLASH_TOP_512K, FLASH_TOP_1M = 0x08080000, 0x08100000
SLOT_SIZE = 0x8000
COMMIT_PAGE = 0x0807C800
FLASH_END = 0x0807D000  # the end of ours, exclusive
BANK0_END = 0x08080000  # what this tool can write ends here; on the 1 MB board stock's app runs on into bank 1
SLOT_B_BASE = COMMIT_PAGE - SLOT_SIZE
SLOT_A_BASE = SLOT_B_BASE - SLOT_SIZE
SLOT_IMAGE_MAX = SLOT_SIZE - 0x800
SLOT_HEADER_OFF = SLOT_IMAGE_MAX
LOADER_TAG_OFF = 0x100
SLOT_MAGIC, LOADER_TAG_MAGIC, COMMIT_MAGIC = 0x4F534C53, 0x4F534C54, 0x4F53434C
STAGE0_TAG_OFF = 0x7F0
STAGE0_TAG_MAGIC = 0x4F535330
APP_TAG_OFF = 0x100
APP_TAG_MAGIC = 0x4F534154


@dataclass(frozen=True)
class Board:
    """What differs between the two boards (src/boardmap.c's table, for this tool)."""
    name: str
    kb: int  # the MCU's flash, by which swd_guard.tcl names the board
    stage0_base: int
    stage0_version: int
    app_base: int
    owon_pages: int
    rec_model: int
    flash_top: int
    restore_end: int  # where restore-app stops: Owon's pages, or the end of flash bank 0

    @property
    def app_max(self) -> int:
        return SLOT_A_BASE - self.app_base

    @property
    def install_len(self) -> int:
        return COMMIT_PAGE + 16 - self.stage0_base


B512K = Board("512 KB", 512, STAGE0_BASE_512K, STAGE0_VERSION_512K, APP_BASE_512K, OWON_PAGES_BASE_512K,
              OWON_REC_512K + 0x3C, FLASH_TOP_512K, OWON_PAGES_BASE_512K)
B1M = Board("1 MB", 1024, STAGE0_BASE_1M, STAGE0_VERSION_1M, APP_BASE_1M, OWON_PAGES_BASE_1M,
            OWON_REC_1M + 0x3C, FLASH_TOP_1M, BANK0_END)
BOARDS = (B512K, B1M)
# The first layout, frozen here only to refuse an old install.bin by name (src/layout_v1.h is gone: tag layout-v1-migration)
V1_STAGE0_BASE = 0x0800C800
V1_SLOT_SIZE = 0xC000
V1_SLOT_A_BASE = 0x0800D000
V1_SLOT_B_BASE = 0x08019000
V1_APP_BASE = 0x08025000
V1_SETTINGS_BASE = 0x0807B800
V1_COMMIT_PAGE = 0x0807C800
V1_APP_MAX = V1_SETTINGS_BASE - V1_APP_BASE
# V2 on keep the settings in the SPI data flash; the old internal settings pages (0x0807B800-0x0807C7FF) lie inside
# slot B, so write-app and selftest's page below erase them: a unit that never ran C1 starts at defaults
# The boards FreeHDS runs on, by the model string in the unit's record (the same rule as src/model.c; repeated in
# flasher/src/swd/gd32.ts, tools/check_layout.py compares them)
MODEL_RE = "^HDS2(-25-2|-25|42|52|72)S?_1$"
PAGE = 0x800
CHUNK = 0x8000  # programmed per algorithm run; the watchdog is fed between chunks (19 s timeout)
FMC = 0x40022000  # KEY0 +0x04, STAT0 +0x0C, CTL0 +0x10, ADDR0 +0x14
PATTERN = [0x1234, 0x5678, 0x9ABC, 0xDEF0, 0x0F0F, 0xA55A, 0x0000, 0xFFFE]

GUARD = (HERE / "swd_guard.tcl").read_text()  # rd32, feed, contact, right_chip, reading, let_go
WRONG_CHIP = r"refused: this MCU (has \d+ KB of flash|is read-protected \(FMC_OBSTAT 0x)"  # right_chip's messages, not the script's own text


def connect(speed: int, target: str = "", more: str = "", any_chip: bool = False, board: Board | None = None) -> str:
    """The start of every session: the target (TARGET: more of its options, MORE: more set-up), then contact and, but
    for ANY_CHIP (starting a halted core again), the refusal of an MCU that is not BOARD's (None: either board's)."""
    return f"""transport select swd
adapter speed {speed}
swd newdap chip cpu -enable
dap create chip.dap -chain-position chip.cpu
target create chip.cpu cortex_m -dap chip.dap{target}
{more}gdb_port disabled
tcl_port disabled
telnet_port disabled
{GUARD}set board_want {board.kb if board else 0}
init
contact
""" + ("" if any_chip else "reading { right_chip }\n")


FMC_PROCS = """proc fmc_wait {} {
  for {set i 0} {$i < 100000} {incr i} { if {!([rd32 0x4002200C] & 1)} return }
  error "FMC busy timeout"
}
proc fmc_check {what} {
  set s [rd32 0x4002200C]
  if {$s & 0x14} { error "$what: FMC error, STAT0 [format 0x%x $s]" }
}
proc fmc_unlock {} {
  if {[rd32 0x40022010] & 0x80} { mww 0x40022004 0x45670123; mww 0x40022004 0xCDEF89AB }
  if {[rd32 0x40022010] & 0x80} { error "FMC did not unlock" }
  mww 0x4002200C 0x34
}
proc fmc_lock {} { mww 0x40022010 0x80 }
proc page_blank {p} {
  foreach w [read_memory $p 32 512] { if {$w != 0xffffffff} { return 0 } }
  return 1
}
proc page_erase {p} {
  mww 0x40022010 0x2; mww 0x40022014 $p; mww 0x40022010 0x42
  fmc_wait; mww 0x40022010 0; fmc_check "erase [format 0x%08x $p]"
}
"""


def selftest_script(page: int, speed: int) -> str:
    prog = "\n".join(f"mwh {page + 2 * i:#x} {v:#06x}; fmc_wait" for i, v in enumerate(PATTERN))
    expect = " ".join(f"{v:#x}" for v in PATTERN)
    return connect(speed) + FMC_PROCS + f"""
reading {{
  halt
  if {{![page_blank {page:#x}]}} {{ error "page {page:#010x} is not blank: not touching it" }}
}}
echo "page {page:#010x} blank"
fmc_unlock
mww 0x40022010 0x1
{prog}
mww 0x40022010 0; fmc_check program
set got [read_memory {page:#x} 16 {len(PATTERN)}]
echo "programmed: $got"
foreach a $got b {{{expect}}} {{ if {{$a != $b}} {{ fmc_lock; let_go; error "readback mismatch" }} }}
echo "readback OK"
page_erase {page:#x}
fmc_lock
if {{![page_blank {page:#x}]}} {{ let_go; error "page not blank after erase" }}
echo "erased, blank again: SELFTEST PASS"
let_go
shutdown
"""


HOLD_POWER = """# PA1 = power hold: GPIOA clock on, PA1 push-pull output, high
proc hold_power {} {
  mww 0x40021018 [expr {[rd32 0x40021018] | 0x4}]
  mww 0x40010800 [expr {([rd32 0x40010800] & ~0xF0) | 0x30}]
  mww 0x40010810 0x2
}
"""


def session(speed: int, board: Board | None = None) -> str:
    """A session that may write the flash: the core still runs after it."""
    return connect(speed, " -work-area-phys 0x20000000 -work-area-size 0x4000 -work-area-backup 0",
                   "cortex_m reset_config vectreset\nflash bank gd32 stm32f1x 0x08000000 0 0 0 chip.cpu\n", board=board) + HOLD_POWER


# The checks before a write, each inside `reading`, right after the halt: a refusal comes before power, reset or flash are
# touched, and the scope runs on as it was
def check_model(board: Board) -> str:
    return f"""set model ""
foreach b [read_memory {board.rec_model:#x} 8 20] {{ if {{$b == 0}} break; append model [format %c $b] }}
if {{![regexp {{{MODEL_RE}}} $model]}} {{ error "refused: FreeHDS does not run on this model: $model" }}
echo "model $model"
"""


def check_backup(board: Board, dumps: list[bytes]) -> str:
    """One of DUMPS, whole flash dumps, is this scope's: its record's page (serial number, calibration) is the scope's now."""
    at = board.rec_model - 0x3C - FLASH
    crcs = " ".join(str(zlib.crc32(d[at:at + PAGE])) for d in dumps)
    return CRC_PROCS + f"""set crc [flash_crc {FLASH + at:#x} {PAGE:#x}]
if {{[lsearch {{{crcs}}} $crc] < 0}} {{ error "refused: no backup of this scope [format (%08x) $crc]" }}
"""


def check_boot(board: Board, dump: bytes) -> str:
    """DUMP's bootloader is the scope's: one of another scope or board generation doesn't go on it."""
    n = board.stage0_base - FLASH
    return CRC_PROCS + f"""set crc [flash_crc {FLASH:#x} {n:#x}]
if {{$crc != {zlib.crc32(dump[:n])}}} {{ error "refused: the dump's bootloader differs from this scope's [format (%08x) $crc]" }}
"""


# With the CRC the scope gave: the message, not the script's own text
NO_BACKUP = r"refused: no backup of this scope \([0-9a-f]{8}\)"
OTHER_BOOT = r"refused: the dump's bootloader differs from this scope's \([0-9a-f]{8}\)"


def openocd(interface: str, script: str) -> subprocess.CompletedProcess:
    proc = subprocess.run(["openocd", "-f", interface, "-c", script],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(proc.stdout)
    not_wrong_chip(proc.stdout)
    return proc


def not_wrong_chip(said: str) -> None:
    """Ends the tool where right_chip refused."""
    why = re.search(WRONG_CHIP, said)
    if why and "read-protected" in why[0]:
        print("refused: this MCU is read-protected: its flash can't be read, so it can't be backed up and FreeHDS can't be installed; "
              "nothing was written.\nDon't let any tool unlock it or remove the protection: that erases the whole MCU, with the only "
              "copy of the scope's calibration.\nUnplug the probe, then switch the scope off and on; if it stays frozen, "
              "unplug its USB cable and disconnect the battery briefly.")
        raise SystemExit(2)
    if why:
        print("refused: the MCU is not the one this file or command is for (docs/models.md, The 1 MB boards); "
              "nothing was written")
        raise SystemExit(2)


def let_go(interface: str, speed: int) -> bool:
    """Start a core that was left halted, where swd_guard.tcl finds that safe; True when it runs."""
    proc = openocd(interface, connect(speed, any_chip=True) + "let_go\nif {![core_halted]} { echo RUNNING }\nshutdown\n")
    return proc.returncode == 0 and "RUNNING" in proc.stdout


def restore_app(args) -> int:
    full = Path(args.image).read_bytes()
    board = next((b for b in BOARDS if len(full) == b.flash_top - FLASH), None)
    if board is None:
        print(f"refused: {args.image} is {len(full)} bytes, expected a full dump of the MCU's flash, 512 KB or 1 MB")
        return 2
    lo, hi, top = board.stage0_base, board.restore_end, board.owon_pages
    app = full[lo - FLASH:hi - FLASH]
    OUT.mkdir(parents=True, exist_ok=True)
    before, rest = OUT / "app_before.bin", OUT / "bank1_before.bin"

    # 1. Read what is there now; resume the firmware untouched. Skipped with --no-precheck (app known broken:
    # resuming it would run the bootloader, which drops the power hold).
    # 1 MB: stock's app runs on into flash bank 1, which this tool never writes, so that part must still be the dump's
    if not args.no_precheck:
        extra = f"dump_image {{{rest}}} {hi:#x} {top - hi:#x}\n" if top > hi else ""
        before.unlink(missing_ok=True)
        rest.unlink(missing_ok=True)
        proc = openocd(args.interface, session(args.speed, board) + f"reading {{\nhalt\n{check_boot(board, full)}dump_image {{{before}}} {lo:#x} {hi - lo:#x}\n"
                       f"{extra}}}\nlet_go\nshutdown\n")
        if re.search(OTHER_BOOT, proc.stdout):
            return other_boot(args)
        if proc.returncode or not before.exists() or (extra and not rest.exists()):
            print("FAIL: could not read the app range")
            return 1
        if extra and rest.read_bytes() != full[hi - FLASH:top - FLASH]:
            print(f"refused: {hi:#010x}-{top - 1:#010x} (flash bank 1, never written by this tool) differs "
                  f"from {args.image}: not the dump of this unit, or bank 1 was changed by other means")
            return 2
        same = before.read_bytes() == app
        print(f"app range now {'matches' if same else 'DIFFERS FROM'} {args.image}")
        if not same and not args.force:
            print("not writing: pass --force to replace it")
            return 1
    elif not args.force:
        print("refused: --no-precheck needs --force")
        return 2
    elif top > hi:
        print("refused on the 1 MB board: bank 1 must be checked against the dump first (no --no-precheck)")
        return 2

    return program_app(args, board, app, hi, check_boot(board, full))


def other_boot(args) -> int:
    print(f"refused: {args.image} holds another bootloader than this scope: not a dump of it; nothing was written")
    return 2


def program_app(args, board: Board, data: bytes, end: int, check: str = "") -> int:
    """Erase BOARD's app range up to END, program DATA at its start, verify, reset. CHECK (Tcl) runs right after the halt and may refuse."""
    start = board.stage0_base
    assert start + len(data) <= end <= board.owon_pages and end <= BANK0_END
    data += b"\xff" * (len(data) % 2)
    OUT.mkdir(parents=True, exist_ok=True)
    after = OUT / "app_after.bin"
    # Erase the app pages in groups and program in chunks, feeding the watchdog in between. A core-only
    # reset (vectreset) clears firmware interrupts (an IRQ into erased flash hung the flash algorithm,
    # 2026-11-29) but leaves GPIO alone, and PA1 is driven high anyway so the board stays powered.
    lines = [session(args.speed, board) + f"reading {{\nhalt\n{check}}}", "hold_power", "reset halt", "hold_power", "reg primask 1",
             "flash probe 0"]
    # By address, not OpenOCD's sector numbers (right only while it reports 2 KB sectors, review P11): without
    # "pad", a range that does not start and end on its sectors is refused, never widened into the per-unit pages
    for a in range(start, end, 16 * PAGE):
        lines.append(f"feed; flash erase_address {a:#x} {min(16 * PAGE, end - a):#x}")
    for off in range(0, len(data), CHUNK):
        part = OUT / f"app_{off:06x}.bin"
        part.write_bytes(data[off:off + CHUNK])
        lines.append(f"feed; flash write_bank 0 {{{part}}} {start - FLASH + off:#x}")
    lines += ["feed", f"dump_image {{{after}}} {start:#x} {len(data):#x}", "reset run", "shutdown"]
    after.unlink(missing_ok=True)
    proc = openocd(args.interface, "\n".join(lines) + "\n")
    if re.search(OTHER_BOOT, proc.stdout):
        return other_boot(args)
    if re.search(NO_BACKUP, proc.stdout):
        print("refused: no complete backup of this scope was found; nothing was written.\nMake one with tools/re/backup.py, or name one with "
              "--backup (its folder, or a dump of the MCU's flash). --no-backup installs without: then there is no way back.\n"
              "On a scope in an unfinished write backup.py keeps the MCU's flash alone and says how to go on with it")
        return 2
    if check and "refused: FreeHDS does not run" in proc.stdout:
        print("refused: not a model FreeHDS runs on; nothing was written")
        return 2
    if proc.returncode or not after.exists() or after.read_bytes() != data:
        print("FAIL: the app range does not match the image; rerun to retry (bootloader untouched)")
        print("If the write had begun, the core stays halted with its power held: leave the scope on and the probe wired")
        return 1
    print(f"PASS: {len(data)} bytes written and verified, sha256 {hashlib.sha256(data).hexdigest()}; reset")
    return 0


def _vectors_ok(img: bytes, base: int, length: int) -> bool:
    sp, reset = struct.unpack_from("<II", img)
    return 0x20000000 < sp <= 0x2000FFF0 and sp % 8 == 0 and reset & 1 and base <= reset - 1 < base + length


def stage0_board(page: bytes) -> Board | None:
    """The board PAGE, a stage 0, is linked for: its vectors lie in that board's stage 0 page."""
    if len(page) < 8:
        return None
    return next((b for b in BOARDS if _vectors_ok(page, b.stage0_base, STAGE0_SIZE)), None)


def check_stage0(page: bytes) -> list[str]:
    """Why PAGE (build/stage0.bin, stage0-1mb.bin or a page image) is not a stage 0 of the current layout, empty if it is:
    vectors inside its page, below its version tag, and a tag new enough for its board (an older one judges other slot
    addresses)."""
    why = []
    if not 8 <= len(page) <= STAGE0_SIZE:
        return [f"{len(page)} bytes; a stage 0 is at most one page ({STAGE0_SIZE})"]
    board = stage0_board(page)
    if board is None:
        why.append("no stage 0 vectors (stack word, and an entry inside its own page)")
    elif struct.unpack_from("<I", page, 4)[0] - 1 >= board.stage0_base + STAGE0_TAG_OFF:
        why.append("the entry point lies in or past the version tag")
    need = (board or B512K).stage0_version
    tag = struct.unpack_from("<II", page.ljust(STAGE0_SIZE, b"\xff"), STAGE0_TAG_OFF)
    if tag[0] != STAGE0_TAG_MAGIC or tag[1] < need:
        why.append(f"no stage 0 version tag of {need} at page offset {STAGE0_TAG_OFF:#x} (a stage 0 of an older layout?)")
    return why


def _slot_ok(img: bytes, base: int) -> int | None:
    """The loader version of IMG, one whole slot (its last page the header), when its header, vectors, tag and CRC
    check out as stage 0 would judge it."""
    header_off = len(img) - PAGE  # V1 and V2 slots were 48 KB, V3 ones are 32 KB
    magic, version, length, crc, check = struct.unpack_from("<5I", img, header_off)
    ok = (magic == SLOT_MAGIC and check == ~(magic ^ version ^ length ^ crc) & 0xFFFFFFFF and version != 0
          and LOADER_TAG_OFF + 8 <= length <= header_off and _vectors_ok(img, base, length)
          and struct.unpack_from("<II", img, LOADER_TAG_OFF) == (LOADER_TAG_MAGIC, version)
          and zlib.crc32(img[:length]) == crc)
    return version if ok else None


def _is_v1_install(data: bytes) -> bool:
    """True when DATA is a complete install image of the first layout (so the refusal can say what it is)."""
    for base in (V1_SLOT_A_BASE, V1_SLOT_B_BASE):
        if _slot_ok(data[base - V1_STAGE0_BASE:base - V1_STAGE0_BASE + V1_SLOT_SIZE], base) is None:
            return False
    return True


def install_board(data: bytes) -> Board:
    """The board DATA, an install image, is for: by its stage 0, or where that is damaged by its length."""
    return stage0_board(data) or next((b for b in BOARDS if len(data) == b.install_len), B512K)


def check_install(data: bytes) -> list[str]:
    """Why DATA is not a complete FreeHDS install image (build/install.bin or install-1mb.bin, layout V3), empty if it is:
    a stage 0 new enough for its board whose entry lies in its page, both loader slots as that stage 0 starts them (header,
    vectors, tag, CRC), and the main image linked for the board, with a matching commit record. Bare loaders, bare main
    images and images of the first layout fail."""
    why = []
    board = install_board(data)
    if len(data) != board.install_len:
        return [f"{len(data)} bytes; an install image for the {board.name} board is {board.install_len} (stage 0 up to the commit record)"]
    if board is B512K and _is_v1_install(data):
        return ["an install image of the first layout (V1), no longer supported: build the current install.bin "
                "(layout V3; docs/install-recovery.md section 7)"]
    at = lambda addr, n: data[addr - board.stage0_base:addr - board.stage0_base + n]  # noqa: E731
    why += [f"stage 0: {w}" for w in check_stage0(data[:STAGE0_SIZE].rstrip(b"\xff") or data[:8])]
    versions = []
    for name, base in (("A", SLOT_A_BASE), ("B", SLOT_B_BASE)):
        v = _slot_ok(at(base, SLOT_SIZE), base)
        versions.append(v)
        if v is None:
            why.append(f"loader slot {name} is not a valid loader slot")
    if all(v is None for v in versions):
        why.append("no valid loader slot: stage 0 would have nothing to start")
    magic, length, crc, check = struct.unpack("<4I", at(COMMIT_PAGE, 16))
    app = at(board.app_base, length)
    if not (magic == COMMIT_MAGIC and check == ~(magic ^ length ^ crc) & 0xFFFFFFFF and 8 <= length <= board.app_max
            and _vectors_ok(app, board.app_base, length) and zlib.crc32(app) == crc):
        why.append("no intact main image with a matching commit record")
    elif not linked_here(app, board):
        why.append(f"a main image that is not for the {board.name} board")
    return why


def linked_here(app: bytes, board: Board) -> bool:
    """The loader's rule (update.c linked_here): an image's tag names its place, and only the 512 KB board has images
    without one (those up to 0.24, and app.bin with its lead page)."""
    magic, link = struct.unpack_from("<2I", app.ljust(APP_TAG_OFF + 8, b"\xff"), APP_TAG_OFF)
    return link == board.app_base if magic == APP_TAG_MAGIC else board is B512K


# CRC-32 as zlib's over the scope's flash, from a page's start
CRC_PROCS = """set crc_table {}
for {set i 0} {$i < 256} {incr i} {
  set c $i
  for {set k 0} {$k < 8} {incr k} { set c [expr {($c & 1) ? (($c >> 1) ^ 0xEDB88320) : ($c >> 1)}] }
  lappend crc_table $c
}
proc flash_crc {a n} {
  global crc_table
  set c 0xffffffff
  while {$n > 0} {
    feed
    foreach w [read_memory $a 32 512] {
      for {set k 0} {$k < 4 && $n > 0} {incr k; incr n -1} {
        set c [expr {[lindex $crc_table [expr {($c ^ $w) & 0xff}]] ^ ($c >> 8)}]
        set w [expr {$w >> 8}]
      }
    }
    incr a 2048
  }
  return [expr {$c ^ 0xffffffff}]
}
"""
# slots.c's scan_slot on the scope itself, in Tcl so that the check and the write share one halted session: slot_fault says
# why stage 0 would not start the slot at BASE, "" if it would (test_mcuflash.py compares it with _slot_ok)
SLOT_PROCS = CRC_PROCS + f"""proc slot_fault {{base}} {{
  set h [read_memory [expr {{$base + {SLOT_HEADER_OFF:#x}}}] 32 5]
  foreach {{magic version length crc check}} $h {{}}
  if {{$magic != {SLOT_MAGIC:#x}}} {{ return "no slot header" }}
  if {{$check != (~($magic ^ $version ^ $length ^ $crc) & 0xffffffff)}} {{ return "damaged header" }}
  if {{$version == 0 || $length < {LOADER_TAG_OFF + 8:#x} || $length > {SLOT_IMAGE_MAX:#x}}} {{ return "bad version or length" }}
  foreach {{sp entry}} [read_memory $base 32 2] {{}}
  if {{$sp <= 0x20000000 || $sp > 0x2000FFF0 || $sp % 8 || !($entry & 1) || $entry - 1 < $base || $entry - 1 >= $base + $length}} {{
    return "vectors not for this slot"
  }}
  foreach {{tag tagged}} [read_memory [expr {{$base + {LOADER_TAG_OFF:#x}}}] 32 2] {{}}
  if {{$tag != {LOADER_TAG_MAGIC:#x} || $tagged != $version}} {{ return "no matching loader tag" }}
  if {{[flash_crc $base $length] != $crc}} {{ return "damaged image" }}
  return ""
}}
"""
NO_SLOT = "refused: no loader slot this stage 0 can start"
# Inside reading, right after the halt: a refusal comes before power, reset or flash are touched
CHECK_SLOTS = f"""set a [slot_fault {SLOT_A_BASE:#x}]
set b [slot_fault {SLOT_B_BASE:#x}]
if {{$a ne "" && $b ne ""}} {{ error "{NO_SLOT} (A at {SLOT_A_BASE:#010x}: $a; B at {SLOT_B_BASE:#010x}: $b)" }}
foreach {{name why}} [list A $a B $b] {{ echo "loader slot $name: [expr {{$why eq "" ? "valid" : $why}}]" }}
"""


def write_stage0_script(page: bytes, speed: int, after: Path) -> str:
    """The OpenOCD script that rewrites only the stage 0 page, as the migration images did: erase, the body from
    offset 8 up, the reset vector, then the stack word last (low half, then high half: the commit). Refused first, with
    nothing touched, when CHECK_SLOTS finds no slot it could start. Power is held (PA1) and the core is reset-halted
    before the erase; the watchdog is frozen while halted."""
    board = stage0_board(page)
    base = board.stage0_base
    page = page.ljust(STAGE0_SIZE, b"\xff")
    words = [struct.unpack_from("<H", page, o)[0] for o in range(0, STAGE0_SIZE, 2)]
    # half-word indexes: the body from offset 8 up, the reset vector (offset 4-7), the stack word's low half, then its
    # high half last: the commit
    order = list(range(4, STAGE0_SIZE // 2)) + [2, 3, 0, 1]
    body_lines = [f"mwh {base + 2 * i:#x} {words[i]:#06x}; fmc_wait" for i in order if words[i] != 0xFFFF]
    return (session(speed, board) + FMC_PROCS + SLOT_PROCS + f"""
reading {{
halt
{CHECK_SLOTS}}}
hold_power
reset halt
hold_power
reg primask 1
feed
fmc_unlock
page_erase {base:#x}
mww 0x40022010 0x1
""" + "\n".join(body_lines) + f"""
mww 0x40022010 0; fmc_check program
fmc_lock
feed
dump_image {{{after}}} {base:#x} {STAGE0_SIZE:#x}
reset run
shutdown
""")


def write_stage0(args) -> int:
    page = Path(args.image).read_bytes()
    problems = check_stage0(page)
    if problems:
        print(f"refused: {args.image} is not a stage 0 of the current layout: " + "; ".join(problems))
        return 2
    version = struct.unpack_from("<I", page, STAGE0_TAG_OFF + 4)[0]
    known = stage0_board(page).stage0_version
    if version > known:  # it may look for the slots elsewhere: only its own tool knows where
        print(f"refused: {args.image} is a stage 0 of a later layout (tag {version}, this tool knows {known}): "
              "use the mcuflash.py it came with")
        return 2
    OUT.mkdir(parents=True, exist_ok=True)
    after = OUT / "stage0_after.bin"
    after.unlink(missing_ok=True)
    proc = openocd(args.interface, write_stage0_script(page, args.speed, after))
    if re.search(re.escape(NO_SLOT) + r" \(A at \w+: \w", proc.stdout):  # the message, not the script's own text ($a)
        print(f"{NO_SLOT}; nothing was written")
        print("The scope holds another flash layout, or both of its loader slots are erased or damaged: write the whole "
              "install image with write-app instead (build/install.bin with write-app, install-1mb.bin on the 1 MB board: stage 0, both loader slots and the main image together)")
        return 2
    want = page.ljust(STAGE0_SIZE, b"\xff")
    if proc.returncode or not after.exists() or after.read_bytes() != want:
        print("FAIL: the stage 0 page does not match the image; rerun to retry (nothing else was written; the core may be "
              "halted with its power held)")
        return 1
    print(f"PASS: stage 0 page written and verified, sha256 {hashlib.sha256(want).hexdigest()}; reset")
    return 0


def backups(board: Board, named: str | None) -> list[bytes]:
    """The MCU's flash from every complete backup there is for BOARD: backup.py's folders, or the one NAMED (a folder, or
    a dump of the MCU's flash alone, as the browser flasher saves where the rest can't be read)."""
    import backup  # it imports this module
    size, out = board.flash_top - FLASH, []
    if named and Path(named).is_file():
        out = [Path(named).read_bytes()]
    else:
        for d in [Path(named)] if named else sorted((backup.ROOT / "out" / "backup").glob("*/")):
            why = backup.problems(d)
            if not why:
                out.append((d / "gd32f303-flash-a.bin").read_bytes())
            elif named:
                print(f"{d} is not a complete backup: " + "; ".join(why))
    return [d for d in out if len(d) == size]


def write_app(args) -> int:
    data = Path(args.image).read_bytes()
    problems = check_install(data)
    if problems:
        print(f"refused: {args.image} is not a FreeHDS install image (this repo's "
              "build/install.bin, or install-1mb.bin): " + "; ".join(problems))
        print("A bare loader or main image never goes here: update the main image over USB with "
              "tools/oscupdate.py")
        return 2
    board = install_board(data)
    check = check_model(board)
    if not args.no_backup:
        check += check_backup(board, backups(board, args.backup))
    return program_app(args, board, data, FLASH_END, check)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg", help="OpenOCD interface config")
    ap.add_argument("--speed", type=int, default=500, help="SWD clock in kHz")
    sub = ap.add_subparsers(dest="cmd", required=True)
    st = sub.add_parser("selftest", help="program, verify and erase one blank page")
    st.add_argument("--page", type=lambda s: int(s, 0), default=SLOT_A_BASE - PAGE,
                    help="a blank page; default: the last of the main image's room, below slot A")
    ra = sub.add_parser("restore-app", help="write the app range from a full dump (512 KB, or 1 MB)")
    ra.add_argument("image")
    ra.add_argument("--force", action="store_true", help="write even if the app range differs from IMAGE")
    ra.add_argument("--no-precheck", action="store_true", help="skip the read-only check (with --force)")
    ws = sub.add_parser("write-stage0", help="rewrite only the stage 0 page")
    ws.add_argument("image", help="FreeHDS build/stage0.bin, or stage0-1mb.bin (or a page image)")
    sub.add_parser("hold-power", help="halt the MCU and drive PA1 (power hold) high; hold the power key first")
    sub.add_parser("resume", help="start a core that a probe or a killed session left halted, where that is safe")
    wa = sub.add_parser("write-app", help="erase the app range and write FreeHDS's install image")
    wa.add_argument("image", help="FreeHDS build/install.bin, or install-1mb.bin")
    wa.add_argument("--backup", metavar="PATH", help="this scope's backup: backup.py's folder (default: those in out/backup) "
                    "or a dump of the MCU's flash")
    wa.add_argument("--no-backup", action="store_true", help="install without one: there is no way back then")
    args = ap.parse_args()
    if args.cmd == "restore-app":
        return restore_app(args)
    if args.cmd == "write-app":
        return write_app(args)
    if args.cmd == "write-stage0":
        return write_stage0(args)
    if args.cmd == "hold-power":
        proc = openocd(args.interface, session(args.speed) +
                       "halt\nhold_power\necho \"PA1 high: power key can be released\"\nshutdown\n")
        return 0 if proc.returncode == 0 and "PA1 high" in proc.stdout else 1
    if args.cmd == "resume":
        return 0 if let_go(args.interface, args.speed) else 1

    if args.page % PAGE or not (APP_BASE_1M <= args.page and args.page + PAGE <= FLASH_END):  # ours on either board
        print(f"refused: {args.page:#010x} is not a page inside {APP_BASE_1M:#010x}-{FLASH_END - 1:#010x}")
        return 2
    proc = subprocess.run(["openocd", "-f", args.interface, "-c", selftest_script(args.page, args.speed)],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(proc.stdout)
    not_wrong_chip(proc.stdout)
    ok = proc.returncode == 0 and "SELFTEST PASS" in proc.stdout
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
