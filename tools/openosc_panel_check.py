#!/usr/bin/env python3
"""Fyfar's OpenOSC Panel (the owner's fork) on the scope over USB, headless: what it sends, what fails, each view.

    uv run --no-project --with playwright --with pyserial tools/openosc_panel_check.py --url http://localhost:4173/ [--out DIR]
    (once: uv run --no-project --with playwright playwright install chromium)

Opens the panel (default: the live page) in headless Chromium with a stand-in for Web Serial: one port, reporting
the scope's USB IDs, whose bytes go to the scope's CDC port here. Connects over USB, visits every instrument and
workspace tab the panel enables, takes the panel's device screenshot, and writes to --out: traffic.log (every line both
ways, binary blocks by length), summary.txt (queries and their replies, NAN replies, commands that left an error,
resyncs, the page's console errors) and a PNG per view. Clicks only tabs and the screenshot button: never a meter
function, the generator output or a Bode sweep.

FreeHDS keeps its own identity (FreeHDS,HDS25S,..., USB 1209:0002), which the live upstream page refuses: only the
owner's fork takes it (jlpoltrack/openosc-panel, branch hds25s-model). Build and serve it in
~/Projects/Forks/openosc-panel (`npm run build`, then `npx vite preview`) and pass
--url http://localhost:4173/.
"""
import argparse
import asyncio
import base64
import re
import threading
import time
from collections import Counter, defaultdict
from pathlib import Path

import serial
from playwright.async_api import async_playwright
from serial.tools import list_ports

LIVE = "https://fyfar.github.io/openosc-panel/"
IDS = {(0x1209, 0x0002)}  # FreeHDS's (shared with other devices: the product string tells them apart)

SHIM = """(() => {
  const b64 = (u8) => { let s = ''; for (let i = 0; i < u8.length; i++) s += String.fromCharCode(u8[i]); return btoa(s); };
  const unb64 = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
  let ctl = null;
  const port = {
    readable: null, writable: null, connected: true,
    getInfo: () => ({ usbVendorId: __VID__, usbProductId: __PID__ }),
    async open(opts) {
      await window.__fhOpen(JSON.stringify(opts || {}));
      this.readable = new ReadableStream({ start(c) { ctl = c; }, cancel() { ctl = null; } });
      this.writable = new WritableStream({ async write(chunk) { await window.__fhWrite(b64(new Uint8Array(chunk))); } });
    },
    async close() { try { ctl && ctl.close(); } catch {} ctl = null; this.readable = this.writable = null; await window.__fhClose(); },
    async setSignals() {}, async getSignals() { return {}; }, async forget() {},
    addEventListener() {}, removeEventListener() {},
  };
  window.__fhPush = (s) => { if (ctl) ctl.enqueue(unb64(s)); };
  const serial = { getPorts: async () => [port], requestPort: async () => port, addEventListener() {}, removeEventListener() {} };
  Object.defineProperty(Navigator.prototype, 'serial', { get: () => serial, configurable: true });
})();"""


def find_port():
    """The scope's CDC port: (device, vid, pid)."""
    for p in list_ports.comports():
        if (p.vid, p.pid) in IDS and "FreeHDS" in (p.product or p.description or ""):
            return p.device, p.vid, p.pid
    raise SystemExit("no FreeHDS serial port (USB 1209:0002, product FreeHDS): is the scope plugged in?")


class Traffic:
    """Both directions as lines; replies paired in order with the queries sent (the panel pipelines them)."""

    def __init__(self, path):
        self.log = open(path, "w")
        self.t0 = time.monotonic()
        self.tx = b""
        self.rx = bytearray()
        self.pending = []               # queries awaiting a reply, oldest first
        self.since_err = []             # commands since the last SYST:ERR?
        self.replies = defaultdict(Counter)
        self.errors = []
        self.resyncs = 0

    def note(self, d, text):
        self.log.write(f"{time.monotonic() - self.t0:9.3f} {d} {text}\n")

    def sent(self, data):
        self.tx += data
        while b"\n" in self.tx:
            line, self.tx = self.tx.split(b"\n", 1)
            cmd = line.decode("latin-1").strip()
            if not cmd:
                continue
            self.note(">", cmd[:200])
            if cmd.startswith("*ESE ") and "?" not in cmd:
                self.resyncs += 1
            for part in cmd.split(";"):
                part = part.strip()
                if "?" in part:
                    self.pending.append(part)
                elif part != "*CLS":
                    self.since_err.append(part)

    def received(self, data):
        self.rx += data
        while self.rx:
            if self.rx[:1] == b"#" and len(self.rx) >= 2 and self.rx[1:2].isdigit():
                n = int(self.rx[1:2])
                if len(self.rx) < 2 + n:
                    return
                size = int(self.rx[2:2 + n] or b"0")
                end = 2 + n + size
                if len(self.rx) < end:
                    return
                end += 1 if self.rx[end:end + 1] == b"\n" else 0
                del self.rx[:end]
                self.reply(f"<binary {size} bytes>")
                continue
            i = self.rx.find(b"\n")
            if i < 0:
                return
            line = self.rx[:i].decode("latin-1").rstrip("\r")
            del self.rx[:i + 1]
            self.reply(line)

    def reply(self, text):
        q = self.pending.pop(0) if self.pending else "?"
        self.note("<", f"{text[:200]}   [{q}]")
        key = re.sub(r"\s+\S+$", " <arg>", q) if q.startswith(("WAV:VIEW?", "WAV:ENV?")) else q
        self.replies[key][text[:60] if not text.startswith("<binary") else "<binary>"] += 1
        if q.upper().startswith("SYST:ERR"):
            if not text.startswith("0,") and not text.startswith("0 "):
                self.errors.append((text, self.since_err[-6:]))
            self.since_err = []
        elif "?" in q:
            self.since_err.append(q)


async def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--url", default=LIVE)
    ap.add_argument("--out", type=Path, default=Path("out/openosc-panel"))
    ap.add_argument("--dwell", type=float, default=6.0, help="seconds on each view")
    ap.add_argument("--bode", action="store_true",
                    help="then run the Bode view's default sweep (the generator output goes on; wire Gen Out as it says)")
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    dev, vid, pid = find_port()
    tr = Traffic(a.out / "traffic.log")
    console = []
    loop = asyncio.get_running_loop()
    rxq = asyncio.Queue()
    state = {"ser": None, "stop": threading.Event()}

    def reader(ser, stop):
        while not stop.is_set():
            try:
                data = ser.read(4096)
            except serial.SerialException:
                break
            if data:
                loop.call_soon_threadsafe(rxq.put_nowait, data)

    async def fh_open(_src, opts):
        ser = serial.Serial(dev, 115200, timeout=0.02)
        state["ser"], state["stop"] = ser, threading.Event()
        threading.Thread(target=reader, args=(ser, state["stop"]), daemon=True).start()
        tr.note("#", f"open {dev} {opts}")

    async def fh_write(_src, b64):
        data = base64.b64decode(b64)
        tr.sent(data)
        state["ser"].write(data)

    async def fh_close(_src):
        state["stop"].set()
        if state["ser"]:
            state["ser"].close()
        tr.note("#", "close")

    async with async_playwright() as p:
        browser = await p.chromium.launch()
        page = await browser.new_page(viewport={"width": 1440, "height": 900})
        page.on("console", lambda m: m.type in ("error", "warning") and console.append(f"{m.type}: {m.text}"))
        page.on("pageerror", lambda e: console.append(f"pageerror: {e}"))
        await page.expose_binding("__fhOpen", fh_open)
        await page.expose_binding("__fhWrite", fh_write)
        await page.expose_binding("__fhClose", fh_close)
        await page.add_init_script(SHIM.replace("__VID__", hex(vid)).replace("__PID__", hex(pid)))

        async def pump():
            while True:
                data = await rxq.get()
                tr.received(data)
                await page.evaluate("s => window.__fhPush(s)", base64.b64encode(data).decode())

        pumping = asyncio.create_task(pump())
        await page.goto(a.url)
        usb = page.get_by_role("radio", name=re.compile("USB"))
        if await usb.count():
            await usb.first.click()
        await page.get_by_role("button", name=re.compile("Connect over USB")).click()
        instruments = page.locator('nav[aria-label="Instrument"] button')
        await instruments.first.wait_for(timeout=30000)
        await asyncio.sleep(a.dwell)
        await page.screenshot(path=a.out / "00-connected.png")
        shots = 1
        for name in ("Oscilloscope", "Multimeter", "Generator", "Bode", "Oscilloscope"):
            tab = page.locator(f'nav[aria-label="Instrument"] button[aria-label="{name}"]')
            if not await tab.count() or await tab.is_disabled():
                tr.note("#", f"tab {name} not offered")
                continue
            await tab.click()
            tr.note("#", f"view {name}")
            await asyncio.sleep(a.dwell)
            work = page.locator('nav[aria-label="Workspace"] button')
            labels = [await w.inner_text() for w in await work.all()] if await work.count() else [""]
            for label in labels:
                if label:
                    w = page.locator('nav[aria-label="Workspace"] button', has_text=label)
                    if await w.is_disabled():
                        tr.note("#", f"workspace {name}/{label} disabled: {await w.get_attribute('title')}")
                        continue
                    await w.click()
                    tr.note("#", f"view {name}/{label}")
                    await asyncio.sleep(a.dwell)
                await page.screenshot(path=a.out / f"{shots:02d}-{name}-{label or 'main'}.png".replace(" ", "_"))
                shots += 1
        if a.bode:
            await page.locator('nav[aria-label="Instrument"] button[aria-label="Bode"]').click()
            run = page.get_by_role("button", name=re.compile("Run sweep"))
            await run.wait_for(timeout=15000)
            eta = await page.get_by_text(re.compile(r"^~")).first.inner_text()
            await run.click()
            tr.note("#", f"bode sweep started (panel's estimate {eta})")
            await asyncio.sleep(3)
            await run.wait_for(timeout=900000)  # back when the sweep ends
            tr.note("#", "bode sweep ended")
            await asyncio.sleep(2)
            await page.screenshot(path=a.out / "bode-result.png")
        shot = page.get_by_title("Device screenshot (DISP:DATA?)")
        if await shot.count():
            await shot.click()
            tr.note("#", "device screenshot")
            await asyncio.sleep(a.dwell)
            await page.screenshot(path=a.out / f"{shots:02d}-device-screenshot.png")
        await page.close()
        await browser.close()
        pumping.cancel()

    with open(a.out / "summary.txt", "w") as f:
        f.write(f"panel {a.url}, port {dev}\nresyncs (a reply overdue): {tr.resyncs}\n\n")
        f.write(f"commands that left an error ({len(tr.errors)}):\n")
        for err, cmds in tr.errors:
            f.write(f"  {err}  after {' | '.join(cmds)}\n")
        nan = sorted(q for q, r in tr.replies.items() if any(k.startswith("NAN") for k in r))
        f.write(f"\nqueries answered NAN ({len(nan)}): {' '.join(nan)}\n\nqueries and replies:\n")
        for q in sorted(tr.replies):
            top = ", ".join(f"{k!r} x{n}" for k, n in tr.replies[q].most_common(3))
            f.write(f"  {q:36} {top}\n")
        f.write(f"\nconsole ({len(console)}):\n" + "".join(f"  {c}\n" for c in console))
    print((a.out / "summary.txt").read_text())


if __name__ == "__main__":
    asyncio.run(main())
