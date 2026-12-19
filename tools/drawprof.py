#!/usr/bin/env python3
"""Instructions executed per function in each frame regtrace's ui scenario draws (modes_draw), summed per screen.

    uv run --no-project --with unicorn --with pyelftools tools/drawprof.py build/app.elf [--top 12]

Instruction counts, not cycles: a load or a taken branch costs 2-4 cycles on the Cortex-M4 and the emulator does not
model them, so read the shares, and compare the total with the logged "ui: draw" time to get cycles per instruction.
"""
import argparse
import bisect
import importlib.util
import pathlib
import sys
from collections import Counter, defaultdict

from unicorn import UC_HOOK_CODE

HERE = pathlib.Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("regtrace", HERE / "regtrace.py")
rt = importlib.util.module_from_spec(spec)
sys.modules["regtrace"] = rt
spec.loader.exec_module(rt)

# What each function counts as in the summary (anything else is "other")
GROUPS = {
    "clear": ("gfx_clear", "memset", "lcd_clear"),
    "fill": ("gfx_fill", "span", "gfx_hline", "gfx_vline", "gfx_rect", "gfx_round_fill", "gfx_line", "mark", "put",
             "gfx_hdots"),
    "text": ("gfx_text", "gfx_text_scaled", "gfx_text_zoom", "gfx_text_zoom_xy", "gfx_text_box", "gfx_pixel",
             "gfx_char_width", "gfx_text_width", "glyph", "gfx_text_halo", "glyph_1to1", "glyph_1to1.isra.0"),
}
# The frame's trip to the FPGA: the bands by the CPU (frame.c), the DMA start and polls (0.14 and before), or the CPU
# loop (older images). The draw count of a banded image is every band's painting together.
FLUSH = {"lcd_frame_rows", "lcd_frame_begin", "lcd_frame_end", "frame_send", "uart_link_poll", "uart_dma_poll",
         "uart_scpi_flow_tick", "uart_flow_tick", "uart_dma_stats", "board_millis", "cycles",
         "lcd_flush", "lcd_flush_begin", "lcd_stream_begin", "lcd_stream_wait", "lcd_stream_poll", "lcd_stream_busy",
         "lcd_flush_busy", "dma_start", "dma_done", "dma_failed", "channel", "ticks",
         "wait_ms", "board_watchdog_feed"}  # a wait (CH2 switched on just before the first frame) is not drawing


# Freq, Pk-pk, Max, Min, Mean, RMS, Rise, Duty on (Counter off); Readouts and Cursors on
HEAVY = [(0x62, 0), (0x63, 1), (0x65, 1), (0x66, 1), (0x67, 1), (0x68, 1), (0x69, 1), (0x6A, 1), (0x6C, 1), (0x72, 1),
         (0x73, 1)]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("elf", type=pathlib.Path)
    ap.add_argument("--top", type=int, default=12)
    ap.add_argument("--heavy", choices=("one", "both"), help="scope: eight measurements (or Both) and the cursors on, "
                    "as respcheck.py --heavy")
    ap.add_argument("--calls", default="", help="also count the calls (entries) of these functions, comma separated")
    args = ap.parse_args()
    flash = rt.ROOT / "out/firmware/gd32f303-flash-a.bin"
    orig_call = rt.Machine.call
    frames = []  # (screen, Counter)
    state = {"cur": None, "screen": 0, "syms": None}

    def call(self, fn, cap, a=(), tick=0):
        if state["syms"] is None:
            st = sorted((v, k) for k, v in self.sym.items() if v)
            state["syms"] = ([v & ~1 for v, _ in st], [k for _, k in st])
        if fn == "modes_draw":
            cnt, calls = Counter(), Counter()
            addrs, names = state["syms"]

            entry = {self.sym[n] & ~1: n for n in args.calls.split(",") if n in self.sym}

            def code(_uc, addr, _size, _data):
                i = bisect.bisect_right(addrs, addr) - 1
                cnt[names[i] if i >= 0 else "?"] += 1
                if addr in entry:
                    calls[entry[addr]] += 1

            h = self.uc.hook_add(UC_HOOK_CODE, code)
            self.uc.ctl_flush_tb()  # blocks translated before the hook would not count
            r = orig_call(self, fn, cap, a, tick)
            self.uc.hook_del(h)
            self.uc.ctl_flush_tb()
            if cnt.get("lcd_flush") or cnt.get("lcd_flush_begin") or cnt.get("lcd_frame_rows"):
                frames.append((state["screen"], cnt, calls))
            return r
        # the Mode key (5) goes to the next screen: at its release or hold since OpenOSC #293, at its press before
        mode_fns = ("modes_key_release", "modes_key_hold") if "modes_key_release" in self.sym else ("modes_key",)
        if fn in mode_fns and a and a[0] == 5:
            state["screen"] += 1
        r = orig_call(self, fn, cap, a, tick)
        if fn == "modes_init" and args.heavy:  # menu_scope.h's ids, as MEAS:SHOW, MEAS:SOUR and DISP:CONT set them
            for sid, v in HEAVY + ([(0x60, 2), (0x20, 1)] if args.heavy == "both" else [(0x60, 0)]):  # Both needs CH2 on
                orig_call(self, "scope_ui_set_setting", 20_000_000, (sid, v), tick)
        return r

    rt.Machine.call = call
    rt.ui_scenario(rt.Machine(args.elf, flash if flash.exists() else None))
    by_screen = defaultdict(list)
    for s, c, k in frames:
        by_screen[s % 3].append((c, k))
    for s, name in enumerate(("scope", "meter", "generator")):
        cs = [c for c, _ in by_screen[s]]
        if not cs:
            continue
        for label, c in (("first", cs[0]), ("average", sum(cs, Counter()))):
            n = 1 if label == "first" else len(cs)
            total = sum(c.values()) / n
            flush = sum(v for k, v in c.items() if k in FLUSH) / n
            print(f"{name:9} {label:8} {len(cs) if n > 1 else 1:3} frames  draw {total - flush:9.0f} instr"
                  f"  (+ flush {flush:.0f})")
            grp = Counter()
            for k, v in c.items():
                g = "other" if k in FLUSH else next((g for g, fs in GROUPS.items() if k in fs), "other")
                grp[g] += v / n
            print("          " + "  ".join(f"{g} {grp[g]:.0f}" for g in ("clear", "fill", "text", "other")))
            if label == "first":
                for k, v in c.most_common(args.top):
                    print(f"            {k:28} {v:9.0f}")
                if by_screen[s][0][1]:
                    print("            calls: " + ", ".join(f"{k} {v}" for k, v in by_screen[s][0][1].items()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
