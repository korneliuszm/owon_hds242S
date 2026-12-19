#!/usr/bin/env python3
"""Reads back what src/png_enc.c wrote (tests/test_png_enc.c: <dir>/*.png beside <name>.raw): pngcheck-style validity
(signature, chunk order, every chunk CRC, IHDR and PLTE as expected, one zlib stream whose Adler-32 zlib verifies, IEND
last) and the pixels against the raw image. Standard library only.

    test_png_enc.py <dir> [glob]
"""
import struct
import sys
import zlib
from pathlib import Path

PAL = [0x0000, 0xFFFF, 0x3A0C, 0x10A3, 0xFF20, 0x6E3E, 0x07E0, 0xCE9B,
       0xF8E0, 0x4A69, 0x2187, 0x7431, 0xFBE4, 0x17DE, 0xB9F7, 0x9CD3]
W, H = 320, 240


def rgb(c):  # the widening screenpng.py uses
    return bytes(((c >> 11) << 3 | c >> 13, (c >> 5 & 0x3F) << 2 | (c >> 9 & 3), (c & 0x1F) << 3 | (c >> 2 & 7)))


def check(png: bytes, raw: bytes, name: str, pal=PAL) -> int:
    """Raises AssertionError with the file name; returns the number of IDAT chunks."""
    assert png[:8] == b"\x89PNG\r\n\x1a\n", f"{name}: signature"
    pos, chunks, idat = 8, [], b""
    while pos < len(png):
        n, kind = struct.unpack(">I4s", png[pos:pos + 8])
        data = png[pos + 8:pos + 8 + n]
        (crc,) = struct.unpack(">I", png[pos + 8 + n:pos + 12 + n])
        assert crc == zlib.crc32(kind + data), f"{name}: CRC of {kind!r}"
        chunks.append(kind)
        if kind == b"IHDR":
            assert data == struct.pack(">IIBBBBB", W, H, 4, 3, 0, 0, 0), f"{name}: IHDR {data.hex()}"
        elif kind == b"PLTE":
            assert data == b"".join(rgb(c) for c in pal), f"{name}: PLTE"
        elif kind == b"IDAT":
            idat += data
        pos += 12 + n
    assert pos == len(png), f"{name}: trailing bytes"
    assert chunks[0] == b"IHDR" and chunks[1] == b"PLTE" and chunks[2] == b"IDAT", f"{name}: order {chunks[:4]}"
    assert chunks[-1] == b"IEND" and set(chunks[2:-1]) == {b"IDAT"}, f"{name}: end {chunks[-3:]}"
    d = zlib.decompressobj()
    data = d.decompress(idat)  # raises on a bad stream or Adler-32
    assert d.eof and not d.unused_data, f"{name}: zlib stream did not end exactly with its Adler-32"
    assert idat[:2] == b"\x78\x01" and (idat[0] * 256 + idat[1]) % 31 == 0, f"{name}: zlib header"
    stride = W // 2 + 1
    assert len(data) == H * stride, f"{name}: {len(data)} bytes of scanlines"
    for y in range(H):
        row = data[y * stride:(y + 1) * stride]
        assert row[0] == 0, f"{name}: filter byte of row {y}"
        assert row[1:] == raw[y * (W // 2):(y + 1) * (W // 2)], f"{name}: pixels of row {y}"
    return chunks.count(b"IDAT")


def main(argv):
    d = Path(argv[1])
    files = sorted(d.glob(argv[2] if len(argv) > 2 else "*.png"))
    assert len(files) >= 8, f"only {len(files)} images in {d}: run the writer test first"
    for f in files:
        pal_file = f.with_suffix(".pal")  # the UI preview's own palette; the encoder test uses PAL
        pal = struct.unpack("<16H", pal_file.read_bytes()) if pal_file.exists() else PAL
        n = check(f.read_bytes(), f.with_suffix(".raw").read_bytes(), f.name, pal)
        assert n == 40, f"{f.name}: {n} IDAT chunks"
        print(f"  {f.name}: ok, {f.stat().st_size} bytes")
    print("png_enc.py: OK")


if __name__ == "__main__":
    main(sys.argv)
