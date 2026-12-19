#!/usr/bin/env python3
"""Read the open firmware's debug log (`log_printf`, src/log.c) through the BLE bridge.

The scope keeps log lines in RAM and sends them only as the reply to `LOG?`: the bridge light-sleeps between
commands and would lose anything unsolicited. So this polls, prints each line with the Mac's time and appends it
to out/blelog/<start time>.log. Lines starting with `!` are this tool's own notes. Refuses the stock firmware
(it has no `LOG?`, and unknown queries can wedge it). Reconnects after a link loss, e.g. when the scope resets.

    python tools/host/blelog.py                   # until Ctrl-C
    python tools/host/blelog.py -t 60 --interval 0.5
"""
from __future__ import annotations

import argparse
import datetime
import pathlib
import re
import sys
import time

try:  # inside the bench package, else run from this folder
    from . import hds25s
except ImportError:
    import hds25s

OUT = pathlib.Path(__file__).resolve().parents[2] / "out" / "blelog"
# The trailer can't be mistaken for a log line: those all start with the scope's uptime in ms
END = re.compile(rb"(?m)^LOG END (\d+) (\d+)\r?\n")


def parse_dump(buf: bytes) -> tuple[list[str], int, int] | None:
    """(lines, lines the scope dropped, bytes lost on the way) once buf holds a whole LOG? reply, else None."""
    m = END.search(buf)
    if m is None:
        return None
    body = buf[:m.start()]
    return body.decode("ascii", "replace").splitlines(), int(m.group(2)), int(m.group(1)) - len(body)


def poll(scope: hds25s.HDS25S) -> tuple[list[str], int, int]:
    """One LOG? and its whole reply. The bridge splits it into notifications anywhere, so read to LOG END."""
    scope.write("LOG?")
    buf = b""
    while (dump := parse_dump(buf)) is None:
        try:
            buf += scope.link.more(scope.timeout_ms)
        except TimeoutError:
            raise hds25s.HDS25SError(f"LOG? reply stopped after {len(buf)} bytes, before its LOG END") from None
    return dump


def check_identity(scope: hds25s.HDS25S) -> str:
    try:
        idn = scope.query("*IDN?")
    except hds25s.HDS25SError as e:
        raise SystemExit(f"no identity from the scope ({e}): is a FreeHDS image with the log running?")
    if not hds25s.is_open_idn(idn):
        raise SystemExit(f"scope runs {idn!r}, not FreeHDS (or an old name of it): stock has no LOG?, and unknown queries "
                         "can wedge it")
    return idn


def run(name: str, seconds: float, interval: float, out_dir: pathlib.Path = OUT):
    out_dir.mkdir(parents=True, exist_ok=True)
    path = out_dir / f"{datetime.datetime.now():%Y%m%d-%H%M%S}.log"
    end = time.monotonic() + seconds if seconds else None
    lockf = hds25s._lock()  # held across reconnects, before any link is built
    try:
        with open(path, "a") as f:
            def emit(text: str):
                line = f"{datetime.datetime.now():%H:%M:%S.%f}"[:-3] + "  " + text
                print(line, flush=True)
                f.write(line + "\n")
                f.flush()

            while end is None or time.monotonic() < end:
                try:
                    scope = hds25s.HDS25S(ble=name, lock=False)
                except hds25s.HDS25SError as e:
                    emit(f"! {e}")
                    time.sleep(2)
                    continue
                try:
                    emit(f"! connected: {check_identity(scope)}")
                    while end is None or time.monotonic() < end:
                        lines, dropped, lost = poll(scope)
                        for line in lines:
                            emit(line)
                        if dropped:
                            emit(f"! scope dropped {dropped} lines (its buffer was full: poll more often)")
                        if lost:
                            emit(f"! {lost} bytes went missing between the scope and this Mac")
                        time.sleep(interval)
                except hds25s.HDS25SError as e:
                    emit(f"! {e}: reconnecting")
                finally:
                    scope.close()
    except KeyboardInterrupt:
        pass
    finally:
        lockf.close()
        print(f"saved {path}", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-t", type=float, default=0, help="seconds to run (default: until Ctrl-C)")
    ap.add_argument("--interval", type=float, default=0.25, help="seconds between polls")
    ap.add_argument("--name", default="HDS25S", help="the bridge's BLE name")
    a = ap.parse_args()
    try:
        run(a.name, a.t, a.interval)
    except hds25s.BusyError as e:
        raise SystemExit(str(e))


if __name__ == "__main__":
    main()
