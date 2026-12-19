#!/usr/bin/env python3
"""Emulates app.elf (Cortex-M4, unicorn) and lists every peripheral and FPGA write it makes; with two ELFs,
compares them. For refactors that must leave hardware behaviour alone (e.g. a driver swap).

    uv run --no-project --with unicorn --with pyelftools tools/regtrace.py OLD.elf [NEW.elf]
        [--flash out/firmware/gd32f303-flash-a.bin] [-v]

Scenarios: "boot" runs reset_handler until the cap (no interrupts, millis stays 0, so it stops in the first
wait on time); "drivers" calls the init functions, keys_tick x20, usb_poll at 1000 ms and board_power_off.
"Effective" writes leave out stores that rewrite a plain register's current value. No hardware is touched.
"""
import argparse
import difflib
import pathlib
import sys

from elftools.elf.elffile import ELFFile
from unicorn import UC_ARCH_ARM, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc, UcError
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_SP

ROOT = pathlib.Path(__file__).resolve().parent.parent
DMA0 = 0x40020000
LCD_DATA, LCD_WRITE = 0x60000000 + (0x01 << 17), 0x60000000 + (0x02 << 17)  # FPGA regs 01 and 02
RET = 0x30000000  # return pad: functions called with LR here stop the run
CFG0_120MHZ = 0x0021040A  # as the bootloader leaves it: PLL from 12 MHz HXTAL x10, APB1 /2
REGS = {
    0x40021000: "RCU_CTL", 0x40021004: "RCU_CFG0", 0x4002100C: "RCU_APB2RST", 0x40021010: "RCU_APB1RST",
    0x40021014: "RCU_AHBEN", 0x40021018: "RCU_APB2EN", 0x4002101C: "RCU_APB1EN", 0x40021024: "RCU_RSTSCK",
    0x4002102C: "RCU_CFG1", 0x40003000: "FWDGT_CTL", 0xA0000000: "EXMC_SNCTL0", 0xA0000004: "EXMC_SNTCFG0",
    0xA0000104: "EXMC_SNWTCFG0", 0xE000E010: "SYST_CTRL", 0xE000E014: "SYST_LOAD", 0xE000E018: "SYST_VAL",
    0xE000ED04: "SCB_ICSR", 0xE000ED08: "SCB_VTOR", 0xE000ED20: "SCB_SHPR3", 0xE000ED88: "SCB_CPACR",
}
for _n, _b in zip("ABCDE", range(0x40010800, 0x40011C00, 0x400)):
    REGS.update({_b: f"GPIO{_n}_CTL0", _b + 4: f"GPIO{_n}_CTL1", _b + 0x10: f"GPIO{_n}_BOP",
                 _b + 0x14: f"GPIO{_n}_BC"})
for _n, _b in (("USART0", 0x40013800), ("USART1", 0x40004400)):
    REGS.update({_b + 4: f"{_n}_DATA", _b + 8: f"{_n}_BAUD", _b + 0xC: f"{_n}_CTL0"})
for _i in range(8):
    REGS.update({0xE000E100 + 4 * _i: f"NVIC_ISER{_i}", 0xE000E180 + 4 * _i: f"NVIC_ICER{_i}",
                 0xE000E280 + 4 * _i: f"NVIC_ICPR{_i}"})
ACTION = {a for a, n in REGS.items() if n.endswith(("_BOP", "_BC", "_DATA", "FWDGT_CTL", "ICSR"))
          or n.startswith(("NVIC_", "SYST_VAL"))}


def name(addr: int) -> str:
    if 0x60000000 <= addr < 0x62000000:
        return f"FPGA[{(addr - 0x60000000) >> 17:02X}]"
    base = addr & ~3
    return REGS.get(base, f"{base:08X}") + (f"+{addr - base}" if addr != base else "")


class Machine:
    def __init__(self, elf_path: pathlib.Path, flash: pathlib.Path | None):
        self.uc = uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        for base, size in ((0x08000000, 0x80000), (0x20000000, 0x10000), (0x40000000, 0x30000),
                           (0x60000000, 0x2000000), (0xA0000000, 0x1000), (0xE0000000, 0x100000),
                           (RET, 0x1000), (0x1FFFF000, 0x1000)):  # last: unique ID, read by usb.c
            uc.mem_map(base, size)
        if flash:
            uc.mem_write(0x08000000, flash.read_bytes())  # the unit's record at 0x0807D800 (scope.c reads it)
        with elf_path.open("rb") as f:
            elf = ELFFile(f)
            for seg in elf.iter_segments():
                if seg["p_type"] == "PT_LOAD" and seg["p_filesz"]:
                    uc.mem_write(seg["p_paddr"], seg.data())
                    uc.mem_write(seg["p_vaddr"], seg.data())  # .data ready for direct calls
            self.sym = {s.name: s["st_value"] for s in elf.get_section_by_name(".symtab").iter_symbols()
                        if s.name and s["st_info"]["type"] in ("STT_FUNC", "STT_OBJECT")}
        w = lambda a, v: uc.mem_write(a, v.to_bytes(4, "little"))
        w(0x40021004, CFG0_120MHZ)
        w(0x40021014, 0x14)
        w(0x40021024, 0x0C000000)
        for b in range(0x40010800, 0x40011C00, 0x400):
            w(b, 0x44444444)
            w(b + 4, 0x44444444)
            w(b + 8, 0xFFFF if b in (0x40011000, 0x40011800) else 0)  # keys idle high, power key low
        w(0x40010C00, 0x44484444)
        w(0x40010804, 0x88844444)
        for b in (0x40013800, 0x40004400):
            w(b, 0xC0)  # STAT0: TBE, TC
        uc.mem_write(0x60000000 + (0x49 << 17), (1).to_bytes(2, "little"))  # FPGA ready
        uc.mem_write(RET, b"\xfe\xe7")
        self.trace = []
        self.dma_pending = False
        self.lcd, self.lcd_frame = bytearray(), b""  # the LCD stream: the frame being sent, the last one complete
        uc.hook_add(UC_HOOK_MEM_WRITE, self._write, begin=0x40000000, end=0xFFFFFFFF)
        uc.hook_add(UC_HOOK_MEM_READ, self._dma_read, begin=DMA0, end=DMA0 + 0x3FF)

    def _dma_read(self, uc, _access, _addr, _size, _value, _data):
        """DMA0 channel 0 as memory to memory: the transfer happens at the first read of a DMA register after the
        enable (a hook runs before its access, so the firmware's poll sees the finished state)."""
        if not self.dma_pending:
            return
        self.dma_pending = False
        rd = lambda a: int.from_bytes(uc.mem_read(a, 4), "little")
        ctl, n, src, dst = rd(DMA0 + 8), rd(DMA0 + 0x0C), rd(DMA0 + 0x10), rd(DMA0 + 0x14)
        pw, mw = 1 << (ctl >> 8 & 3), 1 << (ctl >> 10 & 3)
        for i in range(n):
            data = bytes(uc.mem_read(src + (i * pw if ctl & 0x40 else 0), pw))
            data = (int.from_bytes(data, "little") & ((1 << 8 * mw) - 1)).to_bytes(mw, "little")
            at = dst + (i * mw if ctl & 0x80 else 0)
            if at >= 0x40000000:
                self.trace.append((at, mw, int.from_bytes(data, "little"), int.from_bytes(uc.mem_read(at, mw), "little")))
                self._lcd(at, int.from_bytes(data, "little"))
            uc.mem_write(at, data)
        uc.mem_write(DMA0 + 0x0C, (0).to_bytes(4, "little"))
        uc.mem_write(DMA0, (rd(DMA0) | 2).to_bytes(4, "little"))  # INTF: full transfer finish of channel 0
        uc.mem_write(DMA0 + 8, (ctl & ~1).to_bytes(4, "little"))

    def _lcd(self, addr, value):
        """FPGA reg 01 takes the frame's half-words while reg 02 (LCD_WRITE) is 1, by the CPU or by DMA."""
        if addr == LCD_DATA:
            self.lcd += (value & 0xFFFF).to_bytes(2, "little")
        elif addr == LCD_WRITE:
            if value & 1:
                self.lcd = bytearray()
            else:
                self.lcd_frame = bytes(self.lcd)

    def _write(self, uc, _access, addr, size, value, _data):
        old = int.from_bytes(uc.mem_read(addr, size), "little")
        self.trace.append((addr, size, value & ((1 << 8 * size) - 1), old))
        self._lcd(addr, value)
        if addr == DMA0 + 8 and size == 4 and value & 1:  # channel 0 enabled
            self.dma_pending = True

    def call(self, fn: str, cap: int, args: tuple = (), tick: int = 0) -> int:
        """Runs fn(args); with tick, the millisecond counter advances every `tick` instructions. Returns r0."""
        if fn not in self.sym:
            self.trace.append((0, -1, 0, 0))  # absent from this image (meter_init before the merged image)
            return 0
        uc = self.uc
        uc.reg_write(UC_ARM_REG_SP, 0x20010000)
        uc.reg_write(UC_ARM_REG_LR, RET | 1)
        for i, a in enumerate(args):
            uc.reg_write(UC_ARM_REG_R0 + i, a & 0xFFFFFFFF)
        pc, left = self.sym[fn] | 1, cap
        try:
            while left > 0:
                n = min(left, tick) if tick else left
                uc.emu_start(pc, RET, count=n)
                pc = uc.reg_read(UC_ARM_REG_PC)
                if pc & ~1 == RET:
                    break
                pc |= 1
                left -= n
                if tick:
                    uc.mem_write(self.sym["millis"], (self.millis() + 1).to_bytes(4, "little"))
        except UcError as e:
            self.trace.append((0, 0, 0, 0))
            print(f"  {fn}: {e} at {uc.reg_read(UC_ARM_REG_PC):08X}", file=sys.stderr)
        return uc.reg_read(UC_ARM_REG_R0)

    def millis(self) -> int:
        return int.from_bytes(self.uc.mem_read(self.sym["millis"], 4), "little")

    def note(self, tag: int, value: int) -> None:
        """Puts a returned value or a buffer word into the trace, so the scenarios compare results too."""
        self.trace.append((0xF0000000 + 4 * tag, 4, value & 0xFFFFFFFF, (value ^ 1) & 0xFFFFFFFF))

    def text(self, sym: str, length_sym: str) -> str:
        n = int.from_bytes(self.uc.mem_read(self.sym[length_sym], 4), "little")
        return bytes(self.uc.mem_read(self.sym[sym], min(n, 2048))).decode(errors="replace")


def run(elf: pathlib.Path, flash: pathlib.Path | None, cap: int):
    out = {}
    m = Machine(elf, flash)
    m.call("reset_handler", cap)
    out["boot"] = (m.trace, m.text("ring", "head"))
    m = Machine(elf, flash)
    for fn in ("board_power_hold", "board_watchdog_feed", "log_init", "keys_init", "board_tick_start",
               "fpga_bus_init", "meter_init", "usb_init"):
        m.call(fn, 2_000_000)
    for _ in range(20):
        m.call("keys_tick", 100_000)
    m.call("board_power_key", 1000)
    m.uc.mem_write(m.sym["millis"], (1000).to_bytes(4, "little"))
    m.call("usb_poll", 100_000)
    m.call("board_power_off", 200)
    out["drivers"] = (m.trace, "")
    out["scope"] = (scope_scenario(Machine(elf, flash)).trace, "")
    out["ui"] = (ui_scenario(Machine(elf, flash)).trace, "")
    return out


def ui_scenario(m: "Machine") -> "Machine":
    """The three screens through modes_draw() and key presses (menus, number editing, meter functions, generator
    shapes): the CRC of the last frame sent to the FPGA after every step, plus every FPGA, LCD and U15 write."""
    import zlib
    fp = lambda reg, v: m.uc.mem_write(0x60000000 + (reg << 17), v.to_bytes(2, "little"))
    for fn in ("board_power_hold", "log_init", "board_tick_start", "fpga_bus_init", "lcd_init", "scope_init",
               "gen_init", "meter_init"):
        m.call(fn, 20_000_000, tick=20000)
    m.uc.mem_write(BUF, b"T\0")
    fp(0x3B, 1)
    fp(0x62, 0x30)
    fp(0x63, 0xFFD0)
    now = [1000]

    def step(fn, *a):
        now[0] += 250
        m.uc.mem_write(m.sym["millis"], now[0].to_bytes(4, "little"))
        m.call(fn, 20_000_000, (*a, now[0]) if fn != "modes_draw" else (now[0],), tick=50000)
        if "lcd_poll" in m.sym:  # images that send the frame by DMA: the main loop's poll ends the transfer
            m.call("lcd_poll", 1_000_000, tick=50000)
        m.note(4, zlib.crc32(m.lcd_frame))  # the frame as streamed: images with a frame buffer and without compare

    m.call("modes_init", 20_000_000, (0, BUF), tick=20000)
    keys = {0: [1, 2, 3, 4, 14, 14, 13, 11, 12, 7, 8, 5], 1: [1, 2, 3, 4, 14, 11, 5], 2: [1, 2, 3, 14, 11, 4, 5]}
    for screen, ks in keys.items():  # scope, meter, generator: the last key (Mode) goes to the next screen
        step("modes_draw")
        for k in ks:
            step("modes_key", k)
            if k == 5 and "modes_key_release" in m.sym:  # Mode acts at its release, the meter's hold opens the generator
                step("modes_key_hold", k) if screen == 1 else step("modes_key_release", k, 0)
            step("modes_draw")
            step("modes_draw")
    return m


BUF = 0x2000EA00  # scratch for results, above the image's statics and below the stack


def scope_scenario(m: "Machine") -> "Machine":
    """scope.c on plain-memory FPGA registers, with the clock running: setup, ranges, timebases, trigger,
    position, run/stop, the polls and the readouts. Every FPGA write, every return value and result buffer counts."""
    fp = lambda reg, v: m.uc.mem_write(0x60000000 + (reg << 17), v.to_bytes(2, "little"))
    for fn in ("board_power_hold", "log_init", "board_tick_start", "fpga_bus_init"):
        m.call(fn, 2_000_000)
    fp(0x3B, 1)  # readout ready
    fp(0x3E, 1)
    fp(0x62, 0x30)
    fp(0x63, 0xFFD0)
    returns = {"scope_set_timebase", "scope_set_display", "scope_set_range_ch", "scope_set_source", "scope_set_pos",
               "scope_set_hoff", "scope_hoff_step", "scope_read_screen"}  # the others return void

    def c(fn, *a, n=3_000_000):
        r = m.call(fn, n, a, tick=20000)
        if fn in returns:
            m.note(0, r & 0xFF if fn != "scope_read_screen" else r)
    c("scope_init", n=20_000_000)
    for tb in range(0, 35, 2):
        c("scope_set_timebase", tb)
        c("scope_poll")
    c("scope_set_display", 2, 1)
    for ch in (1, 2):
        for r in (0, 3, 4, 5, 9, 2):
            c("scope_set_range_ch", ch, r)
            c("scope_set_pos", ch, 10 * r - 20)
            c("scope_poll")
        c("scope_set_probe", ch, 10)
    for sweep in (1, 2, 0):
        c("scope_set_sweep", sweep)
    for uv in (0, 1_000_000, -2_500_000, 123_456):
        c("scope_set_trigger_uv", uv, uv >> 32)
    for ac in (1, 0):
        c("scope_set_coupling", ac)
    c("scope_set_source", 2)
    c("scope_set_source", 1)
    c("scope_set_edge", 1)
    for h in (0, 50, -50, 700):
        c("scope_set_hoff", h)
    c("scope_hoff_step", 3)
    c("scope_run", 0)
    c("scope_run", 1)
    c("scope_resume", 1)
    for ch in (1, 2):
        c("scope_measure", ch, BUF)
        for i in range(0, 0x80, 4):
            m.note(1, int.from_bytes(m.uc.mem_read(BUF + i, 4), "little"))
        c("scope_read_screen", ch, BUF + 0x100, 600)
        for i in range(0, 600, 4):
            m.note(2, int.from_bytes(m.uc.mem_read(BUF + 0x100 + i, 4), "little"))
    c("scope_window", BUF)
    for i in range(0, 0x20, 4):
        m.note(3, int.from_bytes(m.uc.mem_read(BUF + i, 4), "little"))
    return m


def lines(trace, effective: bool, fpga_only: bool = False) -> list[str]:
    res, prev = [], None
    for addr, size, val, old in trace:
        if fpga_only and not (0x60000000 <= addr < 0x62000000 or addr >= 0xF0000000):
            continue  # a change that adds peripheral writes (DMA): what the FPGA and the notes see must stay equal
        if (addr, size, val) == prev:
            continue  # repeats in a loop (watchdog feeds, polls): the count depends on code speed
        prev = (addr, size, val)
        if effective and addr & ~3 not in ACTION and not 0x60000000 <= addr < 0x62000000 and val == old:
            continue
        res.append(f"{name(addr):16} {val:0{2 * size}X}" if size > 0 else
                   "<function not linked>" if size else "<emulation error>")
    return res


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("elf", type=pathlib.Path, nargs="+")
    ap.add_argument("--flash", type=pathlib.Path,
                    default=ROOT / "out/firmware/gd32f303-flash-a.bin")
    ap.add_argument("--cap", type=int, default=20_000_000, help="instructions for the boot scenario")
    ap.add_argument("-v", action="store_true", help="print the traces")
    ap.add_argument("--fpga-only", action="store_true",
                    help="compare only FPGA writes (the LCD stream included) and the notes (frame CRCs, results)")
    args = ap.parse_args()
    flash = args.flash if args.flash.exists() else None
    runs = [run(e, flash, args.cap) for e in args.elf]
    bad = 0
    for sc in runs[0]:
        for eff in (False, True):
            ls = [lines(r[sc][0], eff, args.fpga_only) for r in runs]
            kind = "effective" if eff else "all"
            print(f"{sc}, {kind} writes: " + ", ".join(str(len(x)) for x in ls))
            if args.v or len(ls) == 1:
                print("\n".join("  " + x for x in ls[0]))
            if len(ls) == 2 and ls[0] != ls[1]:
                bad += eff
                for d in difflib.unified_diff(ls[0], ls[1], "old", "new", n=2, lineterm=""):
                    print("  " + d)
        logs = [r[sc][1] for r in runs]
        if logs[0]:
            print(f"{sc} log ({'same' if len(set(logs)) == 1 else 'DIFFERS'}):")
            for lg in logs if len(set(logs)) > 1 else logs[:1]:
                print("".join("  " + x + "\n" for x in lg.splitlines()), end="")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
