#!/usr/bin/env python3
"""Log every FPGA register write the running stock firmware makes, over SWD, to check fpgaemu.py's logs.

Hardware breakpoints on stock's four write accessors (0x080153EE/0x08015440 16 bit, 0x080153FA 32 bit, 0x08015418
48 bit); each hit records index, value and call site, then resumes (watchdog frozen while halted). The LCD pixel
stream (0x0803BDC6) doesn't go through them, so it isn't seen. Output uses fpgaemu.py's line format with runs
collapsed, so `diff` against out/firmware/emu-boot.log (W lines) works.

    python tools/re/fpgalog.py boot [-t 60]                  # core reset with the breakpoints set: the whole boot
    python tools/re/fpgalog.py -t 4 scpi ":HORizontal:SCALe 2.0ms" ...   # per command (-t s each): registers changed
"""
import argparse
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from meterlink import Ocd, scope_lib  # noqa: E402

ACC16A, ACC16B, ACC32, ACC48 = 0x080153EE, 0x08015440, 0x080153FA, 0x08015418
# One round trip per poll: if halted, return "pc r0 r1 r2 r3 lr" and resume, else "-".
POLL = ("if {[chip.cpu curstate] eq \"halted\"} {set v {}; foreach r {pc r0 r1 r2 r3 lr} "
        "{lappend v [lindex [reg $r] 2]}; resume; return $v} else {return -}")


def expand(pc, r0, r1, r2, r3, lr):
    """The 16-bit register writes one accessor call makes, as (reg, value, site)."""
    site = (lr & ~1) - 4  # the BL that called the accessor
    if pc in (ACC16A, ACC16B):
        return [(r0, r1 & 0xFFFF, site)]
    if pc == ACC32:
        return [(r0, r1 & 0xFFFF, site), (r0 + 1, r1 >> 16 & 0xFFFF, site)]
    return [(r0, r2 & 0xFFFF, site), (r0 + 1, (r2 >> 16 | r3 << 16) & 0xFFFF, site), (r0 + 2, r3 & 0xFFFF, site)]


def collapse(log):
    """fpgaemu.fmt_log's rules for W lines: repeats as "xN", over 8 changing values as "(N values: ...)"."""
    out, i = [], 0
    while i < len(log):
        reg, val, site = log[i]
        j = i
        while j + 1 < len(log) and log[j + 1][0] == reg and log[j + 1][2] == site:
            j += 1
        n = j - i + 1
        same = all(e[1] == val for e in log[i:j + 1])
        if same or n > 8:
            what = "%04X%s" % (val, "  x%d" % n if n > 1 else "") if same else \
                "(%d values: %s ...)" % (n, " ".join("%04X" % e[1] for e in log[i:i + 6]))
            out.append("W  %02X  %s  at %08X" % (reg, what, site))
        else:
            out.append("W  %02X  %04X  at %08X" % (reg, val, site))
            j = i
        i = j + 1
    return out


class Logger:
    def __init__(self, interface):
        self.ocd = Ocd(interface)
        o = self.ocd
        o.cmd("halt")
        o.cmd("mww 0xE0042004 [expr {[lindex [read_memory 0xE0042004 32 1] 0] | 0x100}]")  # FWDGT_HOLD
        for a in (ACC16A, ACC16B, ACC32, ACC48):
            o.cmd(f"bp {a:#x} 2 hw")

    def collect(self, seconds, quiet=1.0):
        """Writes until SECONDS pass, or QUIET seconds pass with none after the first."""
        log, end, last = [], time.time() + seconds, None
        while time.time() < end:
            r = self.ocd.cmd(POLL).split()
            if r and r[0] != "-":
                log += expand(*(int(x, 16) for x in r))
                last = time.time()
            elif quiet and last and time.time() - last > quiet:
                break
        return log

    def close(self):
        o = self.ocd
        for a in (ACC16A, ACC16B, ACC32, ACC48):
            o.cmd(f"rbp {a:#x}")
        if "halted" in o.cmd("chip.cpu curstate"):
            o.cmd("resume")
        o.close()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg")
    ap.add_argument("-t", "--time", type=float, default=90.0, help="longest wait per step, seconds")
    sub = ap.add_subparsers(dest="mode", required=True)
    sub.add_parser("boot")
    sc = sub.add_parser("scpi")
    sc.add_argument("commands", nargs="+")
    args = ap.parse_args()

    out = HERE.parents[1] / "out" / "firmware"
    scope = None
    if args.mode == "scpi":  # open USB before the breakpoints: enumeration fails while they halt the firmware
        scope = scope_lib().HDS25S(timeout_ms=10000)
    lg = Logger(args.interface)
    try:
        if args.mode == "boot":
            # core-only reset (VECTRESET): PA1 and the debug settings survive, so the board stays on
            lg.ocd.cmd("chip.cpu cortex_m reset_config vectreset")
            lg.ocd.cmd("reset run")
            log = lg.collect(args.time, quiet=5.0)
            lines = collapse(log)
            path = out / "swd-boot.log"
            path.write_text("\n".join(lines) + "\n")
            print(f"{len(log)} writes, {len(lines)} lines -> {path}")
        else:
            lg.ocd.cmd("resume")
            state, lines = {}, []
            for c in args.commands:
                scope.write(c)
                log = lg.collect(args.time, quiet=None)  # the main loop never goes quiet: fixed window
                changed = [f"{r:02X} {state.get(r, -1) & 0xFFFF:04X}>{v:04X}"
                           for r, v in {r: v for r, v, _ in log}.items() if state.get(r) != v]
                state.update({r: v for r, v, _ in log})
                lines += [f"## {c}", "   changed: " + "  ".join(changed)]
                print(lines[-2], "\n", lines[-1])
            path = out / "swd-sweep.txt"
            path.write_text("\n".join(lines) + "\n")
            print(f"-> {path}")
    finally:
        lg.close()
        if scope:
            scope.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
