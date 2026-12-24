#!/usr/bin/env python3
"""Write the HDS25S GD32F303's internal flash over SWD, inside the app range only.

  selftest [--page ADDR]: on a blank page, program a pattern, verify, erase, verify blank. Drives the FMC
                          registers directly (no code on the target), so the stock firmware resumes afterwards.
  restore-app IMAGE:      write the app range (0x0800C800-0x0807CFFF) from a full 512 KB dump, verify it, reset.
                          First checks what is there; --force writes even when it differs from IMAGE.
  write-app BIN:          erase the app range and write FreeHDS's install.bin (stage 0, loader slots A and B,
                          main image, commit record), verify it, reset. Anything else is refused, and so is a unit
                          whose record names another board than the HDS25/242/272's (the 100 and 200 MHz ones).
  write-stage0 BIN:       erase and program only the stage 0 page (0x0800C800-0x0800CFFF) from build/stage0.bin (or a
                          page image), body first and the stack word last, verify it, reset: the only way to change
                          stage 0 (the migration images that rewrote it are gone: tags layout-v1-migration and
                          layout-v2-migration). Refused before anything is erased unless the scope holds a loader slot
                          this stage 0 can start (slots.c's rules; one empty or damaged slot is no obstacle).
  hold-power:             with the power key held, halt the MCU and drive PA1 (power hold) high.
  resume:                 start a core found halted (a probe stops it on contact, a killed session leaves it so), where
                          that is safe (swd_guard.tcl).

Every session but resume's refuses an MCU other than the board's: by default the GD32F303 with 512 KB. Owon's newer
boards have 1 MB and other addresses (docs/models.md, and FREEHDS_BOARD below).
Every session holds the watchdog before it halts the core (swd_guard.tcl). A read that fails lets the core run on; once a
write has begun a failure leaves it halted, its power held: running half-written flash would switch the scope off.

FREEHDS_BOARD=HDS242S_V12 selects the newer HDS242S board: app range 0x0800D000-0x0807FFFF (flash bank 0), the
unit record at 0x080FD000, restore-app takes the full 1 MB dump and writes bank 0's app range only, after checking that
bank 1 (stock's application tail, up to 0x080FBFFF) still matches it.

Refuses any page outside 0x0800C800-0x0807CFFF: the Owon bootloader and the per-unit pages
(0x0807D000-0x0807FFFF) are never written (docs/install-recovery.md). Layout V3 (src/layout.h): write-app takes
only a V3 install.bin; the V1 constants (V1_*) stay only so an install.bin of the first layout is refused by name.
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = HERE.parents[1] / "out" / "firmware" / "restore"
FLASH = 0x08000000
APP_START, APP_END = 0x0800C800, 0x0807D000  # end exclusive
# The layout (V3), repeated from src/layout.h (tools/check_layout.py compares them): stage 0 where Owon's
# bootloader jumps, the main image right after it, the loader slots A and B (32 KB each) below the commit page
STAGE0_BASE = 0x0800C800
STAGE0_SIZE = 0x800
SLOT_SIZE = 0x8000
COMMIT_PAGE = 0x0807C800
REC_MODEL = 0x0807D83C
CHIP_ID, CHIP_KB = 0x414, 512  # the MCU: device ID, flash size (swd_guard.tcl right_chip)
FLASH_SIZE = 0x80000
OWON_PAGES = 0x0807D000
BOARD = os.environ.get("FREEHDS_BOARD", "HDS25S")
if BOARD == "HDS242S_V12":  # the newer HDS242S board (src/layout.h): its bootloader jumps to 0x0800D000, ours ends
    APP_START, APP_END = 0x0800D000, 0x08080000  # with flash bank 0; Owon's pages from 0x080FC000 are never written
    STAGE0_BASE = 0x0800D000
    COMMIT_PAGE = 0x0807F800
    REC_MODEL = 0x080FD03C
    CHIP_ID, CHIP_KB = 0x430, 0  # the size register was never read there: not compared (docs/models.md)
    FLASH_SIZE = 0x100000
    OWON_PAGES = 0x080FC000  # flag page, unit record, calibration: never written
elif BOARD != "HDS25S":
    raise SystemExit(f"FREEHDS_BOARD={BOARD}: HDS25S or HDS242S_V12")
SLOT_B_BASE = COMMIT_PAGE - SLOT_SIZE
SLOT_A_BASE = SLOT_B_BASE - SLOT_SIZE
SLOT_IMAGE_MAX = SLOT_SIZE - 0x800
SLOT_HEADER_OFF = SLOT_IMAGE_MAX
LOADER_TAG_OFF = 0x100
SLOT_MAGIC, LOADER_TAG_MAGIC, COMMIT_MAGIC = 0x4F534C53, 0x4F534C54, 0x4F53434C
APP_BASE = STAGE0_BASE + STAGE0_SIZE
APP_MAX = SLOT_A_BASE - APP_BASE
FLASH_END = APP_END
STAGE0_TAG_OFF = 0x7F0
STAGE0_TAG_MAGIC = 0x4F535330
STAGE0_VERSION = 3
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

GUARD = f"""set board_name {BOARD}; set board_id {CHIP_ID}; set board_kb {CHIP_KB}
set board_app {STAGE0_BASE:#x}; set board_end {FLASH + FLASH_SIZE:#x}
""" + (HERE / "swd_guard.tcl").read_text()  # rd32, feed, contact, right_chip, reading, let_go
WRONG_CHIP = r"refused: this MCU has \d+ KB of flash"  # right_chip's message, not the script's own text


def connect(speed: int, target: str = "", more: str = "", any_chip: bool = False) -> str:
    """The start of every session: the target (TARGET: more of its options, MORE: more set-up), then contact and, but
    for ANY_CHIP (starting a halted core again), the refusal of another board's MCU."""
    return f"""transport select swd
adapter speed {speed}
swd newdap chip cpu -enable
dap create chip.dap -chain-position chip.cpu
target create chip.cpu cortex_m -dap chip.dap{target}
{more}gdb_port disabled
tcl_port disabled
telnet_port disabled
{GUARD}init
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


def session(speed: int) -> str:
    """A session that may write the flash: the core still runs after it."""
    return connect(speed, " -work-area-phys 0x20000000 -work-area-size 0x4000 -work-area-backup 0",
                   "cortex_m reset_config vectreset\nflash bank gd32 stm32f1x 0x08000000 0 0 0 chip.cpu\n") + HOLD_POWER


# Right after the halt, before power, reset or flash are touched: another model runs on as it was
CHECK_MODEL = f"""reading {{
halt
set model ""
foreach b [read_memory {REC_MODEL:#x} 8 20] {{ if {{$b == 0}} break; append model [format %c $b] }}
if {{![regexp {{{MODEL_RE}}} $model]}} {{ error "refused: FreeHDS does not run on this model: $model" }}
echo "model $model"
}}
"""


def openocd(interface: str, script: str) -> subprocess.CompletedProcess:
    proc = subprocess.run(["openocd", "-f", interface, "-c", script],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(proc.stdout)
    not_wrong_chip(proc.stdout)
    return proc


def not_wrong_chip(said: str) -> None:
    """Ends the tool where right_chip refused."""
    if re.search(WRONG_CHIP, said):
        print(f"refused: not the board of FREEHDS_BOARD={BOARD} (docs/models.md, The 1 MB boards); nothing was written")
        raise SystemExit(2)


def let_go(interface: str, speed: int) -> bool:
    """Start a core that was left halted, where swd_guard.tcl finds that safe; True when it runs."""
    proc = openocd(interface, connect(speed, any_chip=True) + "let_go\nif {![core_halted]} { echo RUNNING }\nshutdown\n")
    return proc.returncode == 0 and "RUNNING" in proc.stdout


def restore_app(args) -> int:
    full = Path(args.image).read_bytes()
    if len(full) != FLASH_SIZE:
        print(f"refused: {args.image} is {len(full)} bytes, expected a full {FLASH_SIZE // 1024} KB dump")
        return 2
    app = full[APP_START - FLASH:APP_END - FLASH]
    OUT.mkdir(parents=True, exist_ok=True)
    before = OUT / "app_before.bin"
    size = APP_END - APP_START

    # 1. Read what is there now; resume the firmware untouched. Skipped with --no-precheck (app known broken:
    # resuming it would run the bootloader, which drops the power hold).
    # HDS242S V12: stock's application runs on into flash bank 1 (0x08080000 up), which this tool never writes, so
    # its tail must still be the dump's: the precheck reads bank 1 up to Owon's pages and refuses when it differs.
    rest = OUT / "bank1_before.bin"
    rest_lo, rest_hi = APP_END, OWON_PAGES
    if not args.no_precheck:
        extra = f"dump_image {{{rest}}} {rest_lo:#x} {rest_hi - rest_lo:#x}\n" if rest_hi > rest_lo else ""
        rest.unlink(missing_ok=True)
        proc = openocd(args.interface,
                       session(args.speed) + f"reading {{ halt; dump_image {{{before}}} {APP_START:#x} {size:#x}\n{extra}}}\n"
                       "let_go\nshutdown\n")
        if proc.returncode or not before.exists() or (extra and not rest.exists()):
            print("FAIL: could not read the app range")
            return 1
        if extra and rest.read_bytes() != full[rest_lo - FLASH:rest_hi - FLASH]:
            print(f"refused: {rest_lo:#010x}-{rest_hi - 1:#010x} (flash bank 1, never written by this tool) differs "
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
    elif rest_hi > rest_lo:
        print("refused on the HDS242S V12 board: bank 1 must be checked against the dump first (no --no-precheck)")
        return 2

    return program_app(args, app)


def program_app(args, data: bytes, check: str = "") -> int:
    """Erase the whole app range, program DATA at its start, verify, reset. CHECK runs first and may refuse."""
    data += b"\xff" * (len(data) % 2)
    OUT.mkdir(parents=True, exist_ok=True)
    after = OUT / "app_after.bin"
    # Erase the app pages in groups and program in chunks, feeding the watchdog in between. A core-only
    # reset (vectreset) clears firmware interrupts (an IRQ into erased flash hung the flash algorithm,
    # 2026-11-29) but leaves GPIO alone, and PA1 is driven high anyway so the board stays powered.
    lines = [session(args.speed) + (check or "reading { halt }"), "hold_power", "reset halt", "hold_power", "reg primask 1",
             "flash probe 0"]
    # By address, not OpenOCD's sector numbers (right only while it reports 2 KB sectors, review P11): without
    # "pad", a range that does not start and end on its sectors is refused, never widened into the per-unit pages
    for a in range(APP_START, APP_END, 16 * PAGE):
        lines.append(f"feed; flash erase_address {a:#x} {min(16 * PAGE, APP_END - a):#x}")
    for off in range(0, len(data), CHUNK):
        part = OUT / f"app_{off:06x}.bin"
        part.write_bytes(data[off:off + CHUNK])
        lines.append(f"feed; flash write_bank 0 {{{part}}} {APP_START - FLASH + off:#x}")
    lines += ["feed", f"dump_image {{{after}}} {APP_START:#x} {len(data):#x}", "reset run", "shutdown"]
    after.unlink(missing_ok=True)
    proc = openocd(args.interface, "\n".join(lines) + "\n")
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


def check_stage0(page: bytes) -> list[str]:
    """Why PAGE (build/stage0.bin or a page image) is not a stage 0 of the current layout, empty if it is: vectors
    inside its page, below its version tag, and a tag of STAGE0_VERSION or later (an older one judges other slot addresses)."""
    why = []
    if not 8 <= len(page) <= STAGE0_SIZE:
        return [f"{len(page)} bytes; a stage 0 is at most one page ({STAGE0_SIZE})"]
    if not _vectors_ok(page, STAGE0_BASE, STAGE0_SIZE):
        why.append("no stage 0 vectors (stack word, and an entry inside its own page)")
    elif struct.unpack_from("<I", page, 4)[0] - 1 >= STAGE0_BASE + STAGE0_TAG_OFF:
        why.append("the entry point lies in or past the version tag")
    tag = struct.unpack_from("<II", page.ljust(STAGE0_SIZE, b"\xff"), STAGE0_TAG_OFF)
    if tag[0] != STAGE0_TAG_MAGIC or tag[1] < STAGE0_VERSION:
        why.append(f"no stage 0 version tag of {STAGE0_VERSION} at page offset {STAGE0_TAG_OFF:#x} "
                   "(a stage 0 of an older layout?)")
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
        if _slot_ok(data[base - STAGE0_BASE:base - STAGE0_BASE + V1_SLOT_SIZE], base) is None:
            return False
    return True


def check_install(data: bytes) -> list[str]:
    """Why DATA is not a complete FreeHDS install image (build/install.bin, layout V3), empty if it is: stage 0
    of STAGE0_VERSION or later whose entry lies in its page, at least one loader slot that stage 0 would start (header,
    vectors, tag, CRC), and the main image with a matching commit record. Bare loaders, bare main images and
    images of the first layout fail."""
    why = []
    if len(data) != COMMIT_PAGE + 16 - STAGE0_BASE:
        return [f"{len(data)} bytes; an install image is {COMMIT_PAGE + 16 - STAGE0_BASE} (stage 0 up to the commit record)"]
    if _is_v1_install(data):
        return ["an install image of the first layout (V1), no longer supported: build the current install.bin "
                "(layout V3; docs/install-recovery.md section 7)"]
    why += [f"stage 0: {w}" for w in check_stage0(data[:STAGE0_SIZE].rstrip(b"\xff") or data[:8])]
    versions = []
    for name, base in (("A", SLOT_A_BASE), ("B", SLOT_B_BASE)):
        v = _slot_ok(data[base - STAGE0_BASE:base - STAGE0_BASE + SLOT_SIZE], base)
        versions.append(v)
        if v is None:
            why.append(f"loader slot {name} is not a valid loader slot")
    if all(v is None for v in versions):
        why.append("no valid loader slot: stage 0 would have nothing to start")
    app_off = APP_BASE - STAGE0_BASE
    magic, length, crc, check = struct.unpack_from("<4I", data, COMMIT_PAGE - STAGE0_BASE)
    app = data[app_off:app_off + length]
    if not (magic == COMMIT_MAGIC and check == ~(magic ^ length ^ crc) & 0xFFFFFFFF and 8 <= length <= APP_MAX
            and _vectors_ok(app, APP_BASE, length) and zlib.crc32(app) == crc):
        why.append("no intact main image with a matching commit record")
    return why


# slots.c's scan_slot on the scope itself, in Tcl so that the check and the write share one halted session: slot_fault says
# why stage 0 would not start the slot at BASE, "" if it would (test_mcuflash.py compares it with _slot_ok)
SLOT_PROCS = f"""set crc_table {{}}
for {{set i 0}} {{$i < 256}} {{incr i}} {{
  set c $i
  for {{set k 0}} {{$k < 8}} {{incr k}} {{ set c [expr {{($c & 1) ? (($c >> 1) ^ 0xEDB88320) : ($c >> 1)}}] }}
  lappend crc_table $c
}}
proc flash_crc {{a n}} {{
  global crc_table
  set c 0xffffffff
  while {{$n > 0}} {{
    feed
    foreach w [read_memory $a 32 512] {{
      for {{set k 0}} {{$k < 4 && $n > 0}} {{incr k; incr n -1}} {{
        set c [expr {{[lindex $crc_table [expr {{($c ^ $w) & 0xff}}]] ^ ($c >> 8)}}]
        set w [expr {{$w >> 8}}]
      }}
    }}
    incr a 2048
  }}
  return [expr {{$c ^ 0xffffffff}}]
}}
proc slot_fault {{base}} {{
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
    page = page.ljust(STAGE0_SIZE, b"\xff")
    words = [struct.unpack_from("<H", page, o)[0] for o in range(0, STAGE0_SIZE, 2)]
    # half-word indexes: the body from offset 8 up, the reset vector (offset 4-7), the stack word's low half, then its
    # high half last: the commit
    order = list(range(4, STAGE0_SIZE // 2)) + [2, 3, 0, 1]
    body_lines = [f"mwh {STAGE0_BASE + 2 * i:#x} {words[i]:#06x}; fmc_wait" for i in order if words[i] != 0xFFFF]
    return (session(speed) + FMC_PROCS + SLOT_PROCS + f"""
reading {{
halt
{CHECK_SLOTS}}}
hold_power
reset halt
hold_power
reg primask 1
feed
fmc_unlock
page_erase {STAGE0_BASE:#x}
mww 0x40022010 0x1
""" + "\n".join(body_lines) + f"""
mww 0x40022010 0; fmc_check program
fmc_lock
feed
dump_image {{{after}}} {STAGE0_BASE:#x} {STAGE0_SIZE:#x}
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
    if version > STAGE0_VERSION:  # it may look for the slots elsewhere: only its own tool knows where
        print(f"refused: {args.image} is a stage 0 of a later layout (tag {version}, this tool knows {STAGE0_VERSION}): "
              "use the mcuflash.py it came with")
        return 2
    OUT.mkdir(parents=True, exist_ok=True)
    after = OUT / "stage0_after.bin"
    after.unlink(missing_ok=True)
    proc = openocd(args.interface, write_stage0_script(page, args.speed, after))
    if re.search(re.escape(NO_SLOT) + r" \(A at \w+: \w", proc.stdout):  # the message, not the script's own text ($a)
        print(f"{NO_SLOT}; nothing was written")
        print("The scope holds another flash layout, or both of its loader slots are erased or damaged: write the whole "
              "build/install.bin with write-app instead (stage 0, both loader slots and the main image together)")
        return 2
    want = page.ljust(STAGE0_SIZE, b"\xff")
    if proc.returncode or not after.exists() or after.read_bytes() != want:
        print("FAIL: the stage 0 page does not match the image; rerun to retry (nothing else was written; the core may be "
              "halted with its power held)")
        return 1
    print(f"PASS: stage 0 page written and verified, sha256 {hashlib.sha256(want).hexdigest()}; reset")
    return 0


def write_app(args) -> int:
    data = Path(args.image).read_bytes()
    problems = check_install(data)
    if problems:
        print(f"refused: {args.image} is not a FreeHDS install image (this repo's "
              "build/install.bin): " + "; ".join(problems))
        print("A bare loader or main image never goes here: update the main image over USB with "
              "tools/oscupdate.py")
        return 2
    return program_app(args, data, CHECK_MODEL)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg", help="OpenOCD interface config")
    ap.add_argument("--speed", type=int, default=500, help="SWD clock in kHz")
    sub = ap.add_subparsers(dest="cmd", required=True)
    st = sub.add_parser("selftest", help="program, verify and erase one blank page")
    st.add_argument("--page", type=lambda s: int(s, 0), default=APP_BASE + APP_MAX - PAGE,
                    help="a blank page; default: the last of the main image's room, below slot A")
    ra = sub.add_parser("restore-app", help="write the app range from a full 512 KB dump")
    ra.add_argument("image")
    ra.add_argument("--force", action="store_true", help="write even if the app range differs from IMAGE")
    ra.add_argument("--no-precheck", action="store_true", help="skip the read-only check (with --force)")
    ws = sub.add_parser("write-stage0", help="rewrite only the stage 0 page from build/stage0.bin")
    ws.add_argument("image", help="FreeHDS build/stage0.bin (or a page image)")
    sub.add_parser("hold-power", help="halt the MCU and drive PA1 (power hold) high; hold the power key first")
    sub.add_parser("resume", help="start a core that a probe or a killed session left halted, where that is safe")
    wa = sub.add_parser("write-app", help="erase the app range and write FreeHDS's install.bin")
    wa.add_argument("image", help="FreeHDS build/install.bin")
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

    if args.page % PAGE or not (APP_START <= args.page and args.page + PAGE <= APP_END):
        print(f"refused: {args.page:#010x} is not a page inside {APP_START:#010x}-{APP_END - 1:#010x}")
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
