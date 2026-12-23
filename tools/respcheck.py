#!/usr/bin/env python3
"""Responsiveness of the running image over USB: main-loop rate, frames sent and *IDN? reply time, on a still screen
and while every query follows a change that redraws the screen, then put back: the scope's trigger level, the meter's
Relative (display only: the meter's function stays), the generator's frequency by 1 Hz (its output stays as it is).

    .venv/bin/python tools/respcheck.py [--screen scope|meter|gen] [--n 200] [--log]

--log also prints the `ui:` and `lcd` lines of :DEBug:LOG? (each screen's first frame since boot). --heavy one|both
(scope) first shows eight measurements on CH1, or Source Both (four a channel, CH2 on), with the cursors: the
screen's heaviest strips; the settings are put back. Run it on two
builds to compare them (2026-12-03: the screen drawn in bands against 0.14's whole frame by DMA).
"""
import argparse
import statistics
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "host"))
import hds25s  # noqa: E402


def status(h) -> dict:
    b = h.query_ieee(":DEBug:STATus?")
    loops, millis = struct.unpack_from("<II", b, 4)
    frames, = struct.unpack_from("<I", b, 0x60)
    flush_us, = struct.unpack_from("<I", b, 0x88)
    return {"loops": loops, "millis": millis, "frames": frames, "flush_us": flush_us}


def rates(h, seconds: float) -> str:
    a = status(h)
    time.sleep(seconds)
    b = status(h)
    dt = (b["millis"] - a["millis"]) / 1000
    return (f"loop {(b['loops'] - a['loops']) / dt:6.0f}/s  frames {(b['frames'] - a['frames']) / dt:5.1f}/s  "
            f"last frame {b['flush_us']} us")


def latency(h, n: int, change=None) -> str:
    ts = []
    for i in range(n):
        if change:
            change(i)
            time.sleep(0.012)  # past the screen's 10 ms check: the query lands while it draws
        t0 = time.perf_counter()
        h.query("*IDN?")
        ts.append((time.perf_counter() - t0) * 1000)
    ts.sort()
    return (f"*IDN? ms: median {statistics.median(ts):5.2f}  p90 {ts[int(0.9 * n)]:5.2f}  "
            f"p99 {ts[int(0.99 * n) - 1]:5.2f}  max {ts[-1]:5.2f}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--n", type=int, default=200, help="queries per phase")
    ap.add_argument("--log", action="store_true", help="print the ui: and lcd lines of the debug log")
    ap.add_argument("--screen", choices=("scope", "meter", "gen"), default="scope")
    ap.add_argument("--heavy", choices=("one", "both"), help="scope: eight measurements (or Both) and the cursors")
    args = ap.parse_args()
    with hds25s.HDS25S() as h:
        print(h.idn())
        with h.kept("TRIG:EDGE:LEV"):  # and the screen
            h.write("SYST:MODE " + {"scope": "SCOP", "meter": "DMM", "gen": "GEN"}[args.screen])
            time.sleep(0.5)
            was = heavy_was(h) if args.heavy else []
            try:
                if args.heavy:
                    heavy(h, args.heavy)
                run(h, args)
            finally:
                for cmd in was:
                    h.write(cmd)
    return 0


HEAVY_ITEMS = "FREQuency,VPP,VMAX,VMIN,VAVG,VRMS,RTIMe,PDUTy"  # eight: the strips' widest rows


def heavy_was(h) -> list[str]:
    """The commands that put back what heavy() sets."""
    shown = h.query("MEAS:SHOW?").strip()
    return [
        "MEAS:SHOW " + (shown if shown and shown.upper() != "NONE" else "NONE"),
        "MEAS:SOUR " + h.query("MEAS:SOUR?").strip(),
        "MEAS:DISP " + h.query("MEAS:DISP?").strip(),
        "DISP:CONT TIMECURSORS," + h.query("DISP:CONT? TIMECURSORS").split(",")[0].strip(),
        "CHAN2:DISP " + h.query("CHAN2:DISP?").strip(),
    ]


def heavy(h, which: str):
    """The heaviest strips: eight items (Both: the first four a channel) and the cursors."""
    for c in (f"MEAS:SHOW {HEAVY_ITEMS}", "MEAS:DISP ON", "DISP:CONT TIMECURSORS,1",
              "MEAS:SOUR " + ("BOTH" if which == "both" else "CHANnel1"), "CHAN2:DISP ON"):
        h.write(c)
    err = h.query("SYST:ERR?")
    print(f"heavy {which}: {HEAVY_ITEMS}, cursors on ({err.strip()})")
    time.sleep(1.0)  # the measurements' first values


def run(h, args):
    if args.log:
        h._send(":DEBug:LOG?")
        while True:
            line = h.reply(3000).decode(errors="replace").strip()
            for ln in line.splitlines():
                if " ui: " in ln or " lcd" in ln:
                    print("  " + ln)
            if "LOG END" in line:
                break
    if args.screen == "scope":
        query, form = "TRIG:EDGE:LEV?", "TRIG:EDGE:LEV {:g}"
        old = h.query(query)
        step = [float(old) + 0.1, float(old)]
    elif args.screen == "meter":
        query, form = "SYST:DMM:CONT? RELATIVE", "SYST:DMM:CONT RELATIVE,{}"
        old = h.query(query).split(",")[0]
        step = [1 - int(old), int(old)]
    else:
        query, form = "SOUR:FREQ?", "SOUR:FREQ {:g}"
        old = h.query(query)
        step = [float(old) + 1, float(old)]
    print(f"{args.screen}, still:      " + rates(h, 3.0))
    print(f"{args.screen}, still:      " + latency(h, args.n))
    try:
        print(f"{args.screen}, redrawing:  " + latency(h, args.n, lambda i: h._send(form.format(step[i % 2]))))
        a = status(h)
        t_end, i = time.time() + 3.0, 0
        while time.time() < t_end:
            h._send(form.format(step[i % 2]))
            i += 1
            time.sleep(0.04)
        b = status(h)
        dt = (b["millis"] - a["millis"]) / 1000
        print(f"{args.screen}, redrawing:  loop {(b['loops'] - a['loops']) / dt:6.0f}/s  frames "
              f"{(b['frames'] - a['frames']) / dt:5.1f}/s  last frame {b['flush_us']} us")
    finally:
        h.write(form.format(step[1]))
    print(f"{query} back to {h.query(query)}")


if __name__ == "__main__":
    sys.exit(main())
