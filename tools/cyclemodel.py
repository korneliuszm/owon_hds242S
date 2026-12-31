#!/usr/bin/env python3
"""Estimated time of drawn frames per build: regtrace's machine with the Cortex-M4's cycle counts.

    uv run --no-project --with unicorn==2.1.3 --with pyelftools --with capstone tools/cyclemodel.py old.elf new.elf

Costs from Arm's Cortex-M4 TRM (DDI 0439, "Instruction set summary"): 1 cycle, a load 2 but 1 behind another load or
store whose result its address doesn't need, multiple transfers 1 + N, divide 2-12 (taken as 7), VDIV and VSQRT 14,
VFMA and VMLA 3, an FP result used by the next instruction 1 more. A taken branch refills in 1-3 cycles: 3 here, which
put ten frames of five builds measured on an HDS242S (2026-12-25) within 0.5 to 3.6 %, always too low.
The slow flash's 19 cycles a word and the FPGA bus's 20 a half-word are this board's. Not modelled: interrupts, code
and constants meeting on the flash's bus, the FPU's lazy stacking. Compare builds by it; the scope has the last word.
"""
import argparse
import importlib.util
import pathlib
import sys

import capstone
from capstone import arm
from unicorn import UC_HOOK_BLOCK, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE

HERE = pathlib.Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("regtrace", HERE / "regtrace.py")
rt = importlib.util.module_from_spec(spec)
sys.modules["regtrace"] = rt
spec.loader.exec_module(rt)

EDGE = 0x08040000
SEND_LOAD = 3.3  # cycles for a load more than the pixels' own in lcd_frame_rows's loop: it can't start while the bus writes
SLOW_WORD, BUS_HALF, MHZ = 19, 20, 120
REFILL = 3
MD = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB | capstone.CS_MODE_MCLASS)
MD.detail = True


def block_cost(code: bytes, addr: int) -> int:
    cyc, load, fp = 0, None, None  # the last instruction's loaded registers, its FP result
    for i in MD.disasm(code, addr):
        m = i.mnemonic.split(".")[0]
        reads, writes = i.regs_access()
        regs = sum(o.type == arm.ARM_OP_REG for o in i.operands)
        c = 1
        if m.startswith(("ldm", "pop", "vldm", "vpop", "stm", "push", "vstm", "vpush")):
            c = 1 + regs - (0 if m.startswith(("pop", "push", "vpop", "vpush")) else 1)
        elif m.startswith(("ldrd", "strd")):
            c = 3
        elif m.startswith(("ldr", "vldr")):
            c = 2
        elif m.startswith(("udiv", "sdiv")):
            c = 7
        elif m.startswith(("vdiv", "vsqrt")):
            c = 14
        elif m.startswith(("vfm", "vfnm", "vmla", "vmls", "vnmla", "vnmls")):
            c = 3
        elif m.startswith(("mla", "mls")):
            c = 2
        mem = [o.mem for o in i.operands if o.type == arm.ARM_OP_MEM]
        if load is not None and mem and m.startswith(("ldr", "str")) and not {mem[0].base, mem[0].index} & load:
            cyc -= 1  # address phase over the last load's data phase
        if fp and fp & set(reads):
            cyc += 1
        load = set(writes) if m.startswith("ldr") and c == 2 else None
        fp = set(writes) if m.startswith("v") and not m.startswith(("vldr", "vldm", "vstr", "vpop", "vpush", "vmrs")) else None
        cyc += c
    return cyc


class Timed(rt.Machine):
    def __init__(self, elf: pathlib.Path):
        super().__init__(elf, None)
        self.cache, self.on, self.last = {}, False, 0
        self.clear()
        self.uc.hook_add(UC_HOOK_BLOCK, self._block)
        self.uc.hook_add(UC_HOOK_MEM_READ, self._slow, begin=EDGE, end=0x08100000)
        self.uc.hook_add(UC_HOOK_MEM_WRITE | UC_HOOK_MEM_READ, self._bus, begin=0x60000000, end=0x61FFFFFF)
        self.send = self.sym["frame_send"] & ~1
        self.rows = self.sym["lcd_frame_rows"] & ~1  # its instructions but loads overlap the bus writes
        with elf.open("rb") as f:
            self.rows_end = self.rows + next(s["st_size"] for s in rt.ELFFile(f).get_section_by_name(".symtab").iter_symbols()
                                             if s.name == "lcd_frame_rows")

    def clear(self):
        self.code = self.taken = self.slow = self.bus = self.sent = self.loads = 0
        self.begin = self.end = None

    def _now(self):
        return self.code, self.taken, self.slow, self.bus, self.sent, self.loads

    def _block(self, uc, addr, size, _):
        if not self.on:
            return
        if addr == self.send and self.begin is None:
            self.begin, self.back = self._now(), uc.reg_read(rt.UC_ARM_REG_LR) & ~1
        elif self.begin is not None and self.end is None and addr == self.back:
            self.end = self._now()
        c = self.cache.get((addr, size))
        if c is None:
            words = (addr + size + 3) // 4 - addr // 4 if EDGE <= addr < 0x08100000 else 0
            code = bytes(uc.mem_read(addr, size))
            loads = sum(i.mnemonic.startswith("ldr") for i in MD.disasm(code, addr))
            c = self.cache[(addr, size)] = (block_cost(code, addr), words, loads)
        if not self.rows <= addr < self.rows_end:
            self.code += c[0]
            self.taken += addr != self.last
        else:
            self.loads += c[2]
        self.slow += c[1]
        self.last = addr + size

    def _slow(self, *_):
        self.slow += self.on

    def _bus(self, _uc, _access, addr, *_):
        self.bus += self.on
        self.sent += self.on and addr == rt.LCD_DATA

    def ms(self, t: int):
        self.uc.mem_write(self.sym["millis"], t.to_bytes(4, "little"))

    def frame(self) -> float:
        """The next frame's frame_send in ms."""
        self.t += 600
        self.ms(self.t)
        self.call("modes_draw", 30_000_000, (self.t,), tick=20000)
        self.t = max(self.t, self.millis()) + 60
        self.ms(self.t)
        for f in ("scope_ui_redraw", "meter_ui_redraw", "gen_ui_redraw"):
            self.call(f, 1000)
        self.clear()
        self.on = True
        self.call("modes_draw", 30_000_000, (self.t,))
        self.on = False
        code, taken, slow, bus, sent, loads = (b - a for a, b in zip(self.begin, self.end))
        return (code + taken * REFILL + slow * SLOW_WORD + bus * BUS_HALF
                + max(0, loads - sent) * SEND_LOAD) / MHZ / 1000

    def setting(self, i: int, v: int):
        self.call("scope_ui_set_setting", 20_000_000, (i, v), tick=20000)


def scenes(elf: pathlib.Path) -> dict[str, float]:
    m = Timed(elf)
    for fn in ("board_power_hold", "log_init", "board_tick_start", "fpga_bus_init", "lcd_init", "scope_init", "gen_init",
               "meter_init"):
        m.call(fn, 20_000_000, tick=20000)
    m.uc.mem_write(rt.BUF, b"T\0")
    for reg, v in ((0x3B, 1), (0x62, 0x30), (0x63, 0xFFD0)):
        m.uc.mem_write(0x60000000 + (reg << 17), v.to_bytes(2, "little"))
    m.t = 5000
    m.ms(m.t)
    m.call("modes_init", 20_000_000, (0, rt.BUF), tick=20000)
    out = {}
    # settings by their number in ui/menu_scope.h: Pk-pk and counter, then buildbench's eight, cursors and Source Both
    m.setting(0x72, 1)
    for i in range(0x62, 0x6E):
        m.setting(i, 0)
    m.setting(0x62, 1)
    m.setting(0x65, 1)
    out["scope, plain"] = m.frame()
    m.setting(0x62, 0)
    for i in (0x63, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6C, 0x73, 0x20):
        m.setting(i, 1)
    m.setting(0x60, 2)
    out["scope, Source Both and cursors"] = m.frame()
    for mode, name in ((1, "meter"), (2, "generator")):
        m.call("modes_set", 30_000_000, (mode, m.t), tick=20000)
        out[name] = m.frame()
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf", nargs="+", type=pathlib.Path)
    args = ap.parse_args()
    runs = [scenes(e) for e in args.elf]
    for name in runs[0]:
        print(f"{name:32}" + "".join(f"  {r[name]:6.2f}" for r in runs)
              + "".join(f"  {100 * (r[name] / runs[0][name] - 1):+.1f} %" for r in runs[1:]) + "  ms")
    return 0


if __name__ == "__main__":
    sys.exit(main())
