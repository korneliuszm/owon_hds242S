#!/usr/bin/env python3
"""Log the HDS25S meter chip's frames while stepping the meter through its functions.

Stock firmware must be running with the meter screen up. Over USB (SCPI) it selects each function; over SWD
(debugprobe, the MCU's header) it reads, without halting, the six 14-byte receive slots where the stock USART1
handler (0x08021AD8) keeps U15's frames, the slot index and the ack status byte (0xBB = 1, 0xEE = 2). Writes
out/meterlink/<time>.jsonl and prints each distinct frame. Restores the starting function at the end.
"""
import argparse
import atexit
import json
import socket
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import mcuflash  # noqa: E402  (its guard: the watchdog held, a core found halted started again)


def scope_lib():
    """tools/host/hds25s.py (stock's SCPI over USB): run in this repo's .venv (numpy, pyusb)."""
    try:
        import hds25s
    except ImportError:
        sys.path.append(str(HERE.parent / "host"))
        import hds25s
    return hds25s


SLOTS, SLOT_LEN, NSLOTS = 0x20001998, 14, 6
SLOT_INDEX, STATUS = 0x20000064, 0x200000B0
FUNCS = ["DCV", "ACV", "DCA", "ACA", "RESistance", "DIODe", "CONTinuity", "CAPacitance"]


class Ocd:
    """OpenOCD with its Tcl RPC port; the target is not halted here, and one found halted runs again."""

    def __init__(self, interface: str, port: int = 6666):
        self.proc = subprocess.Popen(
            ["openocd", "-f", interface, "-c", "transport select swd", "-c", "adapter speed 500",
             "-c", "swd newdap chip cpu -enable", "-c", "dap create chip.dap -chain-position chip.cpu",
             "-c", "target create chip.cpu cortex_m -dap chip.dap", "-c", "gdb_port disabled",
             "-c", "telnet_port disabled", "-c", f"tcl_port {port}", "-c", mcuflash.GUARD, "-c", "init", "-c", "contact", "-c", "let_go"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        atexit.register(self.proc.kill)  # a crash before close() must not leave openocd holding the probe
        for _ in range(50):
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), timeout=5)
                break
            except OSError:
                time.sleep(0.2)
        else:
            self.proc.kill()
            raise RuntimeError("openocd did not start")

    def cmd(self, text: str) -> str:
        self.sock.sendall(text.encode() + b"\x1a")
        buf = b""
        while not buf.endswith(b"\x1a"):
            buf += self.sock.recv(65536)
        return buf[:-1].decode()

    def read(self, addr: int, width: int, count: int) -> list[int]:
        return [int(x, 16) for x in self.cmd(f"read_memory {addr:#x} {width} {count}").split()]

    def close(self):
        """Never leave the core halted or a comparator armed: OpenOCD's cached state can miss a final hit, which
        once left stock frozen. Halt, clear FPB comparators and DWT functions in hardware, resume."""
        try:
            self.cmd("halt")
            for a in [0xE0002008 + 4 * i for i in range(6)] + [0xE0001028 + 16 * i for i in range(4)]:
                self.cmd(f"mww {a:#x} 0")
            self.cmd("resume")
            self.cmd("shutdown")
        except OSError:
            pass
        self.proc.wait(timeout=10)


SEND = 0x08021D30  # stock USART1 send-one-byte routine: byte in r0


def reg(ocd: Ocd, name: str) -> int:
    return int(ocd.cmd(f"reg {name}").split(":")[-1], 16)


def watch_tx(ocd: Ocd, seconds: float) -> list[tuple[int, int]]:
    """Collect (byte, caller) for every hit of the send routine during SECONDS, resuming at once."""
    sent, end = [], time.time() + seconds
    while time.time() < end:
        if "halted" in ocd.cmd("chip.cpu curstate"):
            sent.append((reg(ocd, "r0") & 0xFF, reg(ocd, "lr") & ~1))
            ocd.cmd("resume")
        else:
            time.sleep(0.02)
    return sent


def snapshot(ocd: Ocd) -> dict:
    raw = ocd.read(SLOTS, 8, SLOT_LEN * NSLOTS)
    pb, pd = ocd.read(0x40010C0C, 32, 1)[0], ocd.read(0x4001140C, 32, 1)[0]  # GPIOB, GPIOD output latches
    pins = {"PB5": pb >> 5 & 1, "PB6": pb >> 6 & 1, "PB7": pb >> 7 & 1, "PB8": pb >> 8 & 1, "PB9": pb >> 9 & 1,
            "PD3": pd >> 3 & 1, "PD6": pd >> 6 & 1}
    return {"pins": pins, "slot_index": ocd.read(SLOT_INDEX, 32, 1)[0], "status": ocd.read(STATUS, 8, 1)[0],
            "slots": [bytes(raw[i * SLOT_LEN:(i + 1) * SLOT_LEN]).hex(" ") for i in range(NSLOTS)]}


KEY_RESULT = 0x200000C8  # stock's 10-bit key-scan result, stored once per full scan (32-bit str at 0x0802FB7C)
KEY_STORED = 0x0802FB7E  # the instruction after that store: a breakpoint here fires once per scan
KEYCODES = [0x37B, 0x3BB, 0x3DB, 0x3EB, 0x377, 0x3B7, 0x3D7, 0x3E7, 0x2FF, 0x1FF, 0x3BE, 0x3BD, 0x37E, 0x3DE,
            0x3EE, 0x3ED, 0x37D, 0x3DD]  # keys 1-18 (bringup-notes.md; 5 = Mode)
PRESS_SCANS = 12  # forced scan results per press: about 60 ms of the 4-step scan


def boot_tx(args) -> int:
    """Log the U15 send routine and the ack flag on stock: after a core reset, or with --press KEY (no reset)
    while a breakpoint after the key-scan store fakes that key for PRESS_SCANS scans after 2 s; or --scpi CMD
    (no reset) sends CMD over USB after 2 s, the link opened before the breakpoints (halts break enumeration)."""
    scope = scope_lib().HDS25S(timeout_ms=10000) if args.scpi else None
    ocd = Ocd(args.interface)
    o = ocd.cmd
    o("halt")
    o(f"bp {SEND:#x} 2 hw")
    o(f"wp {STATUS:#x} 1 w")
    if args.press or args.no_reset or args.scpi:
        o("resume")
    else:
        o("chip.cpu cortex_m reset_config vectreset")
        o("reset run")  # PA1 survives a core-only reset
    t0, end, last, repeats = time.time(), time.time() + args.boot_tx, None, 0
    forced, pressing = 0, False
    try:
        while time.time() < end:
            if scope and time.time() - t0 > 2:
                print(f"{time.time() - t0:7.3f} s  sending {args.scpi}")
                scope.write(args.scpi)
                scope.close()
                scope = None
            if args.press and not pressing and forced == 0 and time.time() - t0 > 2:
                o(f"bp {KEY_STORED:#x} 2 hw")
                pressing = True
                print(f"{time.time() - t0:7.3f} s  pressing key {args.press}")
            if "halted" not in o("chip.cpu curstate"):
                time.sleep(0.005)
                continue
            pc, r0, lr = reg(ocd, "pc"), reg(ocd, "r0"), reg(ocd, "lr")
            if pc == KEY_STORED:
                o(f"write_memory {KEY_RESULT:#x} 32 {KEYCODES[args.press - 1]:#x}")
                forced += 1
                if forced >= PRESS_SCANS:  # release: the real (idle) scan result takes over
                    o(f"rbp {KEY_STORED:#x}")
                    pressing = False
                    print(f"{time.time() - t0:7.3f} s  released after {forced} forced scans")
                o("resume")
                continue
            st = ocd.read(STATUS, 8, 1)[0]
            what = f"sent {r0 & 0xFF:02X} from {(lr & ~1) - 4:08X}" if pc == SEND else f"ack flag set to {st}"
            if what == last:  # the flag is rewritten on every BB/EE byte: print changes only
                repeats += 1
            else:
                if repeats:
                    print(f"          (again {repeats} times)")
                print(f"{time.time() - t0:7.3f} s  {what}")
                last, repeats = what, 0
            o("resume")
        if repeats:
            print(f"          (again {repeats} times)")
    finally:
        o(f"rbp {SEND:#x}")
        o(f"rwp {STATUS:#x}")
        if pressing:
            o(f"rbp {KEY_STORED:#x}")
        if "halted" in o("chip.cpu curstate"):
            o("resume")
        ocd.close()
    return 0


def snap_func(b: bytes) -> int:
    """Byte 1 if it looks like a function/range byte (high nibble 1-14), else -1 so the check fails."""
    return b[1] if 0x10 <= b[1] < 0xF0 else -1


def watch(args) -> int:
    """Print each new frame (slot payload without the slot flag) with the meter's own reading beside it."""
    out = HERE.parents[1] / "out" / "meterlink"
    out.mkdir(parents=True, exist_ok=True)
    log = out / f"watch-{time.strftime('%Y%m%d-%H%M%S')}.jsonl"
    ocd = Ocd(args.interface)
    seen = set()
    with scope_lib().HDS25S() as scope, log.open("w") as f:
        func = scope.dmm_function()
        print(f"function {func}; logging to {log}")
        end = time.time() + args.watch
        try:
            while time.time() < end:
                snap = snapshot(ocd)
                rec = {"t": time.time(), "func": func, "range": scope.dmm_range(),
                       "meas": scope.query(":DMM:MEAS?"), **snap}
                f.write(json.dumps(rec, ensure_ascii=False) + "\n")
                for s in snap["slots"]:
                    b = bytes.fromhex(s)
                    # whole frame: payload at 1-9 ending AA 55, CR LF at 10-11 (torn reads shift these)
                    if b[8:10] == b"\xaa\x55" and b[10:12] == b"\r\n" and b[1] == snap_func(b):
                        key = b[1:6].hex(" ") + " .. " + b[7:8].hex()
                        if key not in seen:
                            seen.add(key)
                            count = int.from_bytes(b[2:4], "big")
                            print(f"{rec['range']:>6s} {rec['meas']:>12s}  frame {b[1:10].hex(' ')}  count {count}")
                time.sleep(0.5)
        finally:
            ocd.close()
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg")
    ap.add_argument("--funcs", nargs="*", default=FUNCS, help=f"default: {' '.join(FUNCS)}")
    ap.add_argument("--settle", type=float, default=3.0, help="seconds after each function change")
    ap.add_argument("--samples", type=int, default=6, help="snapshots per function, 0.5 s apart")
    ap.add_argument("--tx", action="store_true",
                    help="also log the bytes the MCU sends to U15 (hardware breakpoint, brief halts)")
    ap.add_argument("--watch", type=float, metavar="SECONDS",
                    help="don't switch functions: log the current function's frames for SECONDS")
    ap.add_argument("--boot-tx", type=float, metavar="SECONDS",
                    help="reset stock and log its start of U15: bytes sent and ack-flag writes, for SECONDS")
    ap.add_argument("--no-reset", action="store_true", help="with --boot-tx: log the running firmware, no reset")
    ap.add_argument("--scpi", metavar="CMD", help="with --boot-tx: no reset; send CMD over USB after 2 s")
    ap.add_argument("--press", type=int, metavar="KEY",
                    help="with --boot-tx: no reset; fake a press of key 1-18 (5 = Mode) after 2 s")
    args = ap.parse_args()
    if args.boot_tx:
        return boot_tx(args)
    if args.watch:
        return watch(args)
    if args.tx:
        args.samples = 0  # SCPI queries would stall whenever a breakpoint halts the firmware

    out = HERE.parents[1] / "out" / "meterlink"
    out.mkdir(parents=True, exist_ok=True)
    log = out / f"{time.strftime('%Y%m%d-%H%M%S')}.jsonl"
    ocd = Ocd(args.interface)
    if args.tx:  # break on every byte sent to U15 (the watchdog is held while halted: mcuflash's guard)
        ocd.cmd(f"bp {SEND:#x} 2 hw")
    with scope_lib().HDS25S() as scope, log.open("w") as f:
        start = scope.dmm_function()
        print(f"starting function {start}; logging to {log}")
        try:
            for func in args.funcs:
                scope.dmm_set_function(func)
                if args.tx:
                    sent = watch_tx(ocd, args.settle)
                    f.write(json.dumps({"t": time.time(), "func": func, "tx": sent}) + "\n")
                    print(f"{func:12s} sent: " + (" ".join(f"{b:02X}@{c:08X}" for b, c in sent) or "nothing"))
                else:
                    time.sleep(args.settle)
                seen = set()
                if args.samples:
                    p = snapshot(ocd)["pins"]
                    print(f"{func:12s} pins: " + " ".join(f"{k}={v}" for k, v in p.items()))
                for _ in range(args.samples):
                    snap = snapshot(ocd)
                    rec = {"t": time.time(), "func": func, "reported": scope.dmm_function(),
                           "range": scope.dmm_range(), "meas": scope.query(":DMM:MEAS?"), **snap}
                    f.write(json.dumps(rec, ensure_ascii=False) + "\n")
                    for s in snap["slots"]:
                        if s not in seen:
                            seen.add(s)
                            print(f"{func:12s} {rec['range']:>6s} {rec['meas']:>12s}  {s}")
                    time.sleep(0.5)
        finally:
            if args.tx:
                ocd.cmd(f"rbp {SEND:#x}")
                if "halted" in ocd.cmd("chip.cpu curstate"):
                    ocd.cmd("resume")
            scope.dmm_set_function(start)
            ocd.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
