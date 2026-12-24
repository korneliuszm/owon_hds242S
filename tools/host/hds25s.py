"""Owon's HDS25, HDS242 and HDS272 over USB (raw bulk SCPI, no USBTMC) or the internal BLE bridge. Commands: docs/scpi.md."""
from __future__ import annotations

import contextlib
import datetime
import fcntl
import math
import os
import pathlib
import re
import time

import numpy as np
import usb.backend.libusb1
import usb.core
import usb.util

if __package__:
    from .memdepth import depth_back
else:
    from memdepth import depth_back

VID, PID = 0x5345, 0x1234  # stock firmware
# FreeHDS: main image and loaders on a pid.codes test ID, shared with other devices, so the product string must match
OPEN_IDS = [(0x1209, 0x0002)]
# The open firmware is FreeHDS (OpenHDS until 2026-12-04, OpenScopemeter until 2026-12-01): all are accepted (USB product
# string, *IDN? prefix), as units in the field still report the old ones
OPEN_NAMES = ("FreeHDS", "OpenHDS", "OpenScopemeter")
WAKE_EXTRA_MS = 1000  # wake(): how long a retried *IDN? waits for the first try's late reply (review 2026-12-01)
LIBUSB = ["/opt/homebrew/lib/libusb-1.0.dylib", "/usr/local/lib/libusb-1.0.dylib"]
DIVS_H = 12          # horizontal divisions on screen
COUNTS_PER_DIV = 25  # vertical: int8 sample counts per division
SI = {"n": 1e-9, "u": 1e-6, "µ": 1e-6, "m": 1e-3, "": 1.0, "k": 1e3, "K": 1e3, "M": 1e6, "G": 1e9}
AWG_MODES = ["SIN", "SQU", "RAMP", "PULS", "TRI", "TIM"]  # SOURce:FUNCtion words (OpenOSC's, PULSe and TIMed ours)
# FUNC? replies -> our short names; and the CONF command for each
DMM_NAMES = {"VOLT": "DCV", "VOLT AC": "ACV", "CURR": "DCA", "CURR AC": "ACA", "RES": "RES", "CONT": "CONT",
             "DIOD": "DIOD", "CAP": "CAP"}
DMM_CONF = {"DCV": "CONF:VOLT:DC", "ACV": "CONF:VOLT:AC", "DCMV": "CONF:MVOL:DC", "ACMV": "CONF:MVOL:AC",
            "DCA": "CONF:CURR:DC", "ACA": "CONF:CURR:AC", "DCMA": "CONF:MCUR:DC", "ACMA": "CONF:MCUR:AC",
            "RES": "CONF:RES", "CONT": "CONF:CONT", "DIOD": "CONF:DIOD", "CAP": "CONF:CAP",
            "FREQ": "CONF:VOLT:AC"}
DMM_UNITS = {"DCV": "V", "ACV": "V", "DCA": "A", "ACA": "A", "RES": "Ω", "CAP": "F"}


# kept(): what decides another setting's unit or limit goes back first. Volts are at the probe tip, the generator's
# largest Vpp hangs on its load, an offset and the trigger level on the V/div; TRIG:SWE SING ends the run
GIVE_BACK = {"PROB": 0, "LOAD": 0, "SCAL": 1, "FUNC": 1, "SOUR": 1, "SLOP": 3, "MDEP": 3, "LEV": 3, "SWE": 4, "OUTP": 5}


LOCK_PATH = pathlib.Path.home() / ".cache" / "hds25s.lock"


def is_open_idn(idn: str) -> bool:
    """*IDN? of the open firmware (or its loader): "FreeHDS,HDS25S,..." or an old name (OPEN_NAMES)."""
    return idn.startswith(tuple(f"{n}," for n in OPEN_NAMES))


class HDS25SError(Exception):
    pass


class BusyError(HDS25SError):
    pass


def _lock():
    """One session at a time, over USB or BLE: two would interleave commands and replies."""
    LOCK_PATH.parent.mkdir(parents=True, exist_ok=True)
    f = open(LOCK_PATH, "a+")
    try:
        fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        f.seek(0)
        who = f.read().strip() or "unknown"
        f.close()
        raise BusyError(f"the scope is in use by another process ({who})") from None
    f.truncate(0)
    f.write(f"pid {os.getpid()}")
    f.flush()
    return f


def parse_si(text: str) -> float:
    """'200mV', '20us', '25MSa/s', '1.40V', '10X' -> float in base units."""
    m = re.fullmatch(r"\s*([-+]?[\d.]+(?:[eE][-+]?\d+)?)\s*([nuµmkKMG]?)\s*[A-Za-z/]*\s*", text)
    if not m:
        raise ValueError(f"can't parse {text!r}")
    return float(m.group(1)) * SI[m.group(2)]


def _same(a: str, b: str) -> bool:
    """Two replies for the same setting: the same text, or numbers within 1 %."""
    try:
        return a == b or math.isclose(float(a), float(b), rel_tol=0.01, abs_tol=1e-12)
    except ValueError:
        return False


def _range_label(full: float, unit: str) -> str:
    """A range's full scale as the screen labels it: 0.2, 'V' -> '200mV'; 2000, 'Ω' -> '2kΩ'."""
    for prefix, mult in (("M", 1e6), ("k", 1e3), ("", 1.0), ("m", 1e-3), ("u", 1e-6), ("n", 1e-9)):
        if full >= mult * 0.999:
            return f"{full / mult:.4g}{prefix}{unit}"
    return f"{full:g}{unit}"


def _num(x: float) -> str:
    """Plain decimal: the scope ignores exponent notation such as 9.9e-05."""
    return f"{x:.9f}".rstrip("0").rstrip(".") or "0"


def _backend():
    lib = next((p for p in LIBUSB if os.path.exists(p)), None)
    # None lets pyusb search the system paths (Linux)
    return usb.backend.libusb1.get_backend(find_library=lambda _: lib) if lib else None


def _find(backend):
    """Stock's device, else ours: an OPEN_IDS device whose product string is "<name> HDS25S", a name in OPEN_NAMES (reading it opens
    the device briefly, so only call this with the lock held)."""
    dev = usb.core.find(idVendor=VID, idProduct=PID, backend=backend)
    if dev is not None:
        return dev
    for vid, pid in OPEN_IDS:
        for d in usb.core.find(find_all=True, idVendor=vid, idProduct=pid, backend=backend) or []:
            try:
                if d.product in OPEN_NAMES or d.product in (f"{n} HDS25S" for n in OPEN_NAMES):  # "FreeHDS" from 0.21.1
                    return d
            except (ValueError, usb.core.USBError, NotImplementedError):
                continue
    return None


class UsbLink:
    """The scope's USB port. Links: write(bytes); reply()/more() raise TimeoutError; drain(); close()."""
    binary = True  # binary block replies (waveforms, header) arrive whole

    def __init__(self):
        self.dev = _find(_backend())
        if self.dev is None:
            raise HDS25SError("HDS25S not found (5345:1234, or the open firmware's 1209:0002); "
                              "is USB connected?")
        self._configure()
        intf = self.dev.get_active_configuration()[(0, 0)]
        is_out = lambda e: usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_OUT
        self.ep_out = usb.util.find_descriptor(intf, custom_match=is_out)
        self.ep_in = usb.util.find_descriptor(intf, custom_match=lambda e: not is_out(e))

    def _configure(self):
        """Select configuration 1 only if it is not active: the open firmware is a composite device (drive and serial port
        besides this interface), and setting the active configuration again would reset the host's drivers on those."""
        try:
            if self.dev.get_active_configuration().bConfigurationValue == 1:
                return
        except usb.core.USBError:
            pass
        self.dev.set_configuration()

    def close(self):
        usb.util.dispose_resources(self.dev)

    def write(self, data: bytes, timeout_ms: int, response: bool = True):
        self.ep_out.write(data, timeout=timeout_ms)  # `response` only matters over BLE

    def reply(self, timeout_ms: int) -> bytes:
        """One whole reply: a single bulk read returns it."""
        try:
            return bytes(self.ep_in.read(65536, timeout=timeout_ms))
        except usb.core.USBTimeoutError:
            raise TimeoutError from None

    more = reply

    def drain(self):
        try:
            while self.ep_in.read(65536, timeout=50):
                pass
        except usb.core.USBTimeoutError:
            pass


class HDS25S:
    def __init__(self, timeout_ms: int = 2000, link=None, lock=True, ble: str | None = None,
                 clock: bool | None = None):
        """USB by default; `ble`: the internal BLE bridge's name, connected only once the lock is held.
        `link`: a ready link (tests); it is closed if the scope is busy. `clock`: set the scope's clock from this
        computer's (sync_clock); by default on the links this class opens, not on a given one."""
        sync = link is None if clock is None else clock
        try:
            self._lockf = _lock() if lock else None
        except BusyError:
            if link is not None:
                link.close()
            raise
        self.link = None
        self._open_fw = None  # whether the scope runs OpenHDS (binary_ok), asked once
        try:
            if link is None and ble:
                try:  # inside the bench package, else run from this folder
                    from .hds25s_ble import BleLink
                except ImportError:
                    from hds25s_ble import BleLink
                link = BleLink(ble)
            self.link = link or UsbLink()
            self.timeout_ms = timeout_ms
            self.link.drain()  # a stale reply left by an earlier session
            if ble:
                self.wake()
            if sync:
                self.sync_clock()
        except BaseException:
            if link is not None:
                self.link = link  # the caller's link: close it too
            self.close()
            raise

    def close(self):
        try:
            if self.link is not None:
                self.link.close()
        finally:
            if self._lockf:
                self._lockf.close()
                self._lockf = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    # --- transport -------------------------------------------------------------------------------

    def _send(self, cmd: str):
        # Without the \n, set commands are applied only sometimes (2026-11-23)
        self.link.write(cmd.encode("ascii") + b"\n", self.timeout_ms)

    def write(self, cmd: str):
        self._send(cmd)
        time.sleep(0.01)  # owowon paces writes >= 10 ms apart

    def burst(self, lines: list[str], timeout_ms: int | None = None):
        """Lines back to back in one go; over BLE as writes without response (no reply is read here)."""
        data = b"".join(line.encode("ascii") + b"\n" for line in lines)
        self.link.write(data, timeout_ms or self.timeout_ms, response=False)

    def reply(self, timeout_ms: int | None = None) -> bytes:
        """The next reply, after burst(); TimeoutError if none comes."""
        return self.link.reply(timeout_ms or self.timeout_ms)

    def query_raw(self, cmd: str, timeout_ms: int | None = None) -> bytes:
        self._send(cmd)
        try:
            return self.link.reply(timeout_ms or self.timeout_ms)
        except TimeoutError:
            raise HDS25SError(f"no reply to {cmd!r} (unknown commands get none, and can wedge the "
                              "scope until it is power-cycled)") from None

    def query(self, cmd: str) -> str:
        reply = self.query_raw(cmd).decode("utf-8", "replace").strip()  # ranges use Ω
        if reply == "error":
            raise HDS25SError(f"scope rejected {cmd!r}")
        return reply

    def wake(self):
        """Over BLE, the first line after the bridge wakes was once lost (a framing glitch drops the scope's receive pass;
        docs/todo.md): ask *IDN? first, twice at most, which also settles binary_ok."""
        for attempt in range(2):
            self._send("*IDN?")
            try:
                idn = self.link.reply(self.timeout_ms).decode("ascii", "replace")
            except TimeoutError:
                continue
            if attempt:  # the first try's reply may only have been late: two replies, one still to come
                try:
                    self.link.reply(WAKE_EXTRA_MS)
                except TimeoutError:
                    pass
                self.link.drain()
            self._open_fw = is_open_idn(idn)
            return
        raise HDS25SError("no reply to *IDN? over BLE, asked twice: is the scope on?")

    def sync_clock(self) -> bool:
        """The scope's date and time from this computer's: UTC, the local offset, and now as the setting's stamp (the
        newest setting wins against the BLE bridge's copy). OpenHDS 0.15 and later; False, sending nothing, for stock
        (an unknown command can wedge it), and False for an older OpenHDS or its loader, which answer "error"."""
        if self._open_fw is None:
            self._open_fw = is_open_idn(self.query_raw("*IDN?").decode("ascii", "replace"))
        if not self._open_fw:
            return False
        now = int(time.time())
        offset = datetime.datetime.now().astimezone().utcoffset() or datetime.timedelta()
        tz = round(offset.total_seconds() / 60)
        reply = self.query_raw(f":SYST:CLOC:SYNC? {now},{tz},{now}").decode("ascii", "replace").strip()
        if reply == "error":
            return False
        return reply.split(",")[0].isdigit()

    def binary_ok(self) -> bool:
        """Binary replies reach us: over USB always; over BLE only from the open firmware, which sends them as base64
        lines on its UART that the bridge (or hds25s_ble, for an older bridge) decodes; stock's UART cuts them at a zero byte."""
        if self.link.binary:
            return True
        if not getattr(self.link, "b64", False):
            return False
        if self._open_fw is None:
            self._open_fw = is_open_idn(self.query_raw("*IDN?").decode("ascii", "replace"))
        return self._open_fw

    def query_ieee_bytes(self, data: bytes, timeout_ms: int | None = None) -> bytes:
        """The data of an IEEE 488.2 block whose start has been read already; the rest is read as needed."""
        if data[:1] != b"#" or len(data) < 2 or not data[1:2].isdigit():
            raise HDS25SError(f"not a block reply: {data[:16]!r}")
        d = int(data[1:2])
        n, start = int(data[2:2 + d] or 0), 2 + d
        while len(data) < start + n:
            try:
                data += self.link.more(timeout_ms or self.timeout_ms)
            except TimeoutError:
                raise HDS25SError(f"block reply stopped at {len(data) - start} of {n} bytes") from None
        return data[start:start + n]

    def query_ieee(self, cmd: str, timeout_ms: int | None = None) -> bytes:
        """IEEE 488.2 block reply, "#<digits><length>" then the data."""
        if not self.binary_ok():
            raise HDS25SError(f"{cmd!r} needs USB: the scope's UART cuts binary replies at the first zero byte")
        try:
            return self.query_ieee_bytes(self.query_raw(cmd, timeout_ms), timeout_ms)
        except HDS25SError as e:
            raise HDS25SError(f"{cmd!r}: {e}") from None

    # --- scope (OpenOSC's names: TIM, CHAN<n>, TRIG, ACQ, WAV; values in SI units) ---------------------

    def idn(self) -> str:
        return self.query("*IDN?")

    @contextlib.contextmanager
    def kept(self, *keys: str):
        """Around a check: the scope screen is shown, and these settings, the screen and run or stop are given back on
        every exit, then read again. HDS25SError names what was not taken (printed instead when the check itself failed)."""
        mode = self.query("SYST:MODE?")
        if mode != "SCOP":
            self.write("SYST:MODE SCOP")
            time.sleep(0.3)
        stopped = self.query("TRIG:STAT?") == "STOP"
        was = {k: self.query(k + "?") for k in keys}
        # A WAV:STOP never set answers the record's length: given back as that, it would cut every longer record after
        depth = self.query("ACQ:MDEP?") if "WAV:STOP" in was else ""
        # ours: a power of two below its 64K (stock's 8000 is its whole); one set to the depth on purpose ends there anyway
        whole = depth.isdigit() and was["WAV:STOP"] == depth and int(depth) < 65536 and int(depth) & (int(depth) - 1) == 0
        if stopped and "ACQ:MDEP" in was:  # the shown record's length: the next one's, as its settings have it
            self.write("RUN")
            was["ACQ:MDEP"] = self.query("ACQ:MDEP?")
        try:
            yield was
        except BaseException:
            try:
                self.link.drain()  # a reply the check no longer waited for
                left = self._give_back(was, mode, stopped)
                self._stop_whole(whole)
            except (HDS25SError, OSError) as e:
                left = [str(e)]
            if left:
                print("not given back: " + "; ".join(left))
            raise
        left = self._give_back(was, mode, stopped)
        self._stop_whole(whole)
        if left:
            raise HDS25SError("not given back: " + "; ".join(left))

    def _stop_whole(self, whole: bool) -> None:
        """WAV:STOP at our gateware's longest record, which every shorter one takes as its own end."""
        if whole:
            self.write("WAV:STOP 65536")

    def _give_back(self, was: dict[str, str], mode: str, stopped: bool) -> list[str]:
        if "OUTP" in was:
            self.write("OUTP OFF")  # until its settings are back
        if self.query("SYST:MODE?") != "SCOP":
            self.write("SYST:MODE SCOP")
            time.sleep(0.3)
        self.write("RUN")           # a stopped scope takes no V/div or position
        order = sorted(was, key=lambda k: GIVE_BACK.get(k.split(":")[-1], 2))
        whole = depth_back(was)
        for cmd in whole + [f"{k} {was[k]}" for k in order if not (whole and k == "ACQ:MDEP")]:
            self.write(cmd)
        left = [f"{k} is {now}, was {was[k]}" for k in order if not _same(now := self.query(k + "?"), was[k])]
        if stopped:
            self.write("STOP")
        if mode != "SCOP":
            self.write(f"SYST:MODE {mode}")
        return left

    def settings(self) -> dict:
        """The scope's settings, one query each: timebase (s/div), offset (s), rate (Sa/s), run state,
        channels (on, V/div and offset at the probe tip, probe, coupling) and trigger."""
        f = lambda cmd: float(self.query(cmd))  # noqa: E731
        out = {"timebase_s": f("TIM:SCAL?"), "offset_s": f("TIM:OFFS?"), "rate_hz": f("ACQ:SRAT?"),
               "trigger": {"status": self.trigger_status(), "source": self.query("TRIG:EDGE:SOUR?"),
                           "slope": self.query("TRIG:EDGE:SLOP?"), "level_v": f("TRIG:EDGE:LEV?"),
                           "sweep": self.query("TRIG:SWE?"), "coupling": self.query(":TRIGger:COUPling?")},
               "channels": []}
        for ch in (1, 2):
            out["channels"].append({"on": self.query(f"CHAN{ch}:DISP?") == "1", "scale_v": f(f"CHAN{ch}:SCAL?"),
                                    "offset_v": f(f"CHAN{ch}:OFFS?"), "probe": int(f(f"CHAN{ch}:PROB?")),
                                    "coupling": self.query(f"CHAN{ch}:COUP?"),
                                    "bwl": self.query(f"CHAN{ch}:BWL?") == "1"})
        return out

    # Menu settings OpenOSC has no command for (firmware src/menu_scpi.c); MEAS:SHOW names: COUN, FREQ, PER, VPP,
    # VMAX, VMIN, VAVG, VRMS, RTIM, FTIM, PDUT
    _MENU = {"acquire": "ACQ:TYPE", "meas_source": "MEAS:SOUR", "meas_items": "MEAS:SHOW", "meas_panel": "MEAS:DISP",
             "beep": "SYST:BEEP", "roll": "ACQ:ROLL", "meter_trend": "SYST:DMM:TREN:DISP", "meter_debug": "SYST:DMM:DEB"}
    # Rows OpenOSC names: <menu>:CONT <row>,<index> (reply index,"name"), and SYST:SET "<path>",<JSON value>
    _CONT = {"meas_span": ("MEAS", "BASIS"), "cursors": ("DISP", "TIMECURSORS"), "grid": ("DISP", "GRID")}
    _SET = {"brightness": "display.brightness", "wake": "power.wake"}

    def menu_settings(self) -> dict:
        """The menu settings as the scope replies (e.g. acquire NORM|PEAK, meas_items 'FREQ,VPP'); the CONT rows as
        their choice's name (grid 'On', meas_span 'Record'), brightness in percent (10-100), wake 'off|dmm|scope|both'."""
        out = {k: self.query(f"{cmd}?") for k, cmd in self._MENU.items()}
        for k, (menu, row) in self._CONT.items():
            out[k] = self.query(f"{menu}:CONT? {row}").split(",", 1)[-1].strip('"')
        for k, path in self._SET.items():
            v = self.query(f'SYST:SET? "{path}"')
            out[k] = v.strip('"') if v.startswith('"') else int(v)
        return out

    def set_menu(self, **kw):
        """Set menu settings by menu_settings()'s keys: acquire='PEAK', meas_items='FREQ,VPP' (or 'NONE'), grid=False,
        beep=True, roll='FORC', meas_span=1 (Record; an index or a bool), brightness=70 (percent, nearest of the ten
        levels), wake='both'."""
        for k, v in kw.items():
            if k in self._CONT:
                menu, row = self._CONT[k]
                self.write(f"{menu}:CONT {row},{int(v)}")
            elif k in self._SET:
                self.write(f'SYST:SET "{self._SET[k]}",' + (f'"{v}"' if isinstance(v, str) else str(int(v))))
            elif k in self._MENU:
                v = ("ON" if v else "OFF") if isinstance(v, bool) else v
                self.write(f"{self._MENU[k]} {v}")
            else:
                raise ValueError(f"unknown menu setting {k}")

    def preamble(self) -> dict:
        """WAV:PRE? of the source and window set: points, xinc, xorig, yinc, yorg, yref."""
        p = self.query("WAV:PRE?").split(",")
        return {"peak": p[1] == "1", "points": int(p[2]), "xinc": float(p[4]), "xorig": float(p[5]),
                "yinc": float(p[7]), "yorg": float(p[8]), "yref": float(p[9])}

    def record(self, ch: int, points: int = 0) -> tuple[dict, np.ndarray]:
        """One channel's record (WAV:DATA?): the preamble and the raw bytes; points 0 the whole window (8000
        values, under our gateware to 65536), else 100 or more points spread over it."""
        self.write(f"WAV:SOUR CHAN{ch}")
        self.write(f"WAV:POIN {points}")
        pre = self.preamble()
        data = np.frombuffer(self.query_ieee("WAV:DATA?"), dtype=np.uint8)
        return pre, data

    def counts(self, ch: int) -> tuple[dict, np.ndarray]:
        """The whole record as signed counts, 25 per division (the scope's own samples), and the preamble."""
        pre, data = self.record(ch)
        return pre, np.round((data.astype(float) - pre["yref"]) * 15 / 16).astype(int)

    def waveform(self, ch: int, points: int = 0) -> tuple[np.ndarray, np.ndarray]:
        """CH1/CH2 as (seconds, volts) from the record; t = 0 at the trigger point."""
        pre, data = self.record(ch, points)
        volts = (data.astype(float) - pre["yorg"] - pre["yref"]) * pre["yinc"]
        t = pre["xorig"] + np.arange(len(data)) * pre["xinc"]
        return t, volts

    def set_timebase(self, scale: float | str):
        """Seconds per division (the nearest of the scope's steps), e.g. 2e-4 or '200us'."""
        self.write(f"TIM:SCAL {scale if isinstance(scale, str) else _num(scale)}")

    def set_offset(self, seconds: float):
        """The trigger point's horizontal position, in seconds."""
        self.write(f"TIM:OFFS {_num(seconds)}")

    def set_channel(self, ch: int, display: bool | None = None, scale: float | None = None,
                    offset: float | None = None, coupling: str | None = None, probe: int | None = None,
                    bwl: bool | None = None):
        """scale and offset in volts at the probe tip; probe 1, 10, 100 or 1000; coupling DC|AC|GND; bwl the ~20 MHz limit."""
        if display is not None:
            self.write(f"CHAN{ch}:DISP {int(display)}")
        if probe is not None:
            self.write(f"CHAN{ch}:PROB {probe}")
        if scale is not None:
            self.write(f"CHAN{ch}:SCAL {_num(scale)}")
        if offset is not None:
            self.write(f"CHAN{ch}:OFFS {_num(offset)}")
        if coupling is not None:
            self.write(f"CHAN{ch}:COUP {coupling}")
        if bwl is not None:
            self.write(f"CHAN{ch}:BWL {'ON' if bwl else 'OFF'}")

    def set_trigger(self, slope: str | None = None, level: float | None = None, source: int | None = None,
                    sweep: str | None = None, coupling: str | None = None):
        """slope POS|NEG|EITH (EITH our gateware only), level in volts, source 1|2, sweep AUTO|NORM|SING
        (a stopped scope takes it at RUN; SING arms), coupling DC|AC|LFR (LFR our gateware only)."""
        if source is not None:
            self.write(f"TRIG:EDGE:SOUR CHAN{source}")
        if slope is not None:
            self.write(f"TRIG:EDGE:SLOP {slope}")
        if level is not None:
            self.write(f"TRIG:EDGE:LEV {_num(level)}")
        if sweep is not None:
            self.write(f"TRIG:SWE {sweep}")
        if coupling is not None:
            self.write(f":TRIGger:COUPling {coupling}")

    def trigger_status(self) -> str:
        """STOP, AUTO, TD (triggered) or WAIT."""
        return self.query("TRIG:STAT?")

    def measure(self, ch: int, item: str) -> float:
        """The FPGA's measurement in SI units: MAXimum MINimum PKPK VAMP AVERage RMS FREQuency PERiod PWIDth NWIDth
        RTIMe FTIMe; nan when invalid."""
        reply = self.query(f":MEASure:CHANnel{ch}:{item}?").strip()
        try:
            value = float(reply.lstrip("<>"))
        except ValueError:  # '?' invalid, 'OFF' channel off
            return float("nan")
        times = ("PER", "PWID", "NWID", "RTIM", "FTIM")
        return value * 1e-12 if item.upper().startswith(times) else value  # times reply in ps

    def mbdiag(self, command: str) -> str:
        """One Modbus diagnostics command, e.g. 'STAT 1', 'SUMM?' or 'DEV? 1' (V12)."""
        line = f":DEC:MODB:DIAG:{command}"
        if "?" in command:
            return self.query(line)
        self.write(line)
        return self.query(":DEC:MODB:DIAG:STAT?")

    def mbdiag_rows(self, table: str, device: int = 0):
        """Iterate history or a register map, advancing by the actual (buffer-limited) page size."""
        if table == "errors":
            prefix, limit = "ERR? ", 32
        elif table in ("holding", "input") and 1 <= device <= 247:
            kind = "HOLD" if table == "holding" else "INPUT"
            prefix, limit = f"MAP? {device},{kind},", 128
        else:
            raise ValueError("use errors, or holding/input with a device ID in 1..247")
        offset = 0
        while offset < limit:
            page = self.mbdiag(f"{prefix}{offset},8")
            if page == "NONE":
                break
            for row in page.split(";"):
                yield row.split(",")
                offset += 1

    def uart_scan(self, deep: bool = False) -> int:
        """Start a scan. Poll uart_scan_status until READY or ERROR."""
        old = self.uart_scan_status()["id"]
        self.write("DEC:UART:SCAN " + ("DEEP" if deep else "QUICK"))
        status = self.uart_scan_status()
        if status["id"] == old or not status["id"]:
            raise BusyError("Auto UART unavailable")
        return status["id"]

    def uart_scan_status(self) -> dict:
        state, session, count, reason = self.query("DEC:UART:SCAN:STAT?").split(",", 3)
        return dict(state=state, id=int(session), count=int(count), reason=reason)

    def uart_scan_results(self) -> list[dict]:
        status = self.uart_scan_status()
        if status["state"] != "READY":
            raise HDS25SError(f"Auto UART: {status}")
        results = []
        for i in range(1, status["count"] + 1):
            baud, measured, bits, parity, stop, pol, score, custom, ch = self.query(
                f"DEC:UART:SCAN:RES? {i}").split(",")
            fields = self.query(f"DEC:UART:SCAN:DET? {i}").split(",")
            metrics = dict(zip(("valid", "full", "parity_errors", "stop_errors", "cut", "records",
                                "limited", "uncertain"), map(int, fields[:8]), strict=True))
            metrics.update(zip(("fs", "low", "high", "threshold"), map(float, fields[8:]), strict=True))
            results.append(dict(id=status["id"], index=i, baud=int(baud), measured=int(measured),
                                bits=int(bits), parity=parity, stop=int(stop), polarity=pol, score=int(score),
                                custom=bool(int(custom)), channel=int(ch), metrics=metrics,
                                preview=bytes.fromhex(self.query(f"DEC:UART:SCAN:DATA? {i}"))))
        if self.uart_scan_status() != status:
            raise HDS25SError("Auto UART result expired")
        return results

    def uart_scan_apply(self, session: int, index: int):
        """Apply a one-based candidate from the specified session."""
        status = self.uart_scan_status()
        if status["id"] != session or not 1 <= index <= status["count"]:
            raise HDS25SError("Expired scan or invalid candidate")
        self.write(f"DEC:UART:SCAN:APPL {int(session)},{int(index)}")
        if self.uart_scan_status()["state"] != "IDLE":
            raise HDS25SError("Auto UART Apply failed")

    def uart_scan_abort(self):
        self.write("DEC:UART:SCAN:ABOR")

    def decode_items(self) -> list[tuple[int, int, int, int, str]]:
        """The scope screen's last serial decode (DEC:DATA:RAW?; a protocol must be on with DEC:PROT, and a decode run
        since the last setting change, about every 0.5 s): (start, end, value, flags, text) per item, samples
        in the record. HDS25SError while there is none yet."""
        data = self.query_raw("DEC:DATA:RAW?")
        if data.startswith(b"NAN"):
            raise HDS25SError(f"no decode yet: {self.query('DEC:RES:RAW?')}")
        rows = []
        if not self.binary_ok():
            raise HDS25SError("DEC:DATA:RAW? needs USB: the scope's UART cuts binary replies at the first zero byte")
        for line in self.query_ieee_bytes(data).decode("ascii").splitlines():
            a, b, v, f, text = line.split(",", 4)
            rows.append((int(a), int(b), int(v, 16), int(f), text))
        return rows

    # --- multimeter (OpenOSC's DMM commands; the meter screen must be up for changes) -------------------

    def dmm_read(self, func: str | None = None) -> float:
        """The reading shown, in SI units; inf for overload, nan without a reading.
        func is accepted for older callers and not needed."""
        reply = self.query("MEAS?")
        return float("inf") if reply == "1E+9" else float(reply)

    def dmm_result(self) -> dict:
        """SYST:DMM:RES? as a dict: OpenOSC's function index, value, health (0 ok, 1 no data, 6 overload, 7 stale),
        frequency (FUNC2 FREQ), range index (1-based, 0 unknown), auto, hold, relative, frame sequence."""
        p = self.query("SYST:DMM:RES?").split(",")
        return {"function": int(p[0]), "value": float(p[1]), "health": int(p[2]), "freq_hz": float(p[3]),
                "range": int(p[5]), "auto": int(p[6]), "hold": p[7] == "1", "rel": p[8] == "1", "seq": int(p[9])}

    def dmm_function(self) -> str:
        """DCV ACV DCA ACA RES CONT DIOD CAP, or FREQ (AC volts read as frequency); mV and mA are the volts
        and current functions on their lowest range."""
        f = self.query("FUNC?").strip('"')
        if f == "VOLT AC" and self.query("FUNC2?").strip('"') == "FREQ":
            return "FREQ"
        return DMM_NAMES.get(f, f)

    def dmm_set_function(self, func: str):
        """func: a DMM_CONF key (DCV, ACV, DCMV, ACMV, DCA, ACA, DCMA, ACMA, RES, CONT, DIOD, CAP, FREQ)."""
        f = func.upper()
        if f not in DMM_CONF:
            raise HDS25SError(f"unknown meter function {func!r}: one of {', '.join(DMM_CONF)}")
        self.write(DMM_CONF[f])
        if f == "FREQ":
            self.write("FUNC2 FREQ")

    def dmm_ranges(self) -> list[float]:
        """Full scale of each range of the present function, SI (SYST:DMM:RANG:LIST?); empty without ranges."""
        p = self.query("SYST:DMM:RANG:LIST?").split(",")
        return [float(v) for v in p[1:1 + int(p[0])]]

    def dmm_range(self) -> str:
        """The range as a label, e.g. '20V', '200mV', '2kΩ', '20nF'; '' without ranges or before a reading."""
        try:
            i = int(self.query("RANG?"))
        except (HDS25SError, ValueError):  # NAN: no reading yet
            return ""
        full = self.dmm_ranges()
        unit = DMM_UNITS.get(self.dmm_function(), "")
        return _range_label(full[i - 1], unit) if 0 < i <= len(full) else ""

    def dmm_set_range(self, rng: str):
        """'AUTO', a 1-based index, or a label as dmm_range() gives it (e.g. '20V', '200mV', '2kOHM')."""
        if rng.upper() == "AUTO":
            self.write("AUTO ON")
            return
        if rng.isdigit():
            self.write(f"RANG {rng}")
            return
        func = self.dmm_function()
        unit, want = DMM_UNITS.get(func, ""), rng.upper().replace("Ω", "OHM")
        labels = [_range_label(v, unit).upper().replace("Ω", "OHM") for v in self.dmm_ranges()]
        if want not in labels and unit == "V" and len(labels) == 1:  # in mV, which lists its own range only
            self.write(DMM_CONF[func])
            labels = [_range_label(v, unit).upper() for v in self.dmm_ranges()]
        if want not in labels:
            raise HDS25SError(f"range {rng!r} not among {labels}")
        self.write(f"RANG {labels.index(want) + 1}")

    # --- signal generator (OpenOSC's SOURce and OUTPut) --------------------------------------------------

    def awg_get(self) -> dict:
        """Settings in SI units: shape, output, frequency, amplitude (Vpp at a High-Z load), offset."""
        mode = self.query("SOUR:FUNC?")
        f = lambda cmd: float(self.query(cmd))  # noqa: E731
        out = {"output": self.query("OUTP?") == "1", "mode": mode, "freq_hz": f("SOUR:FREQ?"),
               "ampl_v": f("SOUR:VOLT?"), "offs_v": f("SOUR:VOLT:OFFS?")}
        if mode == "PULS":
            out["duty_pct"] = f("SOUR:PULS:DCYC?")
        if mode == "RAMP":
            out["symmetry_pct"] = f("SOUR:RAMP:SYMM?")
        if mode == "TIM":
            out["high_s"], out["low_s"] = f("SOUR:TIM:HIGH?"), f("SOUR:TIM:LOW?")
        return out

    def awg_set(self, mode: str | None = None, freq: float | None = None, ampl: float | None = None,
                offs: float | None = None, output: bool | None = None, *, duty: float | None = None,
                symmetry: float | None = None, high: float | None = None, low: float | None = None):
        """Volts (Vpp) and Hz. mode: one of AWG_MODES; it leaves the output as it is. duty applies to PULS,
        symmetry to RAMP, high and low (seconds, 1e-6 to 9999.999) to TIM, which has no freq."""
        if mode is not None:
            self.write(f"SOUR:FUNC {mode}")
        if freq is not None:
            self.write(f"SOUR:FREQ {_num(freq)}")
        if ampl is not None:
            self.write(f"SOUR:VOLT {_num(ampl)}")
        if offs is not None:
            self.write(f"SOUR:VOLT:OFFS {_num(offs)}")
        if duty is not None:
            self.write(f"SOUR:PULS:DCYC {_num(duty)}")
        if symmetry is not None:
            self.write(f"SOUR:RAMP:SYMM {_num(symmetry)}")
        if high is not None:
            self.write(f"SOUR:TIM:HIGH {_num(high)}")
        if low is not None:
            self.write(f"SOUR:TIM:LOW {_num(low)}")
        if output is not None:
            self.write(f"OUTP {'ON' if output else 'OFF'}")
