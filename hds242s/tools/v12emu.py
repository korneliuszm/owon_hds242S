#!/usr/bin/env python3
"""HDS242S V12.1 port of FreeHDS tools/re/fpgaemu.py (GPL-3). Run the stock HDS242S app (V12.1.0) in Unicorn and log every FPGA register access. No hardware.

    uv run --no-project --with unicorn python tools/re/fpgaemu.py boot [-o out/firmware/emu-boot.log] [--frames DIR]

    uv run --no-project --with unicorn python tools/re/fpgaemu.py scpi ":HORizontal:SCALe 2.0ms" ...
    uv run --no-project --with unicorn python tools/re/fpgaemu.py keys 18 16       # key numbers: bringup-notes.md
    uv run --no-project --with unicorn python tools/re/fpgaemu.py call 0x0802EA3C  # one function (r0.. follow)
    uv run --no-project --with unicorn python tools/re/fpgaemu.py idle             # the main loop, unprompted
(--no-project: a plain `uv run` here would sync the repo's .venv and leave a uv.lock at the root.)

What is modelled (everything else is plain RAM that reads back what was written):
  - flash image at 0x08000000, 64 KB RAM, start at the app's reset vector (0x0800C800); the core is
    Unicorn's default Thumb-2 core with the FPU on, not a Cortex-M: interrupt handlers are called as
    functions between translated blocks, with the whole CPU context saved around them;
  - EXMC window 0x60000000: register index = (addr >> 17) & 0xFF; reads come from fpgamodel.Fpga (a few
    assumed answers), every access is logged with the calling address;
  - SysTick every --tick blocks (so "t=" in the log is a tick count, not real milliseconds), the USART0
    receive interrupt for SCPI text, keys by forcing the scan result (0x200000C8), power key released;
  - SPI0 data flash from out/firmware/dataflash.bin (read, program and erase, in memory only), so FatFs
    mounts and 1:/system/table.bin loads; SPI1 from fpgaflash.bin when present;
  - RCU/PMU ready bits, ADC0 (battery) and FMC status; the busy-wait delay (0x08040A90) returns at once.
Not modelled: the meter chip on USART1 (mode switches wait for it), USB, the FPGA's behaviour.

Output: one line per access, "W reg value at site t=tick" (R = read, G = GPIO lines PA1, PB5-PB9, PD3, PD6),
repeats and long value streams collapsed; `--frames DIR` writes each LCD frame as a PNG. The boot state is
cached in out/firmware/emu-boot.snap: run `boot` again after changing this file or fpgamodel.py.
Unicorn is GPL-2.0: fetched by uv, never vendored. Logs hold Owon-derived data: keep them in out/.
"""
import argparse
import pickle
import struct
import sys
import zlib
from pathlib import Path

from unicorn import (UC_ARCH_ARM, UC_HOOK_BLOCK, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_UNMAPPED,
                     UC_HOOK_MEM_WRITE, UC_MODE_THUMB, Uc, UcError)
from unicorn.arm_const import (UC_ARM_REG_C1_C0_2, UC_ARM_REG_CPSR, UC_ARM_REG_D0, UC_ARM_REG_FPEXC, UC_ARM_REG_FPSCR,
                               UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                               UC_ARM_REG_R3, UC_ARM_REG_R12, UC_ARM_REG_SP)

SAVED = list(range(UC_ARM_REG_R0, UC_ARM_REG_R12 + 1)) + list(range(UC_ARM_REG_D0, UC_ARM_REG_D0 + 16)) + \
    [UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_CPSR, UC_ARM_REG_FPSCR]

sys.path.insert(0, str(Path(__file__).resolve().parent))
from fpgamodel import Fpga  # noqa: E402

HERE = Path(__file__).resolve().parents[2]
import os
FW = Path(os.environ.get("HDS_FW", HERE / "out" / "firmware"))
FLASH, APP, RAM = 0x08000000, 0x0800D000, 0x20000000
FLASH_SIZE, RAM_SIZE = 0x100000, 0x18000
MAGIC = 0x08008900  # erased flash between bootloader and app: calls return here
SYSTICK, USART0_IRQ = 0x0802289E, 0x0802443C
BUSY_DELAY = int(os.environ.get("HDS_DELAY", "0x08008A00"), 16)  # V12: to be found
MAIN_LOOP = int(os.environ.get("HDS_MAIN", "0x08008B00"), 16)  # V12: to be found
ACC_LO, ACC_HI = 0x08016EEE, 0x08016F80  # the register accessors: log their caller instead
KEYCODES = [0x37B, 0x3BB, 0x3DB, 0x3EB, 0x377, 0x3B7, 0x3D7, 0x3E7, 0x2FF, 0x1FF, 0x3BE, 0x3BD, 0x37E, 0x3DE,
            0x3EE, 0x3ED, 0x37D, 0x3DD]  # keys 1-18 (bringup-notes.md)
STOCK_PALETTE = [0x3A0C, 0x10A3, 0xFF20, 0x6E3E, 0x07E0, 0xCE9B, 0xF8E0, 0x4A69, 0x2187, 0x7431, 0xFBE4, 0x17DE, 0xB9F7,
                 0x9CD3]  # written to regs 0xC0-0xCD at the end of boot (0x0802F1A8)
KEY_RESULT = 0x200000C8  # the scan's 10-bit result, rewritten every 20 ms by the SysTick handler


class SpiFlash:
    """25-series flash: read, JEDEC ID, status, write enable, page program, sector/block erase."""

    def __init__(self, image, jedec):
        self.mem, self.jedec = bytearray(image), jedec
        self.cmd, self.out = [], 0xFF
        self.dirty = False

    def select(self, on):
        if not on and self.cmd:
            c = self.cmd
            if c[0] == 0x02 and len(c) > 4:
                a = c[1] << 16 | c[2] << 8 | c[3]
                for i, b in enumerate(c[4:]):
                    self.mem[(a & ~0xFF) | ((a + i) & 0xFF)] &= b
                self.dirty = True
            elif c[0] in (0x20, 0xD8, 0x52) and len(c) == 4:
                n = 0x1000 if c[0] == 0x20 else 0x10000 if c[0] == 0xD8 else 0x8000
                a = (c[1] << 16 | c[2] << 8 | c[3]) & ~(n - 1)
                self.mem[a:a + n] = b"\xFF" * n
                self.dirty = True
        self.cmd = []

    def xfer(self, b):
        c = self.cmd
        c.append(b)
        n = len(c)
        self.out = 0xFF
        if c[0] == 0x9F and n > 1:
            self.out = self.jedec[(n - 2) % 3]
        elif c[0] in (0x90, 0xAB) and n > 4:
            self.out = (self.jedec[0], self.jedec[2] - 1)[(n - 5) % 2]
        elif c[0] == 0x05 and n > 1:
            self.out = 0x00
        elif c[0] == 0x03 and n > 4:
            a = (c[1] << 16 | c[2] << 8 | c[3]) + n - 5
            self.out = self.mem[a % len(self.mem)]
        elif c[0] == 0x0B and n > 5:
            a = (c[1] << 16 | c[2] << 8 | c[3]) + n - 6
            self.out = self.mem[a % len(self.mem)]
        if c[0] == 0x03 and n > 64:
            del c[4:n - 1]  # keep the list short; address advances below
            a = (c[1] << 16 | c[2] << 8 | c[3]) + n - 5
            c[1:4] = [(a >> 16) & 0xFF, (a >> 8) & 0xFF, a & 0xFF]


class Emu:
    def __init__(self, tick=3000, verbose=False, frames=None):
        self.verbose, self.frames_dir = verbose, frames
        self.tick_blocks, self.blocks, self.ticks = tick, 0, 0
        self.next_tick, self.until, self.want = 1 << 62, 0, None
        self.log, self.uart_tx, self.frame, self.nframes = [], bytearray(), [], 0
        self.fpga = Fpga()
        self.gpio_out = {}
        self.special = {}  # PRIMASK, BASEPRI, CONTROL... for the M-profile msr/mrs above
        self.rx_byte = None
        self.key_code = 0x3FF
        self.stop_reason = None
        self.adc = 0xD00  # battery: 0xC00 shows "Low Battery"
        img = Path(os.environ["HDS_IMAGE"]).read_bytes() if os.environ.get("HDS_IMAGE") else \
            (FW / "hds242s_v12.1_mcu_flash.bin").read_bytes()
        if os.environ.get("HDS_IMAGE"):  # another program at APP (FreeHDS): its own SysTick and USART0 handlers
            global SYSTICK, USART0_IRQ
            SYSTICK = struct.unpack_from("<I", img, APP - FLASH + 15 * 4)[0] & ~1
            USART0_IRQ = struct.unpack_from("<I", img, APP - FLASH + (16 + 37) * 4)[0] & ~1
        df = FW / "dataflash.bin"
        self.spi0 = SpiFlash(df.read_bytes() if df.exists() else b"\xFF" * 0x800000, (0xC8, 0x40, 0x17))
        ff = FW / "hds242s_v12.1_fpga_flash.bin"
        self.spi1 = SpiFlash(ff.read_bytes() if ff.exists() else b"\xFF" * 0x200000, (0xC8, 0x40, 0x15))
        uc = self.uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
        uc.mem_map(FLASH, FLASH_SIZE)
        uc.mem_write(FLASH, img)
        uc.mem_map(RAM, RAM_SIZE)
        uc.mem_map(0x40000000, 0x30000)
        uc.mem_map(0x60000000, 0x2000000)
        uc.mem_map(0xA0000000, 0x1000)
        uc.mem_map(0xE0000000, 0x100000)
        uc.mem_map(0x1FFFF000, 0x1000)
        uc.mem_write(0x1FFFF7E0, struct.pack("<H", 0x200))
        uc.mem_write(0x1FFFF800, bytes.fromhex("a55affff"))
        uc.reg_write(UC_ARM_REG_C1_C0_2, 0xF << 20)  # FPU on (A-profile core running Thumb-2)
        uc.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
        uc.hook_add(UC_HOOK_MEM_READ, self.fpga_read, begin=0x60000000, end=0x61FFFFFF)
        uc.hook_add(UC_HOOK_MEM_WRITE, self.fpga_write, begin=0x60000000, end=0x61FFFFFF)
        uc.hook_add(UC_HOOK_MEM_READ, self.per_read, begin=0x40000000, end=0x4002FFFF)
        uc.hook_add(UC_HOOK_MEM_WRITE, self.per_write, begin=0x40000000, end=0x4002FFFF)
        uc.hook_add(UC_HOOK_MEM_WRITE, self.scs_write, begin=0xE000E000, end=0xE000EFFF)
        uc.hook_add(UC_HOOK_MEM_UNMAPPED, self.unmapped)
        uc.hook_add(UC_HOOK_BLOCK, self.block)
        uc.hook_add(UC_HOOK_CODE, self.skip_delay, begin=BUSY_DELAY, end=BUSY_DELAY)
        sp, pc = struct.unpack_from("<II", img, APP - FLASH)
        uc.reg_write(UC_ARM_REG_SP, sp)
        self.pc = pc

    # ---- hooks -------------------------------------------------------------------------------------
    def site(self):
        pc = self.uc.reg_read(UC_ARM_REG_PC)
        if ACC_LO <= pc < ACC_HI:
            return (self.uc.reg_read(UC_ARM_REG_LR) & ~1) - 4
        return pc

    def add(self, rw, reg, val, site):
        self.log.append((rw, reg, val, site, self.ticks))
        if self.verbose:
            print("%s %02X %04X %08X" % (rw, reg, val, site), flush=True)

    def fpga_read(self, uc, access, addr, size, value, data):
        reg = (addr >> 17) & 0xFF
        site = self.site()
        v = self.fpga.read(reg, site) & 0xFFFF
        uc.mem_write(addr & ~1, struct.pack("<H", v))
        self.add("R", reg, v, site)

    def fpga_write(self, uc, access, addr, size, value, data):
        reg = (addr >> 17) & 0xFF
        value &= 0xFFFF
        if reg == 1:
            self.frame.append(value)
            if len(self.frame) > 1:
                return  # one log entry per frame
        elif reg == 2 and value == 0 and self.frame:
            self.save_frame()
        self.fpga.write(reg, value)
        self.add("W", reg, value, self.site())

    def per_read(self, uc, access, addr, size, value, data):
        base, off = addr & ~0x3FF, addr & 0x3FF
        v = None
        cur = struct.unpack("<I", uc.mem_read(addr & ~3, 4))[0]
        if base == 0x40021000:  # RCU
            if off == 0x00:
                v = cur | 2 | (cur & 0x10000) << 1 | (cur & 0x1000000) << 1
            elif off == 0x04:
                v = (cur & ~0xC) | (cur & 3) << 2
            elif off == 0x24:
                v = cur | 2
        elif base == 0x40007000 and off == 0x04:  # PMU_CS
            v = 0x34000
        elif base in (0x40013800, 0x40004400) and off == 0x00:  # USART STAT
            v = 0xC0 | (0x20 if base == 0x40013800 and self.rx_byte is not None else 0)
        elif base == 0x40013800 and off == 0x04:
            v, self.rx_byte = (self.rx_byte or 0), None
        elif base in (0x40013000, 0x40003800):  # SPI0, SPI1
            if off == 0x08:
                v = 3
            elif off == 0x0C:
                v = (self.spi0 if base == 0x40013000 else self.spi1).out
        elif base == 0x40012400:  # ADC0
            if off == 0x00:
                v = cur | 6  # EOC, EOIC
            elif off == 0x08:
                v = cur & ~0xC
            elif 0x3C <= off <= 0x4C:
                v = self.adc
        elif base == 0x40022000 and off == 0x0C:  # FMC_STAT
            v = 0x20
        elif off == 0x08 and base in (0x40010800, 0x40010C00, 0x40011000, 0x40011400, 0x40011800):  # GPIO ISTAT
            v = self.gpio_in(base)
        if v is not None:
            uc.mem_write(addr & ~3, struct.pack("<I", v & 0xFFFFFFFF))

    def gpio_in(self, base):
        out = self.gpio_out.get(base, 0)
        if base == 0x40010800:
            return out & ~1  # PA0 power key released
        if base == 0x40010C00:
            return out | 1
        return 0xFFFF  # key matrix: KEY_RESULT is forced instead of modelling the scan

    def per_write(self, uc, access, addr, size, value, data):
        base, off = addr & ~0x3FF, addr & 0x3FF
        if base in (0x40010800, 0x40010C00, 0x40011000, 0x40011400, 0x40011800):
            o = self.gpio_out.get(base, 0)
            n = value & 0xFFFF if off == 0x0C else (o | (value & 0xFFFF)) & ~(value >> 16) if off == 0x10 else \
                o & ~value if off == 0x14 else o
            if n != o:
                self.gpio_out[base] = n
                d = o ^ n
                if base == 0x40010800 and d & 0x10:
                    self.spi0.select(not n & 0x10)
                if base == 0x40010C00 and d & 0x1000:
                    self.spi1.select(not n & 0x1000)
                keep = {0x40010800: 0x0002, 0x40010C00: 0x03E0, 0x40011400: 0x0048}.get(base, 0)
                if d & keep:  # power hold, meter/front-end lines: put them in the log beside the FPGA writes
                    self.log.append(("G", (base >> 10) & 0xF, n & keep, uc.reg_read(UC_ARM_REG_PC), self.ticks))
        elif base == 0x40013000 and off == 0x0C:
            self.spi0.xfer(value & 0xFF)
        elif base == 0x40003800 and off == 0x0C:
            self.spi1.xfer(value & 0xFF)
        elif base == 0x40013800 and off == 0x04:
            self.uart_tx.append(value & 0xFF)

    def scs_write(self, uc, access, addr, size, value, data):
        if addr == 0xE000ED0C and value >> 16 == 0x05FA and value & 5:
            self.stop_reason = "software reset"
            uc.emu_stop()

    def unmapped(self, uc, access, addr, size, value, data):
        self.stop_reason = "unmapped access %08X at pc %08X" % (addr, uc.reg_read(UC_ARM_REG_PC))
        return False

    def block(self, uc, addr, size, data):
        self.blocks += 1
        if self.blocks >= self.next_tick:
            self.want = "tick"
            uc.emu_stop()
        elif addr == self.until:
            self.want = "until"
            uc.emu_stop()

    def skip_delay(self, uc, addr, size, data):
        uc.reg_write(UC_ARM_REG_R0, 0)

    # ---- running -----------------------------------------------------------------------------------
    def call_irq(self, handler):
        """Run an interrupt handler as a nested call: whole CPU context saved and restored around it."""
        uc = self.uc
        ctx = uc.context_save()
        sp = (uc.reg_read(UC_ARM_REG_SP) - 0x40) & ~7
        uc.reg_write(UC_ARM_REG_SP, sp)
        uc.reg_write(UC_ARM_REG_LR, MAGIC | 1)
        uc.reg_write(UC_ARM_REG_CPSR, (uc.reg_read(UC_ARM_REG_CPSR) & ~0x0600FC00) | 0x20)
        saved = self.next_tick, self.until
        self.next_tick, self.until = 1 << 62, MAGIC
        self.want = None
        start = handler | 1
        while True:
            try:
                uc.emu_start(start, MAGIC)
                break
            except UcError:
                pc = uc.reg_read(UC_ARM_REG_PC)
                if not self.m_profile_insn(pc):
                    raise
                start = (pc + 4) | 1
        self.next_tick, self.until = saved
        uc.context_restore(ctx)

    def m_profile_insn(self, pc):
        """Do an M-profile msr/mrs of a special register at pc (not in Unicorn's A core): MSP is SP, PRIMASK,
        BASEPRI, CONTROL... are kept in self.special. True if it was one."""
        uc = self.uc
        hw1, hw2 = struct.unpack("<HH", uc.mem_read(pc, 4))
        if (hw1 & 0xFFF0) == 0xF380 and (hw2 & 0xFF00) == 0x8800:  # msr <sysm>, rn
            v = uc.reg_read(UC_ARM_REG_R0 + (hw1 & 0xF))
            if hw2 & 0xFF == 0x08:
                uc.reg_write(UC_ARM_REG_SP, v)
            else:
                self.special[hw2 & 0xFF] = v
            return True
        if hw1 == 0xF3EF and (hw2 & 0xF000) == 0x8000:  # mrs rd, <sysm>
            sysm, rd = hw2 & 0xFF, (hw2 >> 8) & 0xF
            uc.reg_write(UC_ARM_REG_R0 + rd, uc.reg_read(UC_ARM_REG_SP) if sysm == 0x08 else self.special.get(sysm, 0))
            return True
        return False

    def vector(self, n, stock):
        """The handler for exception n: stock's address, or with HDS_IMAGE from the table VTOR points at."""
        if not os.environ.get("HDS_IMAGE"):
            return stock
        if n == 15 and (struct.unpack("<I", self.uc.mem_read(0xE000E010, 4))[0] & 3) != 3:
            return None  # SysTick not counting with its interrupt on yet
        vtor = struct.unpack("<I", self.uc.mem_read(0xE000ED08, 4))[0] or APP
        return struct.unpack("<I", self.uc.mem_read(vtor + 4 * n, 4))[0] & ~1

    def run(self, max_ticks, until=None, idle_ticks=None):
        """Run until `until` is reached, max_ticks pass, or no FPGA/UART activity for idle_ticks."""
        uc = self.uc
        self.until = until or 0
        end = self.ticks + max_ticks
        last, last_len = self.ticks, len(self.log)
        self.next_tick = self.blocks + self.tick_blocks
        while self.ticks < end and not self.stop_reason:
            self.want = None
            try:
                uc.emu_start(self.pc | 1, 0xFFFFFFFE)
            except UcError as e:
                pc = uc.reg_read(UC_ARM_REG_PC)
                hw1, hw2 = struct.unpack("<HH", uc.mem_read(pc, 4))
                if self.m_profile_insn(pc):
                    self.pc = pc + 4
                    continue
                self.stop_reason = self.stop_reason or "%s at pc %08X" % (e, pc)
                break
            self.pc = uc.reg_read(UC_ARM_REG_PC)
            if self.want == "until":
                return "until"
            if self.want == "tick":
                self.ticks += 1
                self.next_tick = self.blocks + self.tick_blocks
                h = self.vector(15, SYSTICK)
                if h is not None:
                    self.call_irq(h)
                if self.key_code is not None and self.force_key:
                    uc.mem_write(KEY_RESULT, struct.pack("<H", self.key_code))
                if len(self.log) != last_len:
                    last, last_len = self.ticks, len(self.log)
                elif idle_ticks and self.ticks - last >= idle_ticks:
                    return "idle"
            elif self.want is None and not self.stop_reason:
                self.stop_reason = "emulation stopped at pc %08X" % self.pc
        return self.stop_reason or "ticks"

    force_key = False

    def boot(self, max_ticks=400000):
        r = self.run(max_ticks, until=MAIN_LOOP)
        if r != "until":
            raise SystemExit("boot did not reach the main loop: %s (pc %08X, %d ticks)" % (r, self.pc, self.ticks))

    def scpi(self, text, settle=30):
        """Feed one SCPI line through the USART0 receive interrupt, then let the main loop run."""
        for ch in text.encode() + b"\n":
            self.rx_byte = ch
            self.call_irq(self.vector(16 + 37, USART0_IRQ))
        return self.settle(settle)

    def key(self, number, settle=30):
        """Press and release key 1-18: the scan result is forced for 3 scans, then idle."""
        self.force_key, self.key_code = True, KEYCODES[number - 1]
        self.run(70)
        self.key_code = 0x3FF
        self.run(70)
        self.force_key = False
        return self.settle(settle)

    def settle(self, n):
        return self.run(n * 20)

    def call(self, addr, *args):
        """Call a firmware function from the main loop's context."""
        uc = self.uc
        ctx = uc.context_save()
        for r, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            uc.reg_write(r, v & 0xFFFFFFFF)
        uc.reg_write(UC_ARM_REG_SP, (uc.reg_read(UC_ARM_REG_SP) - 0x100) & ~7)
        uc.reg_write(UC_ARM_REG_LR, MAGIC | 1)
        pc = self.pc
        self.pc = addr
        r = self.run(200000, until=MAGIC)
        ret = uc.reg_read(UC_ARM_REG_R0)
        uc.context_restore(ctx)
        self.pc = pc
        return r, ret

    # ---- state -------------------------------------------------------------------------------------
    def snapshot(self):
        uc = self.uc
        regs = [uc.reg_read(r) for r in SAVED]
        return pickle.dumps({
            "ram": bytes(uc.mem_read(RAM, RAM_SIZE)), "per": bytes(uc.mem_read(0x40000000, 0x30000)),
            "scs": bytes(uc.mem_read(0xE000E000, 0x1000)), "exmc": bytes(uc.mem_read(0xA0000000, 0x1000)),
            "flash": zlib.compress(bytes(uc.mem_read(FLASH, FLASH_SIZE))), "ctx": None, "pc": self.pc,
            "regs": regs, "gpio": self.gpio_out, "fpga": self.fpga, "spi0": zlib.compress(bytes(self.spi0.mem)),
            "ticks": self.ticks, "log": self.log, "nframes": self.nframes})

    def restore(self, blob):
        uc, s = self.uc, pickle.loads(blob)
        uc.mem_write(RAM, s["ram"])
        uc.mem_write(0x40000000, s["per"])
        uc.mem_write(0xE000E000, s["scs"])
        uc.mem_write(0xA0000000, s["exmc"])
        uc.mem_write(FLASH, zlib.decompress(s["flash"]))
        for r, v in zip(SAVED, s["regs"]):
            uc.reg_write(r, v)
        self.pc, self.gpio_out, self.fpga, self.ticks = s["pc"], s["gpio"], s["fpga"], s["ticks"]
        self.spi0.mem = bytearray(zlib.decompress(s["spi0"]))
        self.log, self.nframes = s["log"], s["nframes"]

    def rd(self, addr, n=4):
        return bytes(self.uc.mem_read(addr, n))

    def rd32(self, addr):
        return struct.unpack("<I", self.rd(addr))[0]

    def save_frame(self):
        self.nframes += 1
        words, self.frame = self.frame, []
        if not self.frames_dir or len(words) != 19200:
            return
        pal = [self.fpga.regs.get(0xC0 + i, STOCK_PALETTE[i]) for i in range(14)] + [0x0000, 0xFFFF]
        px = []
        for w in words:
            px += [(w >> 4) & 15, w & 15, (w >> 12) & 15, (w >> 8) & 15]
        rows = []
        for y in range(240):
            row = bytearray([0])
            for p in px[y * 320:(y + 1) * 320]:
                c = pal[p]
                row += bytes(((c >> 11) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31))
            rows.append(bytes(row))
        raw = zlib.compress(b"".join(rows))

        def chunk(t, d):
            return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
        png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 320, 240, 8, 2, 0, 0, 0)) + \
            chunk(b"IDAT", raw) + chunk(b"IEND", b"")
        Path(self.frames_dir).mkdir(parents=True, exist_ok=True)
        (Path(self.frames_dir) / ("frame%04d.png" % self.nframes)).write_bytes(png)


def fmt_log(log, start=0):
    """Text lines for log entries from `start`. Runs are collapsed: the same access repeated ("x3"), and
    more than 8 accesses of one register from one site with changing values ("N values", first 6 shown)."""
    out, i = [], start
    while i < len(log):
        rw, reg, val, site, tick = log[i]
        j = i
        while j + 1 < len(log) and log[j + 1][:2] == (rw, reg) and log[j + 1][3] == site:
            j += 1
        n = j - i + 1
        same = all(e[2] == val for e in log[i:j + 1])
        if rw == "G":
            out.append("G  port %s lines %04X  at %08X  t=%d" % ("ABCDE"[reg - 2], val, site, tick))
            j = i
        elif rw == "W" and reg == 1:
            out.append("W  01  (LCD frame, 19200 values)  at %08X  t=%d" % (site, tick))
            j = i
        elif same or n > 8:
            what = "%04X%s" % (val, "  x%d" % n if n > 1 else "") if same else \
                "(%d values: %s ...)" % (n, " ".join("%04X" % e[2] for e in log[i:i + 6]))
            out.append("%s  %02X  %s  at %08X  t=%d" % (rw, reg, what, site, tick))
        else:
            out.append("%s  %02X  %04X  at %08X  t=%d" % (rw, reg, val, site, tick))
            j = i
        i = j + 1
    return out


def booted(args):
    """An emulator at the main loop, from the cached snapshot when there is one."""
    emu = Emu(tick=args.tick, verbose=args.verbose, frames=args.frames)
    snap = FW / "emu-boot.snap"
    if snap.exists() and not args.fresh:
        emu.restore(snap.read_bytes())
    else:
        emu.boot()
        snap.write_bytes(emu.snapshot())
    return emu


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("cmd", choices=["boot", "scpi", "keys", "call", "idle"])
    p.add_argument("args", nargs="*")
    p.add_argument("-o", "--out", help="write the log here instead of stdout")
    p.add_argument("--tick", type=int, default=3000, help="translated blocks per SysTick (default 3000)")
    p.add_argument("--frames", help="directory for LCD frames as PNG")
    p.add_argument("--fresh", action="store_true", help="ignore the boot snapshot")
    p.add_argument("--settle", type=int, default=30, help="x20 ticks to run after each command")
    p.add_argument("-v", "--verbose", action="store_true")
    a = p.parse_args()
    lines = []
    if a.cmd == "boot":
        a.fresh = True
        emu = booted(a)
        lines += fmt_log(emu.log)
        lines.append("# main loop reached after %d ticks, %d FPGA accesses, %d frames" %
                     (emu.ticks, len(emu.log), emu.nframes))
    else:
        emu = booted(a)
        emu.settle(a.settle)
        steps = a.args if a.cmd != "idle" else ["(idle)"]
        if a.cmd == "call":
            steps = [" ".join(a.args)]
        for s in steps:
            n0, t0 = len(emu.log), len(emu.uart_tx)
            if a.cmd == "scpi":
                r = emu.scpi(s, a.settle)
            elif a.cmd == "keys":
                r = emu.key(int(s), a.settle)
            elif a.cmd == "call":
                r = emu.call(*[int(x, 0) for x in a.args])
            else:
                r = emu.settle(a.settle)
            lines.append("## %s -> %s" % (s, r))
            if len(emu.uart_tx) > t0:
                lines.append("# reply: %r" % bytes(emu.uart_tx[t0:]))
            lines += fmt_log(emu.log, n0)
    if emu.stop_reason:
        lines.append("# stopped: %s" % emu.stop_reason)
    text = "\n".join(lines) + "\n"
    if a.out:
        Path(a.out).write_text(text)
        print("%d lines -> %s" % (len(lines), a.out))
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
