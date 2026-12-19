#!/usr/bin/env python3
"""Update the BLE bridge's firmware over BLE (protocol: docs/bridge-ota.md). The scope must be on.

    python tools/c3update.py bridge/build/ble_bridge.bin
    python tools/c3update.py --version          # running version, slot, confirmed or pending
    python tools/c3update.py --stats [--clear]  # the bridge's own counters (RTC memory: they survive a link drop)

Run with this repo's .venv (bleak); the hds25s library (its lock) is tools/host/.

Takes the hds25s lock (~/.cache/hds25s.lock) like every tool on the scope or its bridge: not beside blelog.py, oscupdate.py
or another session.
"""
import argparse
import asyncio
import hashlib
import struct
import sys
import time
from pathlib import Path

from bleak import BleakClient, BleakScanner

sys.path.insert(0, str(Path(__file__).resolve().parent / "host"))
import hds25s  # noqa: E402  (its lock: one session on the scope's BLE bridge at a time)

CTRL = "a7f2c4e0-5b1d-4c8e-9f3a-2d6b8e1c0002"
DATA = "a7f2c4e0-5b1d-4c8e-9f3a-2d6b8e1c0003"
WINDOW = 4096   # bytes in flight before waiting for an ACK; the bridge queues ~5.6 kB
STALL_S = 2.0   # no ACK this long: resend from the last acknowledged offset


class Link:
    def __init__(self, client: BleakClient):
        self.client = client
        self.msgs: asyncio.Queue[str] = asyncio.Queue()

    async def start(self):
        await self.client.start_notify(CTRL, lambda _, d: self.msgs.put_nowait(bytes(d).decode(errors="replace")))

    async def wait(self, prefix: str, timeout: float) -> str:
        """Next message starting with prefix; ERR from the bridge ends the run."""
        end = time.monotonic() + timeout
        while True:
            if lost and self.msgs.empty():
                sys.exit("BLE link lost; the bridge keeps its running firmware. Run the update again.")
            try:
                msg = await asyncio.wait_for(self.msgs.get(), min(max(end - time.monotonic(), 0.01), 0.25))
            except asyncio.TimeoutError:
                if time.monotonic() >= end:
                    raise
                continue
            if msg.startswith("ERR"):
                sys.exit(f"bridge: {msg}")
            if msg.startswith(prefix):
                return msg

    async def command(self, text: str, expect: str, timeout: float = 10) -> str:
        await self.client.write_gatt_char(CTRL, text.encode(), response=True)
        return await self.wait(expect, timeout)


lost: list = []  # set when the link drops; Link.wait reports it instead of timing out


async def connect(name: str, timeout: float) -> BleakClient:
    dev = await BleakScanner.find_device_by_filter(lambda d, ad: (ad.local_name or d.name) == name, timeout=timeout)
    if dev is None:
        sys.exit(f"no BLE device named {name!r} (scope off? the bridge sleeps then)")
    lost.clear()
    client = BleakClient(dev, disconnected_callback=lambda _: lost.append(True))
    await client.connect()
    return client


async def version(name: str) -> str:
    client = await connect(name, 20)
    try:
        link = Link(client)
        await link.start()
        return (await link.command("VERSION", "VERSION"))[8:]
    finally:
        await client.disconnect()


async def stats(name: str, clear: bool) -> str:
    """The bridge's diagnostics (bridge/main/diag.c): power, UART, notify and BLE counters, answered by the bridge itself."""
    client = await connect(name, 20)
    try:
        link = Link(client)
        await link.start()
        await client.write_gatt_char(CTRL, b"STATS CLEAR" if clear else b"STATS", response=True)
        lines = []
        while not (msg := await link.wait("STATS", 5)).startswith("STATS END"):
            lines.append(msg)
        return "\n".join(lines)
    finally:
        await client.disconnect()


async def update(path: str, name: str):
    image = open(path, "rb").read()
    digest = hashlib.sha256(image).hexdigest()
    client = await connect(name, 20)
    link = Link(client)
    await link.start()
    before = (await link.command("VERSION", "VERSION")).split()
    print(f"running {before[1]} in {before[2]} ({before[3]}); sending {len(image)} bytes, sha256 {digest[:16]}...")
    ready = await link.command(f"BEGIN {len(image)} {digest}", "READY")
    chunk = min(client.mtu_size - 3 - 4, int(ready.split()[1]))
    t0 = time.monotonic()
    sent = acked = shown = 0
    while acked < len(image):
        while sent < len(image) and sent - acked < WINDOW:
            part = image[sent:sent + chunk]
            await client.write_gatt_char(DATA, struct.pack("<I", sent) + part, response=False)
            sent += len(part)
        try:
            acked = max(acked, int((await link.wait("ACK", STALL_S)).split()[1]))
        except asyncio.TimeoutError:
            print(f"  no ACK: resending from {acked}")
            sent = acked
        if acked * 10 // len(image) > shown:
            shown = acked * 10 // len(image)
            print(f"  {shown * 10}%", flush=True)
    rate = len(image) / (time.monotonic() - t0) / 1000
    print(f"sent in {time.monotonic() - t0:.1f} s ({rate:.1f} kB/s); finishing")
    print(await link.command("END", "OK", timeout=30))
    try:
        await client.disconnect()
    except Exception:
        pass  # the bridge is rebooting
    print("waiting for the new image to start and confirm itself ...")
    await asyncio.sleep(3)
    after = (await version(name)).split()
    print(f"now running {after[0]} in {after[1]} ({after[2]})")
    if after[1] == before[2]:
        sys.exit("the bridge is back in the old slot: the new image failed its self-test and was rolled back")
    if after[2] != "confirmed":
        sys.exit("the new image is not confirmed")


def take_lock():
    """The hds25s lock, as every tool that talks to the scope or its bridge takes it: not beside a session (blelog.py,
    oscupdate.py, hds.py ...) on the bridge's one BLE link. Held until the process ends."""
    try:
        return hds25s._lock()
    except hds25s.HDS25SError as e:
        sys.exit(str(e))


def main():
    ap =argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", nargs="?", help="firmware .bin (bridge/build/ble_bridge.bin)")
    ap.add_argument("--version", action="store_true", help="show the running firmware and exit")
    ap.add_argument("--stats", action="store_true", help="show the bridge's counters and exit")
    ap.add_argument("--clear", action="store_true", help="with --stats: zero the counters first")
    ap.add_argument("--name", default="HDS25S", help="the bridge's BLE name")
    a = ap.parse_args()
    if not (a.version or a.stats or a.image):
        ap.error("give an image, --version or --stats")
    lockf = take_lock()  # before the first BLE connection
    if a.version:
        print(asyncio.run(version(a.name)))
    elif a.stats:
        print(asyncio.run(stats(a.name, a.clear)))
    elif a.image:
        asyncio.run(update(a.image, a.name))
    lockf.close()


if __name__ == "__main__":
    main()
