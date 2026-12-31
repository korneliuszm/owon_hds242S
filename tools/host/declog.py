#!/usr/bin/env python3
"""The decode log of a FreeHDS scope (:DECode:LOG, docs/scpi.md "Decode log"): start and stop it, list the stored logs,
download one as the raw sectors (.bin) and turn it into CSV or hex lines for analysis. A log keeps what the Modbus RTU
(or UART, or any other) decoder read, with the time of each frame in microseconds and the dead windows between captures.

    declog.py start            # with the decoder's present protocol; the scope screen must stay up
    declog.py stop
    declog.py list
    declog.py status
    declog.py get 3 modbus.bin   # log 3 as stored (the same bytes a copy of the flash holds)
    declog.py csv modbus.bin     # CSV on stdout (or --out FILE); a session number downloads it first
    declog.py hex modbus.bin     # one line a frame: seconds since the start, the frame in hex
The binary format is in src/dlog.h.
"""
from __future__ import annotations

import argparse
import struct
import sys
import zlib
from pathlib import Path

SECTOR = 4096
TAG_LEN = 32
TAG_MAGIC = 0x4C44534F
FRAME, GAP, ITEM, END = 1, 2, 3, 4
PROTOS = ["OFF", "UART", "I2C", "SPI", "RS232", "RS485", "LIN", "CAN", "MODBUS", "ONEWIRE", "MDIO", "IR", "WS2812"]
END_REASONS = ["NONE", "STOPPED", "FULL", "FAILED"]
FRAME_FLAGS = [(1, "crc_bad"), (2, "cut"), (4, "framing"), (8, "parity"), (16, "gap1.5"), (32, "short"), (64, "trunc")]


def _u(b: bytes) -> int:
    return int.from_bytes(b, "little")


def parse_tag(sector: bytes) -> dict | None:
    """The 32-byte tag of a stored sector, or None if it has none or fails its check."""
    if len(sector) < TAG_LEN or _u(sector[0:4]) != TAG_MAGIC or _u(sector[28:32]) != zlib.crc32(sector[:28]):
        return None
    fmt = sector[17]
    return {"session": _u(sector[4:8]), "index": _u(sector[8:12]), "start": _u(sector[12:16]), "proto": sector[16],
            "bits": 5 + (fmt & 3), "parity": "NOE"[(fmt >> 2) & 3] if (fmt >> 2) & 3 < 3 else "N", "stop": 1 + ((fmt >> 4) & 1)}


def parse_records(sector: bytes):
    """Records of one sector, in order, until the blank rest or one whose check fails (a power cut)."""
    off = TAG_LEN
    while off + 6 <= len(sector):
        n = sector[off]
        if n < 6 or n > 254 or off + n > len(sector):
            return
        rec = sector[off:off + n]
        if _u(rec[-2:]) != zlib.crc32(rec[:-2]) & 0xFFFF:
            return
        typ, flags, b = rec[1], rec[2], rec[3:-2]
        if typ == FRAME and len(b) >= 12:
            yield {"type": "FRAME", "flags": flags, "t_us": _u(b[0:6]), "dur_us": _u(b[6:9]), "baud": _u(b[9:12]),
                   "data": bytes(b[12:])}
        elif typ == GAP and len(b) >= 20:
            yield {"type": "GAP", "flags": flags, "t_us": _u(b[0:6]), "windows": _u(b[6:8]), "dead_us": _u(b[8:12]),
                   "max_us": _u(b[12:16]), "lost_bytes": _u(b[16:18]), "dropped": _u(b[18:20])}
        elif typ == ITEM and len(b) >= 15:
            yield {"type": "ITEM", "proto": flags, "t_us": _u(b[0:6]), "dur_us": _u(b[6:9]), "value": _u(b[9:13]),
                   "flags": _u(b[13:15])}
        elif typ == END and len(b) >= 6:
            yield {"type": "END", "reason": flags, "t_us": _u(b[0:6])}
        else:
            return
        off += n


def parse_log(raw: bytes):
    """(tag of the first sector, list of records) of a whole log as downloaded."""
    tag, recs = None, []
    for i in range(0, len(raw) - SECTOR + 1, SECTOR):
        sec = raw[i:i + SECTOR]
        t = parse_tag(sec)
        if t is None:
            continue
        tag = tag or t
        recs.extend(parse_records(sec))
    return tag, recs


def frame_status(r: dict, proto: str) -> str:
    f = r["flags"]
    if proto == "MODBUS":
        if f & 2:
            return "cut"
        if f & 32:
            return "short"
        return "crc_bad" if f & 1 else "ok"
    return "cut" if f & 2 else "ok"


def to_csv(raw: bytes, out) -> int:
    """CSV rows: t_s, type, dur_us, addr, func, len, status, hex, extra. Returns the frame count."""
    tag, recs = parse_log(raw)
    proto = PROTOS[tag["proto"]] if tag and tag["proto"] < len(PROTOS) else "?"
    out.write("t_s,type,dur_us,addr,func,len,status,hex,extra\n")
    frames = 0
    for r in recs:
        t = f"{r['t_us'] / 1e6:.6f}"
        if r["type"] == "FRAME":
            d = r["data"]
            modbus = proto == "MODBUS"
            extra = f"baud={r['baud']}" + "".join(f";{n}" for m, n in FRAME_FLAGS if r["flags"] & m and n not in ("crc_bad", "cut", "short"))
            out.write(f"{t},FRAME,{r['dur_us']},{d[0] if modbus and d else ''},{d[1] if modbus and len(d) > 1 else ''},"
                      f"{len(d)},{frame_status(r, proto)},{d.hex()},{extra}\n")
            frames += 1
        elif r["type"] == "GAP":
            out.write(f"{t},GAP,{r['dead_us']},,,,,,windows={r['windows']};max_us={r['max_us']};lost_bytes={r['lost_bytes']};"
                      f"dropped={r['dropped']}\n")
        elif r["type"] == "ITEM":
            name = PROTOS[r["proto"]] if r["proto"] < len(PROTOS) else str(r["proto"])
            out.write(f"{t},ITEM,{r['dur_us']},,,,,{r['value']:x},proto={name};flags={r['flags']:#x}\n")
        elif r["type"] == "END":
            reason = END_REASONS[r["reason"]] if r["reason"] < len(END_REASONS) else str(r["reason"])
            out.write(f"{t},END,,,,,,,reason={reason}\n")
    return frames


def to_hex(raw: bytes, out) -> int:
    tag, recs = parse_log(raw)
    n = 0
    for r in recs:
        if r["type"] == "FRAME":
            out.write(f"{r['t_us'] / 1e6:.6f} {r['data'].hex(' ')}\n")
            n += 1
        elif r["type"] == "GAP":
            out.write(f"{r['t_us'] / 1e6:.6f} -- {r['windows']} dead windows, {r['dead_us']} us, {r['lost_bytes']} bytes lost\n")
    return n


def download(s, session: int, first: int, sectors: int) -> bytes:
    raw = bytearray()
    for k in range(first, first + sectors):
        data = s.query_ieee(f":DECode:LOG:SECTor? {session},{k}", 5000)
        if len(data) != SECTOR:
            raise SystemExit(f"sector {k}: {len(data)} bytes")
        raw += data
    return bytes(raw)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["start", "stop", "status", "list", "get", "csv", "hex"])
    ap.add_argument("args", nargs="*")
    ap.add_argument("--out", help="output file (csv, hex)")
    ap.add_argument("--ble", help="BLE name or address of the bridge (binary replies need a FreeHDS)")
    a = ap.parse_args(argv)

    if a.cmd in ("csv", "hex") and a.args and Path(a.args[0]).is_file():
        raw = Path(a.args[0]).read_bytes()
    else:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from hds25s import HDS25S
        with HDS25S(ble=a.ble) as s:
            if a.cmd == "start":
                s.write(":DECode:LOG:STATe ON")
                print(s.query(":DECode:LOG:STATus?"))
                return 0
            if a.cmd == "stop":
                s.write(":DECode:LOG:STATe OFF")
                print(s.query(":DECode:LOG:STATus?"))
                return 0
            if a.cmd == "status":
                f = s.query(":DECode:LOG:STATus?").split(",")
                names = "running session frames items bytes windows dead_us dropped sectors captures end".split()
                print("  ".join(f"{n}={v}" for n, v in zip(names, f)))
                return 0
            lst = s.query(":DECode:LOG:LIST?")
            logs = [] if lst == "NONE" else [tuple(int(x) for x in e.split(",")) for e in lst.split(";")]
            if a.cmd == "list":
                for sess, start, sectors, first, proto, fmt in logs:
                    print(f"log {sess}: {PROTOS[proto] if proto < len(PROTOS) else proto}, {sectors} sectors "
                          f"({sectors * SECTOR // 1024} KB), start {start or 'unknown'}")
                return 0
            sess = int(a.args[0]) if a.args else (logs[-1][0] if logs else 0)
            hit = [l for l in logs if l[0] == sess]
            if not hit:
                raise SystemExit(f"no log {sess}")
            raw = download(s, sess, hit[0][3], hit[0][2])
            if a.cmd == "get":
                dest = Path(a.args[1] if len(a.args) > 1 else f"declog{sess}.bin")
                dest.write_bytes(raw)
                print(f"{dest}: {len(raw)} bytes")
                return 0
    out = open(a.out, "w", newline="") if a.out else sys.stdout
    try:
        n = (to_csv if a.cmd == "csv" else to_hex)(raw, out)
    finally:
        if a.out:
            out.close()
    print(f"{n} frames", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
