"""BLE link to the ESP32-C3 bridge inside the HDS25S (bridge/): Nordic UART Service <-> scope UART.

Same interface as hds25s.UsbLink. The open firmware's binary replies arrive as USB carries them from a bridge built
since 2026-12-11 (it decodes the scope's base64 lines), as base64 lines from an older one (decoded here); the stock
firmware's can't pass. bleak is asyncio-only, so it runs on its own loop thread.
"""
from __future__ import annotations

import asyncio
import base64
import binascii
import queue
import threading
import time

from bleak import BleakClient, BleakScanner

try:  # inside the bench package, else run from this folder
    from .hds25s import HDS25SError
except ImportError:
    from hds25s import HDS25SError

CTRL = "a7f2c4e0-5b1d-4c8e-9f3a-2d6b8e1c0002"  # the bridge's own control characteristic (c3update.py): STATS, VERSION
NUS = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"  # we write commands
NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"  # replies arrive as notifications
MAX_WRITE = 244  # the bridge copies a write into a 256-byte buffer (bridge/main/main.c nus_access)
IDLE_S = 0.25 # a reply that isn't plain text (an error, a cut block) ends after this long without data
B64_PREFIX = b"B64 "  # binary replies on USART0: one line "B64 <base64 of the USB reply>\r\n", passed on by an old bridge
BIN_STALL_S = 3.0  # no data this long inside a binary reply: it was cut (a 150 KB screenshot took 20 s in all)
BIN_TOTAL_S = 60.0
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"  # DISP:DATA? PNG: raw, no block header, ends at its IEND chunk


def parse_stats_line(msg: str) -> dict[str, int]:
    """One "STATS <n> <group> name=value ..." line -> {"group.name": int}; tokens that are not a plain integer are skipped."""
    parts = msg.split()
    if len(parts) < 3 or parts[0] != "STATS":
        return {}
    out = {}
    for tok in parts[3:]:
        name, _, val = tok.partition("=")
        try:
            out[f"{parts[2]}.{name}"] = int(val.rstrip("s"))  # "power up=12s": a unit suffix
        except ValueError:
            pass
    return out


def _looks_text(buf: bytes) -> bool:
    """Printable UTF-8 so far (a reply may be cut mid-character: allow an incomplete tail)."""
    text = buf.decode("utf-8", "ignore") if buf[-1:] >= b"\x80" else buf.decode("utf-8", "replace")
    return "�" not in text and all(c.isprintable() or c in "\r\n" for c in text)


def _is_text_reply(buf: bytes) -> bool:
    """A whole text reply: printable, ending in \\n (the UART sends \\r\\n). Binary blocks have a length."""
    return buf.endswith(b"\n") and _looks_text(buf)


def binary_length(buf: bytes) -> int | None:
    """The length of the binary reply buf starts with, as USB carries it: an IEEE block `#<d><len><data>` with the `\\n`
    after it, or a PNG to the end of its IEND chunk. None while it is still arriving; -1 when buf starts no binary reply."""
    if buf[:1] == b"#":
        if len(buf) < 2:
            return None
        d = buf[1] - 48
        if not 1 <= d <= 9:
            return -1
        if len(buf) < 2 + d:
            return None
        if not buf[2:2 + d].isdigit():
            return -1
        end = 2 + d + int(buf[2:2 + d])
        return end + 1 if len(buf) > end else None  # the \n the open firmware sends after a block
    if not PNG_SIGNATURE.startswith(buf[:8]):
        return -1
    at = len(PNG_SIGNATURE)
    while len(buf) >= at + 8:
        end = at + 12 + int.from_bytes(buf[at:at + 4], "big")
        if buf[at + 4:at + 8] == b"IEND":
            return end if len(buf) >= end else None
        at = end
    return None


def decode_b64_reply(line: bytes) -> bytes:
    """A B64 line (prefix, base64, CR LF) -> the bytes USB would send for that reply; HDS25SError if damaged."""
    body = line[len(B64_PREFIX):].rstrip(b"\r\n")
    try:
        return base64.b64decode(body, validate=True)
    except (binascii.Error, ValueError):
        raise HDS25SError(f"damaged binary reply ({len(body)} base64 characters): bytes were lost on the way") from None


class BleLink:
    # The stock firmware's UART stops binary replies at the first zero byte. OpenHDS sends them as a B64
    # line instead, which reply() turns back into the bytes: HDS25S.binary_ok() says when that applies.
    binary = False
    b64 = True  # binary replies pass from the open firmware: raw from a new bridge, base64 lines from an old one
    _rest = b""  # bytes that came behind a binary reply: the next reply's start

    def __init__(self, name: str = "HDS25S", scan_s: float = 20.0):
        self._q: queue.Queue[bytes] = queue.Queue()
        self._ctl_q: queue.Queue[str] = queue.Queue()
        self._ctl_ok = False
        self._loop = asyncio.new_event_loop()
        threading.Thread(target=self._loop.run_forever, daemon=True).start()
        self._client: BleakClient | None = None
        try:
            self._run(self._connect(name, scan_s), scan_s + 20)
        except Exception:
            self.close()
            raise

    def _run(self, coro, timeout: float):
        fut = asyncio.run_coroutine_threadsafe(coro, self._loop)
        try:
            return fut.result(timeout)
        except HDS25SError:
            raise
        except Exception as e:  # bleak errors and timeouts: say what failed, not a traceback
            fut.cancel()
            raise HDS25SError(f"BLE: {type(e).__name__} {e} (link lost, or scope off?)") from None

    async def _connect(self, name: str, scan_s: float):
        dev = await BleakScanner.find_device_by_filter(
            lambda d, ad: (ad.local_name or d.name) == name, timeout=scan_s)
        if dev is None:
            raise HDS25SError(f"no BLE device named {name!r}: is the scope on (the bridge sleeps when it's off)?")
        self._client = BleakClient(dev)
        await self._client.connect()
        await self._client.start_notify(NUS_TX, lambda _, data: self._q.put(bytes(data)))
        try:  # a bridge without the update service has no control characteristic
            await self._client.start_notify(CTRL, lambda _, d: self._ctl_q.put(bytes(d).decode(errors="replace")))
            self._ctl_ok = True
        except Exception:
            self._ctl_ok = False
        self._chunk = max(20, self._client.mtu_size - 3)

    def close(self):
        if self._client is not None and self._client.is_connected:
            try:
                self._run(self._client.disconnect(), 5)
            except Exception:
                pass
        self._loop.call_soon_threadsafe(self._loop.stop)

    def write(self, data: bytes, timeout_ms: int, response: bool = True):
        """response=False: all chunks as writes without response, in one go (the bridge accepts up to 256 bytes
        each); the stack waits for the radio's buffers, so a long burst is only as fast as the link."""
        if not self._client.is_connected:
            raise HDS25SError("BLE link lost (scope off, or out of range?)")
        self.drain(settle=False)  # a late reply must not pair with this command
        if response:
            for i in range(0, len(data), self._chunk):
                self._run(self._client.write_gatt_char(NUS_RX, data[i:i + self._chunk], response=True),
                          timeout_ms / 1000)
        else:
            self._run(self._burst(data), max(timeout_ms / 1000, len(data) / 4000))

    def stats(self, clear: bool = False, timeout_s: float = 6.0) -> dict[str, int]:
        """The bridge's counters (STATS, diag.c; c3update.py --stats) as {"group.name": value} from the name=value tokens
        of its lines (group: the word after the line's number: uart.baud, uart.rx, notify.dropped_bytes, ble.itvl ...)."""
        if not self._ctl_ok:
            raise HDS25SError("this bridge has no control characteristic")
        while not self._ctl_q.empty():
            self._ctl_q.get_nowait()
        self._run(self._client.write_gatt_char(CTRL, b"STATS CLEAR" if clear else b"STATS", response=True), timeout_s)
        end, out = time.monotonic() + timeout_s, {}
        while True:
            try:
                msg = self._ctl_q.get(timeout=max(end - time.monotonic(), 0.001))
            except queue.Empty:
                raise HDS25SError("no STATS END from the bridge") from None
            if msg.startswith("STATS END"):
                return out
            out.update(parse_stats_line(msg))

    async def _burst(self, data: bytes):
        chunk = min(self._chunk, MAX_WRITE)
        for i in range(0, len(data), chunk):
            await self._client.write_gatt_char(NUS_RX, data[i:i + chunk], response=False)

    def _get(self, timeout_s: float) -> bytes:
        if self._rest:
            rest, self._rest = self._rest, b""
            return rest
        try:
            return self._q.get(timeout=timeout_s)
        except queue.Empty:
            raise TimeoutError from None

    def reply(self, timeout_ms: int) -> bytes:
        """A binary reply (block, PNG) whole, as USB gives it; text: notifications until its \\n, or TimeoutError.
        Anything else ends when the data pauses."""
        deadline = time.monotonic() + timeout_ms / 1000
        buf = self._get(timeout_ms / 1000)
        while len(buf) < len(B64_PREFIX) and B64_PREFIX.startswith(buf):  # a notification cut inside the prefix
            buf += self._get(max(deadline - time.monotonic(), 0.001))
        if buf.startswith(B64_PREFIX):  # a bridge built before 2026-12-11
            return self._b64_reply(buf)
        if binary_length(buf) != -1:
            return self._binary_reply(buf)
        while not _is_text_reply(buf):
            text = _looks_text(buf)
            wait = deadline - time.monotonic() if text else IDLE_S
            try:
                buf += self._get(max(wait, 0.001))
            except TimeoutError:
                if text:
                    raise  # a cut-off reading must not pass as a value
                break
        return buf

    def _b64_reply(self, buf: bytes) -> bytes:
        """The rest of a B64 line (printable, ends at its \\n; a long one arrives in many notifications)."""
        parts = [buf]
        end = time.monotonic() + BIN_TOTAL_S
        while not parts[-1].endswith(b"\n"):
            parts.append(self._get(min(BIN_STALL_S, max(end - time.monotonic(), 0.001))))  # TimeoutError: cut
        return decode_b64_reply(b"".join(parts))

    def _binary_reply(self, buf: bytes) -> bytes:
        """The rest of a raw binary reply, to the length its header or its PNG chunks give (TimeoutError: cut)."""
        end = time.monotonic() + BIN_TOTAL_S
        while (n := binary_length(buf)) is None:
            buf += self._get(min(BIN_STALL_S, max(end - time.monotonic(), 0.001)))
        self._rest = buf[n:]
        return buf[:n]

    def more(self, timeout_ms: int) -> bytes:
        """The next data as it comes (the rest of a reply read in parts: LOG?'s lines)."""
        return self._get(timeout_ms / 1000)

    def drain(self, settle: bool = True):
        self._rest = b""
        if settle:
            time.sleep(0.05)
        while not self._q.empty():
            self._q.get_nowait()
