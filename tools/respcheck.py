#!/usr/bin/env python3
"""Responsiveness of the running image over USB: main-loop rate, frames sent and *IDN? reply time, on a still screen
and while every query follows a change that redraws the screen, then put back: the scope's trigger level, the meter's
Relative (display only: the meter's function stays), the generator's frequency by 1 Hz (its output stays as it is).

    .venv/bin/python tools/respcheck.py [--screen scope|meter|gen] [--n 200] [--log]
    .venv/bin/python tools/respcheck.py --loop "TIM:SCAL 1ms" "TIM:SCAL 500us" | --hold RIGHT

--loop takes two values of one of these: TIM:SCAL, TIM:OFFS, CHAN<n>:SCAL, CHAN<n>:OFFS, TRIG:EDGE:LEV, TRIG:EDGE:SLOP,
MEAS:SOUR, MEAS:DISP, or RUN and STOP, or two screens of SYST:MODE. It refuses what would work the hardware hard:
CHAN<n>:SCAL across 200/500 mV/div at the input switches a relay each turn (wear, clicking) and waits 100 ms for it, so the
pause would be timed; SYST:MODE to or from DMM switches the meter chip's supply, so it takes 10 turns, 1.5 s apart, and starts only
from the meter screen in a function that isn't a current one. --hold needs the scope with CH2 off (so the arrows act on
CH1), no cursors and no open menu.

--log also prints the `ui:` and `lcd` lines of :DEBug:LOG? (each screen's first frame since boot). --heavy one|both
(scope) first shows eight measurements on CH1, or Source Both (four a channel, CH2 on), with the cursors: the
screen's heaviest strips; the settings are put back. --loop times a command and the *IDN? after it, two lines in
turn (back to the value before); --hold the main loop while a key is held and repeats (RIGHT and LEFT in turn: the
shown F1-F3 mode's setting ends about where it was). Run it on two
builds to compare them (2026-12-03: the screen drawn in bands against 0.14's whole frame by DMA).
"""
import argparse
import re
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


def rate(h, seconds: float) -> dict:
    a = status(h)
    time.sleep(seconds)
    b = status(h)
    dt = (b["millis"] - a["millis"]) / 1000
    return {"loop": (b["loops"] - a["loops"]) / dt, "frames": (b["frames"] - a["frames"]) / dt, "frame_us": b["flush_us"]}


def rates(h, seconds: float) -> str:
    r = rate(h, seconds)
    return f"loop {r['loop']:6.0f}/s  frames {r['frames']:5.1f}/s  last frame {r['frame_us']} us"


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


LOOPS = ("TIM:SCAL", "TIM:OFFS", "CHAN1:SCAL", "CHAN2:SCAL", "CHAN1:OFFS", "CHAN2:OFFS", "TRIG:EDGE:LEV", "TRIG:EDGE:SLOP",
         "MEAS:SOUR", "MEAS:DISP", "SYST:MODE", "RUN", "STOP")
SHORT = {"TIMEBASE": "TIM", "CHANNEL1": "CHAN1", "CHANNEL2": "CHAN2", "TRIGGER": "TRIG", "MEASURE": "MEAS", "SYSTEM": "SYST",
         "SCALE": "SCAL", "OFFSET": "OFFS", "LEVEL": "LEV", "SLOPE": "SLOP", "SOURCE": "SOUR", "DISPLAY": "DISP"}
SCREENS = {"SCOP": "SCOP", "SCOPE": "SCOP", "DMM": "DMM", "GEN": "GEN", "GENERATOR": "GEN"}
MODE_PAUSE = 1.5  # past the meter chip's start (0.5 s) and its first readings


def command(line: str) -> tuple[str, str]:
    """A line's command in short form, one that LOOPS has, and its value."""
    head, _, value = line.strip().partition(" ")
    key = ":".join(SHORT.get(w, w) for w in head.upper().lstrip(":").split(":"))
    value = value.strip()
    if key not in LOOPS or ";" in line or bool(value) == (key in ("RUN", "STOP")):
        raise SystemExit(f"{line!r}: --loop takes one of {', '.join(LOOPS)}, with a value but for RUN and STOP")
    return key, value


def volts(text: str) -> float:
    m = re.fullmatch(r"([0-9.]+(?:[eE][-+]?[0-9]+)?)\s*([uµmk]?)[vV]?", text.strip())
    try:
        return float(m[1]) * hds25s.SI[m[2]]
    except (TypeError, ValueError):
        raise SystemExit(f"{text!r}: no V/div") from None


def relay_side(v: float) -> str:
    """Which way the input relay lies at V volts a division at the input: it switches between 200 and 500 mV."""
    return "low" if v <= 0.2 * 1.001 else "high" if v >= 0.5 * 0.999 else "between"


def vet(h, lines: list[str]) -> str:
    """The one command both lines set; ends the run for a pair that can't be put back or would wear the scope."""
    (key, a), (other, b) = command(lines[0]), command(lines[1])
    if {key, other} == {"RUN", "STOP"}:
        return "RUN"
    if key != other or a.upper() == b.upper():
        raise SystemExit("--loop takes two different values of one command, or RUN and STOP")
    if key in ("CHAN1:SCAL", "CHAN2:SCAL"):
        probe = float(h.query(key[:6] + "PROB?"))
        if len(sides := {relay_side(volts(v) / probe) for v in (a, b, h.query(key + "?"))}) > 1 or "between" in sides:
            raise SystemExit(f"{key}: both values and the present one must lie on one side of 200/500 mV/div at the input "
                             f"({0.2 * probe:g} and {0.5 * probe:g} V/div with this probe): the relay between them would switch, and wait 100 ms, every turn")
    if key == "SYST:MODE":
        if a.upper() not in SCREENS or b.upper() not in SCREENS or SCREENS[a.upper()] == SCREENS[b.upper()]:
            raise SystemExit("SYST:MODE: two of SCOP, DMM and GEN")
        if "DMM" in (a.upper(), b.upper()):
            meter_ready(h)
    return key


def meter_ready(h) -> None:
    """Ends the run unless the meter comes back in the function it has now, and that puts no shunt across the leads."""
    # On another screen FUNC? says VOLT, whatever the meter will come back to: only its own screen tells
    if h.query("SYST:MODE?") != "DMM":
        raise SystemExit("SYST:MODE DMM: start on the meter screen, which shows the function it comes back to")
    if (func := h.dmm_function()) not in ("DCV", "ACV", "RES", "CONT", "DIOD", "CAP"):
        raise SystemExit(f"SYST:MODE DMM: the meter is in {func}: choose volts first (a current function would be selected "
                         "again every turn, and Hz comes back as AC volts)")


def loop_kept(h, key: str):
    """What --loop gives back: RUN or STOP and the screen always, the command's setting and what hangs on it."""
    keys = {"RUN": (), "SYST:MODE": (), "TIM:SCAL": ("TIM:SCAL", "TIM:OFFS")}.get(key, (key,))
    if key.endswith("SCAL") and key != "TIM:SCAL":
        keys = (key, key[:6] + "OFFS", "TRIG:EDGE:LEV")
    return h.kept(*keys)


def loop_times(h, n: int, lines: list[str], key: str) -> list[float]:
    """A line and *IDN? at once behind it: its reply comes when the line has run. In milliseconds, turn by turn."""
    pause = MODE_PAUSE if key == "SYST:MODE" else 0.06  # past the redraw: the line itself is timed
    if key == "SYST:MODE":
        time.sleep(pause)
    else:
        ask, seen = "TRIG:STAT?" if key == "RUN" else key + "?", []
        for ln in lines:
            h.write(ln)
            time.sleep(pause)
            now = h.query(ask)
            seen.append(now == "STOP" if key == "RUN" else now)
        if seen[0] == seen[1]:
            raise SystemExit(f"{lines[0]!r} and {lines[1]!r} change nothing here ({ask} {now})")
    ts = []
    for i in range(n):
        t0 = time.perf_counter()
        h._send(lines[i % 2])
        h.query("*IDN?")
        ts.append((time.perf_counter() - t0) * 1000)
        time.sleep(pause)
    return ts


def loop(h, n: int | None, lines: list[str]) -> str:
    key = vet(h, lines)
    n = max(2, n or (10 if key == "SYST:MODE" else 200))
    with loop_kept(h, key):
        ts = loop_times(h, n, lines, key)
    out = []
    for i, line in enumerate(lines):  # apart: Stop and Run, or two screens, cost different times
        t = sorted(ts[i::2])
        out.append(f"{line!r} and *IDN? ms: median {statistics.median(t):6.3f}  p90 {t[int(0.9 * len(t))]:6.3f}  max {t[-1]:6.3f}")
    return "\n".join(out)


HOLD_KEPT = ("TIM:SCAL", "TIM:OFFS", "CHAN1:SCAL", "CHAN1:OFFS", "TRIG:EDGE:LEV")  # all an arrow can move under F1-F3


def hold_ready(h) -> None:
    """On the scope screen: ends the run where an arrow would move something HOLD_KEPT doesn't have."""
    if h.query("CHAN2:DISP?") != "0":
        raise SystemExit("--hold: turn CH2 off first (no command tells which channel the arrows act on)")
    if h.query("DISP:CONT? TIMECURSORS").split(",")[0].strip() != "0":
        raise SystemExit("--hold: turn the cursors off first")
    if struct.unpack_from("<I", h.query_ieee(":DEBug:STATus?"), 0x8C)[0] & 0x7F:  # ui_state (main.c): the menu's depth
        raise SystemExit("--hold: close the menu first")


def held(h, key: str) -> None:
    back = {"RIGHT": "LEFT", "LEFT": "RIGHT", "UP": "DOWN", "DOWN": "UP"}
    hold_ready(h)
    print("still:         " + rates(h, 2.0))
    for k in (key, back[key]) * 3:
        h.write(f":SYSTem:KEY {k},3000")
        time.sleep(0.7)  # past the first repeat, 0.4 s in
        print(f"{k + ' held:':15}" + rates(h, 2.0))
        time.sleep(0.8)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--n", type=int, help="queries per phase (200; SYST:MODE 10)")
    ap.add_argument("--log", action="store_true", help="print the ui: and lcd lines of the debug log")
    ap.add_argument("--screen", choices=("scope", "meter", "gen"), default="scope")
    ap.add_argument("--heavy", choices=("one", "both"), help="scope: eight measurements (or Both) and the cursors")
    ap.add_argument("--loop", nargs=2, metavar="LINE", help="time these two lines in turn, *IDN? behind each")
    ap.add_argument("--hold", choices=("UP", "DOWN", "LEFT", "RIGHT"), help="the main loop while this arrow is held")
    args = ap.parse_args()
    with hds25s.HDS25S() as h:
        print(h.idn())
        if args.loop:
            print(loop(h, args.n, args.loop))
            return 0
        if args.hold:
            with h.kept(*HOLD_KEPT):
                held(h, args.hold)
            return 0
        args.n = args.n or 200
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
