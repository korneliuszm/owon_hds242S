#!/usr/bin/env python3
"""Owon HDS200-series update package (Scope.upp) reader.

Format, as documented by dbscrN/OWON-HDS2102S-Custom-Firmware and FreeHDS and
re-implemented here from that description:

  Every byte of the file has KEY[offset % 8] added to it (mod 256).
  After removing it:
    0x00  u32   CRC32 (zlib) of bytes 0x04..end
    0x04  char  version, e.g. "V8.8.2"   (16 bytes, NUL padded)
    0x14  char  "UpgradePack"            (12 bytes)
    0x20  8 entries of 16 bytes: u32 type (1 = present), u32 offset, u32 size, u32 CRC32
          slot 0 = FPGA bitstream, slot 1 = TXT data, slot 4 = MCU application ("OS")
          (slots from the V12.1 bootloader; V4.7.1 packages use slots 0 and 4)
    0xA0  char  model tag, e.g. "HDS2102S_LS" (0x28 bytes)
    0xC8  section data

  The key is the string "llp_owon" in the V12.1 bootloader, which adds it to
  decode; adding "llp_owon" is the same as subtracting KEY below.

The MCU application is linked at 0x0800C800; Owon's bootloader below that
address is not in the package.

Usage:
  upp.py info   Scope.upp
  upp.py unpack Scope.upp OUTDIR
  upp.py pack   OUT.upp VERSION MODEL fpga.bit mcu.bin [txt.bin]
"""
import os
import struct
import sys
import zlib

KEY = bytes.fromhex("949490A191899192")
HDR_SIZE = 0xC8
SLOTS = {0: "fpga.bit", 1: "txt.bin", 4: "mcu.bin"}
MCU_BASE = 0x0800C800
MAGIC = b"UpgradePack"


def decode(raw: bytes) -> bytes:
    return bytes((b - KEY[i & 7]) & 0xFF for i, b in enumerate(raw))


def crc32(b: bytes) -> int:
    return zlib.crc32(b) & 0xFFFFFFFF


def cstr(b: bytes) -> str:
    return b.split(b"\0", 1)[0].decode("ascii", "replace")


def parse(raw: bytes):
    d = decode(raw)
    if d[0x14:0x14 + len(MAGIC)] != MAGIC:
        raise SystemExit("not an Owon UpgradePack (magic mismatch)")
    stored = struct.unpack_from("<I", d, 0)[0]
    info = {
        "version": cstr(d[0x04:0x14]),
        "model": cstr(d[0xA0:0xC8]),
        "file_crc": stored,
        "file_crc_ok": stored == crc32(d[4:]),
        "sections": [],
    }
    for slot in range(8):
        typ, s_off, size, c = struct.unpack_from("<4I", d, 0x20 + 16 * slot)
        if typ != 1:
            continue
        name = SLOTS.get(slot, f"slot{slot}.bin")
        body = d[s_off:s_off + size]
        info["sections"].append({
            "name": name, "type": typ, "offset": s_off, "size": size,
            "crc": c, "crc_ok": len(body) == size and c == crc32(body),
            "data": body,
        })
    return d, info


def describe(info) -> str:
    out = [
        f"version : {info['version']}",
        f"model   : {info['model']}",
        f"file crc: {info['file_crc']:08X} {'OK' if info['file_crc_ok'] else 'BAD'}",
    ]
    for s in info["sections"]:
        out.append(f"  {s['name']:<8} type={s['type']} off=0x{s['offset']:06X} "
                   f"size={s['size']} crc={s['crc']:08X} {'OK' if s['crc_ok'] else 'BAD'}")
    by_name = {s["name"]: s["data"] for s in info["sections"]}
    if "fpga.bit" in by_name:
        sync = by_name["fpga.bit"].find(bytes.fromhex("CC55AA33"))
        out.append(f"fpga    : sync word {'at 0x%X' % sync if sync >= 0 else 'not found'}")
    if "mcu.bin" in by_name:
        sp, rst = struct.unpack_from("<2I", by_name["mcu.bin"], 0)
        out.append(f"mcu     : SP=0x{sp:08X} reset=0x{rst:08X} "
                   f"(V4/V8 link at 0x{MCU_BASE:08X}, V12.1 at 0x0800D000)")
    return "\n".join(out)


def encode(plain: bytes) -> bytes:
    return bytes((b + KEY[i & 7]) & 0xFF for i, b in enumerate(plain))


def pack(version: str, model: str, sections: dict) -> bytes:
    """sections: {slot: bytes}. Returns the obfuscated package."""
    hdr = bytearray(HDR_SIZE)
    hdr[0x04:0x14] = version.encode("ascii").ljust(16, b"\0")[:16]
    hdr[0x14:0x20] = MAGIC.ljust(12, b"\0")
    hdr[0xA0:0xC8] = model.encode("ascii").ljust(0x28, b"\0")[:0x28]
    body = b""
    for slot in sorted(sections):
        data = sections[slot]
        struct.pack_into("<4I", hdr, 0x20 + 16 * slot, 1, HDR_SIZE + len(body), len(data), crc32(data))
        body += data
    plain = bytes(hdr) + body
    plain = struct.pack("<I", crc32(plain[4:])) + plain[4:]
    return encode(plain)


def main(argv):
    if len(argv) == 3 and argv[1] == "info":
        print(describe(parse(open(argv[2], "rb").read())[1]))
    elif len(argv) == 4 and argv[1] == "unpack":
        d, info = parse(open(argv[2], "rb").read())
        os.makedirs(argv[3], exist_ok=True)
        with open(os.path.join(argv[3], "header.bin"), "wb") as f:
            f.write(d[:HDR_SIZE])
        for s in info["sections"]:
            with open(os.path.join(argv[3], s["name"]), "wb") as f:
                f.write(s["data"])
        print(describe(info))
    elif len(argv) in (7, 8) and argv[1] == "pack":
        secs = {0: open(argv[5], "rb").read(), 4: open(argv[6], "rb").read()}
        if len(argv) == 8:
            secs[1] = open(argv[7], "rb").read()
        raw = pack(argv[3], argv[4], secs)
        with open(argv[2], "wb") as f:
            f.write(raw)
        print(describe(parse(raw)[1]))
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
