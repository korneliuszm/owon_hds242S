#!/usr/bin/env python3
"""HDS25S SPI flashes through the GD32F303 over SWD.

  dump spi0|spi1      read the whole chip twice (size from the JEDEC ID) and compare
  selftest [--sector] on one blank 4 KB sector of the data flash (spi0): program a page, verify, erase, verify
                      blank. The sector must be blank both in the backup and on the chip, so nothing in use changes.

  spi0: data flash (FatFs drive 1:), CS PA4.
  spi1: the FPGA's configuration flash, CS PB12; read only. The stock app sets PB12-15 to floating inputs to
        leave the bus to the FPGA; this tool sets them up and restores them.

Freezes the watchdog, halts the MCU, runs tools/re/spi_xfer.S from RAM and ends, a failure too, with a core-only reset
with PA1 (power hold) driven high: RAM is overwritten, so the stock firmware can't resume (the scope reboots).
"""
import argparse
import hashlib
import re
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import mcuflash  # noqa: E402

OUT = HERE.parents[1] / "out" / "firmware"
CODE, TXBUF, RXBUF, CHUNK = 0x20000000, 0x20000200, 0x20000400, 0x8000
SECTOR, PAGE = 0x1000, 0x100

BUSES = {
    "spi0": dict(spi=0x40013000, gpio=0x40010800, csmask=0x10, name="dataflash", setup="", restore=""),
    "spi1": dict(
        spi=0x40003800, gpio=0x40010C00, csmask=0x1000, name="fpgaflash",
        setup="""set ctl1 [rd32 0x40010C04]
mww 0x4002101C [expr {[rd32 0x4002101C] | 0x4000}]
mww 0x40010C10 0x1000
mww 0x40010C04 [expr {($ctl1 & 0x0000FFFF) | 0xB4B30000}]
""",  # SPI1 clock on; PB12 (CS) high, then push-pull; PB13/15 alternate; PB14 input
        restore="mww 0x40010C04 $ctl1\n",
    ),
}

# Its end is a reset, which needs a firmware to start: refused, before anything is touched, on a scope without one or halted
# in an unfinished write. Halted in this tool's own code (cut short) it goes on, the FPGA's bus floating first
START_OVER = """proc in_spi_code {{}} {{
  set pc [core_reg 15]
  if {{$pc < {code:#x} || $pc >= {end:#x}}} {{ return 0 }}
  foreach have [read_memory {code:#x} 32 3] want {{{words}}} {{ if {{$have != $want}} {{ return 0 }} }}
  return 1
}}
reading {{
  if {{[rd32 $board_app] == 0xffffffff}} {{ error "refused: no firmware on the scope to start again afterwards; write-app or restore-app first" }}
  if {{[core_halted]}} {{
    if {{[in_spi_code]}} {{
      mww 0x40010C04 [expr {{([rd32 0x40010C04] & 0xFFFF) | 0x44440000}}]
    }} elseif {{![may_run]}} {{ error "refused: the scope is halted in an unfinished write; write-app or restore-app first" }}
  }}
}}
"""

PREAMBLE = """halt
hold_power
{setup}load_image {{{binf}}} {code:#x} bin
proc xfer {{tx rxlen}} {{
  feed
  write_memory {txbuf:#x} 8 $tx
  reg r0 {txbuf:#x}; reg r1 [llength $tx]; reg r2 {rxbuf:#x}; reg r3 $rxlen; reg primask 1
  resume {code:#x}; wait_halt 5000
  if {{$rxlen}} {{ return [read_memory {rxbuf:#x} 8 [expr {{$rxlen < 4096 ? $rxlen : 4096}}]] }}
}}
proc addr3 {{a}} {{ return [list [expr {{($a >> 16) & 0xff}}] [expr {{($a >> 8) & 0xff}}] [expr {{$a & 0xff}}]] }}
proc wait_idle {{}} {{
  for {{set i 0}} {{$i < 2000}} {{incr i}} {{ if {{!([lindex [xfer {{5}} 1] 0] & 1)}} return }}
  error "flash stayed busy"
}}
proc all_ff {{bytes}} {{ foreach b $bytes {{ if {{$b != 0xff}} {{ return 0 }} }}; return 1 }}
set id [xfer {{0x9f}} 3]
echo "JEDEC $id"
set n [lindex $id 2]
set ok [expr {{[lindex $id 0] != 0 && [lindex $id 0] != 0xff && $n >= 16 && $n <= 25}}]
set size [expr {{$ok ? (1 << $n) : 0}}]
echo "SIZE $size"
if {{!$ok}} {{ error "no believable flash ID" }}
"""


def script(bus: dict, speed: int, body: str) -> str:
    """BODY between the set-up and the reset; a failure gives the bus back and resets the core as well."""
    binf = assemble(bus)
    pre = PREAMBLE.format(setup=bus["setup"], binf=binf, code=CODE, txbuf=TXBUF, rxbuf=RXBUF)
    start = START_OVER.format(code=CODE, end=TXBUF, words=" ".join(f"{w:#x}" for w in struct.unpack_from("<3I", binf.read_bytes())))
    return (mcuflash.connect(speed, more="cortex_m reset_config vectreset\n") + mcuflash.HOLD_POWER + start + f"""if {{[catch {{
{pre}{body}}} why]}} {{
  catch {{ {bus["restore"].strip()} }}
  if {{[catch {{ hold_power; reset run }}] && [catch {{ hold_power; reset run }} e]}} {{
    echo "THE CORE MAY STILL BE HALTED ($e): switch the scope off and on"
  }}
  error $why
}}
{bus["restore"]}hold_power
reset run
shutdown
""")


def assemble(bus: dict) -> Path:
    obj, binf = OUT / "spi_xfer.o", OUT / "spi_xfer.bin"
    syms = [f"--defsym={k.upper()}={bus[k]:#x}" for k in ("spi", "gpio", "csmask")]
    subprocess.run(["arm-none-eabi-as", *syms, "-o", str(obj), str(HERE / "spi_xfer.S")], check=True)
    subprocess.run(["arm-none-eabi-objcopy", "-O", "binary", str(obj), str(binf)], check=True)
    return binf


def run(interface: str, script: str) -> subprocess.CompletedProcess:
    proc = subprocess.run(["openocd", "-f", interface, "-c", script],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(proc.stdout)
    mcuflash.not_wrong_chip(proc.stdout)
    return proc


def dump(args, bus: dict) -> int:
    passes = [OUT / f"{bus['name']}_a", OUT / f"{bus['name']}_b"]
    body = ""
    for d in passes:
        d.mkdir(parents=True, exist_ok=True)
        for f in d.glob("c_*.bin"):
            f.unlink()
        body += (f"for {{set a 0}} {{$a < $size}} {{incr a {CHUNK:#x}}} {{\n"
                 f"  xfer [concat 3 [addr3 $a]] {CHUNK:#x}\n"
                 f"  dump_image [format {{{d}/c_%06x.bin}} $a] {RXBUF:#x} {CHUNK:#x}\n}}\n")
    proc = run(args.interface, script(bus, args.speed, body))
    s = re.search(r"SIZE (\d+)", proc.stdout)
    size = int(s.group(1)) if s else 0
    if proc.returncode or not size:
        print("FAIL")
        return 1
    images = [b"".join((d / f"c_{a:06x}.bin").read_bytes() for a in range(0, size, CHUNK)) for d in passes]
    if images[0] != images[1]:
        print("FAIL: the two passes differ")
        return 1
    dest = OUT / f"{bus['name']}.bin"
    dest.write_bytes(images[0])
    print(f"{dest} {size} bytes, sha256 {hashlib.sha256(images[0]).hexdigest()}")
    return 0


def selftest(args, bus: dict) -> int:
    backup = (OUT / "dataflash.bin").read_bytes()
    sec = args.sector
    if sec % SECTOR or sec + SECTOR > len(backup) or backup[sec:sec + SECTOR] != b"\xff" * SECTOR:
        print(f"refused: {sec:#x} is not a 4 KB sector that is blank in out/firmware/dataflash.bin")
        return 2
    pattern = [(i * 7 + 0x5A) & 0xFF for i in range(PAGE)]
    pat = " ".join(f"{b:#x}" for b in pattern)
    body = f"""
if {{![all_ff [xfer [concat 3 [addr3 {sec:#x}]] {SECTOR}]]}} {{ error "sector {sec:#x} is no longer blank: not touching it" }}
echo "sector {sec:#x} blank"
xfer {{6}} 0
xfer [concat 2 [addr3 {sec:#x}] {{{pat}}}] 0
wait_idle
set got [xfer [concat 3 [addr3 {sec:#x}]] {PAGE}]
foreach a $got b [list {pat}] {{ if {{$a != $b}} {{ error "readback mismatch after program" }} }}
echo "page programmed and read back OK"
xfer {{6}} 0
xfer [concat 0x20 [addr3 {sec:#x}]] 0
wait_idle
if {{![all_ff [xfer [concat 3 [addr3 {sec:#x}]] {SECTOR}]]}} {{ error "sector not blank after erase" }}
echo "sector erased, blank again: SELFTEST PASS"
"""
    proc = run(args.interface, script(bus, args.speed, body))
    ok = proc.returncode == 0 and "SELFTEST PASS" in proc.stdout
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg", help="OpenOCD interface config")
    ap.add_argument("--speed", type=int, default=500, help="SWD clock in kHz (2000 failed on the J-Link)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("dump", help="read a whole chip twice and compare")
    d.add_argument("bus", choices=BUSES)
    st = sub.add_parser("selftest", help="program and erase one blank sector of the data flash")
    st.add_argument("--sector", type=lambda s: int(s, 0), default=0x7FF000)
    args = ap.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    if args.cmd == "dump":
        return dump(args, BUSES[args.bus])
    return selftest(args, BUSES["spi0"])


if __name__ == "__main__":
    sys.exit(main())
