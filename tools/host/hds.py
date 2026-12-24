#!/usr/bin/env python3
"""CLI for Owon's HDS25, HDS242 and HDS272 (USB, or --ble for the internal bridge): status, capture, meter, generator, raw SCPI."""
from __future__ import annotations

import argparse
import datetime
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from hds25s import AWG_MODES, DMM_CONF, HDS25S, HDS25SError  # noqa: E402

OUT = Path(__file__).resolve().parents[2] / "out"


def cmd_status(s: HDS25S, a):
    print(s.idn())
    h = s.settings()
    print(f"timebase {h['timebase_s']:g} s/div  offset {h['offset_s']:g} s  {h['rate_hz']:g} Sa/s")
    for ch, c in enumerate(h["channels"], 1):
        print(f"CH{ch} {'on ' if c['on'] else 'off'} {c['coupling']} {c['scale_v']:g} V/div probe {c['probe']}X "
              f"offset {c['offset_v']:g} V{'  BW limit' if c['bwl'] else ''}")
    t = h["trigger"]
    print(f"trigger {t['source']} {t['slope']} {t['level_v']:g} V {t['sweep']} {t['coupling']}  status {t['status']}")
    return h


def cmd_capture(s: HDS25S, a):
    import numpy as np
    h = s.settings()
    chans = a.ch or [i + 1 for i, c in enumerate(h["channels"]) if c["on"]]
    data = {ch: s.waveform(ch) for ch in chans}
    OUT.mkdir(exist_ok=True)
    stem = OUT / (a.name or datetime.datetime.now().strftime("capture_%Y%m%d_%H%M%S"))
    t = next(iter(data.values()))[0]
    np.savetxt(stem.with_suffix(".csv"), np.column_stack([t] + [v for _, v in data.values()]), delimiter=",",
               header="t_s," + ",".join(f"ch{c}_v" for c in data), comments="", fmt="%.6g")
    stem.with_suffix(".json").write_text(json.dumps(h, indent=1))
    if not a.no_plot:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        fig, ax = plt.subplots(figsize=(10, 5))
        for ch, (tt, v) in data.items():
            ax.plot(tt * 1e3, v, label=f"CH{ch}")
        ax.set_xlabel("time (ms)")
        ax.set_ylabel("V")
        ax.grid(alpha=0.3)
        ax.legend()
        fig.tight_layout()
        fig.savefig(stem.with_suffix(".png"), dpi=120)
    for ch, (_, v) in data.items():
        print(f"CH{ch}: {len(v)} samples, min {v.min():.4g} V, max {v.max():.4g} V, mean {v.mean():.4g} V")
    print(f"wrote {stem}.csv/.json" + ("" if a.no_plot else "/.png"))


def cmd_segments(s: HDS25S, a):
    import numpy as np
    n = int(s.query(":WAV:SEGM:COUN?"))
    if not n:
        raise HDS25SError("no segments held: Acquire > Segments, and stop the scope")
    shown = int(s.query(":ACQ:SEGM:IND?"))
    chans = a.ch or [i + 1 for i, c in enumerate(s.settings()["channels"]) if c["on"]]
    OUT.mkdir(exist_ok=True)
    stem = OUT / (a.name or datetime.datetime.now().strftime("segments_%Y%m%d_%H%M%S"))
    times = []
    for i in range(1, n + 1):
        s.write(f":ACQ:SEGM:IND {i}")
        times.append(s.query(":WAV:SEGM:TTAG?"))  # its error while the scope runs: nothing written
        float(times[-1])
        data = {ch: s.waveform(ch) for ch in chans}
        t = next(iter(data.values()))[0]
        np.savetxt(f"{stem}_{i:03d}.csv", np.column_stack([t] + [v for _, v in data.values()]), delimiter=",",
                   header="t_s," + ",".join(f"ch{c}_v" for c in data), comments="", fmt="%.6g")
    s.write(f":ACQ:SEGM:IND {shown}")
    Path(f"{stem}_times.csv").write_text("segment,t_s\n" + "".join(f"{i},{t}\n" for i, t in enumerate(times, 1)))
    print(f"wrote {n} segments to {stem}_001.csv and on, their times to {stem}_times.csv")


def cmd_dmm(s: HDS25S, a):
    if a.func:
        s.dmm_set_function(a.func)
        time.sleep(1)
    if a.range:
        s.dmm_set_range(a.range)
        time.sleep(1)
    func = s.dmm_function()
    print(f"# {func}, range {s.dmm_range()} (base units; inf = OL)", file=sys.stderr)
    for i in range(a.n):
        print(f"{time.time():.3f},{s.dmm_read(func):.6g}", flush=True)
        if i + 1 < a.n:
            time.sleep(a.interval)


def cmd_awg(s: HDS25S, a):
    s.awg_set(a.mode, a.freq, a.ampl, a.offs, {"on": True, "off": False}.get(a.output), duty=a.duty,
              symmetry=a.symmetry, high=a.high, low=a.low)
    time.sleep(0.3)
    for k, v in s.awg_get().items():
        print(f"{k:8} {v}")


def cmd_set(s: HDS25S, a):
    if a.timebase:
        s.set_timebase(a.timebase)
    if a.offset_s is not None:
        s.set_offset(a.offset_s)
    if a.ch:
        s.set_channel(a.ch, {"on": True, "off": False}.get(a.display), a.scale, a.offset, a.coupling, a.probe,
                      {"on": True, "off": False}.get(a.bwl))
    s.set_trigger(slope=a.trig_slope, level=a.trig_level, source=a.trig_source, sweep=a.trig_sweep)
    time.sleep(0.5)
    cmd_status(s, a)


def cmd_meas(s: HDS25S, a):
    for item in ("FREQuency", "PERiod", "PKPK", "VAMP", "AVERage", "RMS", "MAXimum", "MINimum"):
        print(f"CH{a.ch} {item:10} {s.measure(a.ch, item):.6g}")


def show_reply(data: bytes) -> str:
    """A reply as text; a binary one (a block, as USB and BLE give it) as its length and first bytes in hex."""
    try:
        text = data.decode("utf-8")
        if all(c.isprintable() or c in "\r\n\t" for c in text):
            return text.rstrip()
    except UnicodeDecodeError:
        pass
    head = data[:48].hex(" ")
    return f"<{len(data)} bytes binary> {head}{' ...' if len(data) > 48 else ''}"


def cmd_query(s: HDS25S, a):
    for c in a.cmds:
        if c.endswith("?") or "?" in c.split(" ", 1)[0]:  # a query, with or without parameters
            print(show_reply(s.query_raw(c)))
        else:
            s.write(c)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--ble", action="store_true", help="through the internal BLE bridge (isolated) instead of USB")
    p.add_argument("--ble-name", default="HDS25S", help="the bridge's BLE name (default HDS25S)")
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("status", help="identity and current scope settings")
    c = sub.add_parser("capture", help="screen waveform to out/<name>.csv, .json, .png")
    c.add_argument("--ch", type=int, action="append", choices=[1, 2], help="channel (default: displayed ones)")
    c.add_argument("--name", help="output file stem")
    c.add_argument("--no-plot", action="store_true")
    g = sub.add_parser("segments", help="every segment of a stopped scope to out/<name>_NNN.csv, and their trigger times")
    g.add_argument("--ch", type=int, action="append", choices=[1, 2], help="channel (default: displayed ones)")
    g.add_argument("--name", help="output file stem")
    d = sub.add_parser("dmm", help="multimeter readings as CSV (unix time, value)")
    d.add_argument("-n", type=int, default=1)
    d.add_argument("--interval", type=float, default=0.5, help="seconds between readings")
    d.add_argument("--func", type=str.upper, choices=list(DMM_CONF), help="set first (meter screen must be up)")
    d.add_argument("--range", help="AUTO, a 1-based index, or a label such as 20V, 200mV, 2kOHM")
    w = sub.add_parser("awg", help="show, or set then show, the signal generator")
    w.add_argument("--mode", choices=AWG_MODES)
    w.add_argument("--freq", type=float, help="Hz")
    w.add_argument("--ampl", type=float, help="Vpp at a High-Z load")
    w.add_argument("--offs", type=float, help="V")
    w.add_argument("--output", choices=["on", "off"])
    w.add_argument("--duty", type=float, help="%%, PULS only")
    w.add_argument("--symmetry", type=float, help="%% rising, RAMP only")
    w.add_argument("--high", type=float, help="high time in seconds, TIM only")
    w.add_argument("--low", type=float, help="low time in seconds, TIM only")
    st = sub.add_parser("set", help="change scope settings, then show status")
    st.add_argument("--timebase", help="s/div, e.g. 200us or 2e-4 (the nearest of the scope's steps)")
    st.add_argument("--offset-s", type=float, help="horizontal position of the trigger point, seconds")
    st.add_argument("--ch", type=int, choices=[1, 2], help="channel for the options below")
    st.add_argument("--display", choices=["on", "off"])
    st.add_argument("--scale", type=float, help="V/div at the probe tip")
    st.add_argument("--offset", type=float, help="trace position, volts at the probe tip")
    st.add_argument("--coupling", type=str.upper, choices=["DC", "AC", "GND"])
    st.add_argument("--bwl", choices=["on", "off"], help="the ~20 MHz bandwidth limit")
    st.add_argument("--probe", type=int, choices=[1, 10, 100, 1000])
    st.add_argument("--trig-slope", choices=["POS", "NEG"])
    st.add_argument("--trig-level", type=float, help="volts at the probe tip")
    st.add_argument("--trig-source", type=int, choices=[1, 2])
    st.add_argument("--trig-sweep", choices=["AUTO", "NORM", "SING"])
    m = sub.add_parser("meas", help="the scope's own measurements of a channel")
    m.add_argument("--ch", type=int, choices=[1, 2], default=1)
    q = sub.add_parser("query", help="send raw commands; queries (ending in ?) print the reply")
    q.add_argument("cmds", nargs="+")
    a = p.parse_args()
    try:
        with HDS25S(ble=a.ble_name if a.ble else None) as s:   # locks before connecting
            globals()[f"cmd_{a.cmd}"](s, a)
    except HDS25SError as e:
        sys.exit(f"error: {e}")


if __name__ == "__main__":
    main()
