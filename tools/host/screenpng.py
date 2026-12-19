"""The scope's screenshots are PNG files made by the firmware (src/png_enc.c): 320x240, 4-bit
indexed, one palette of 16 colours. oscm.py writes the bytes as they come; this module checks that a reply is a whole
PNG and, for tools that look at pixels, reads one back as RGB565 values (standard library only).
"""
import struct
import zlib

W, H = 320, 240
SIGNATURE = b"\x89PNG\r\n\x1a\n"


def png_length(data: bytes) -> int | None:
    """The length of the PNG at the start of DATA if it is complete (it ends with its IEND chunk), else None.
    Raises ValueError when it is not a PNG at all."""
    if data[:8] != SIGNATURE:
        raise ValueError(f"not a PNG: {data[:16]!r}")
    pos = 8
    while pos + 12 <= len(data):
        (n,) = struct.unpack(">I", data[pos:pos + 4])
        end = pos + 12 + n
        if end > len(data):
            return None
        if data[pos + 4:pos + 8] == b"IEND":
            return end
        pos = end
    return None


def read_png(data: bytes) -> tuple[list[int], list[int]]:
    """(palette as RGB565, pixels as palette indexes, row by row) of a firmware PNG; every chunk CRC and the zlib
    Adler-32 are checked. ValueError for anything else (other sizes, depths, filters)."""
    if png_length(data) is None:
        raise ValueError("truncated PNG")
    pos, pal, idat = 8, [], b""
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        (crc,) = struct.unpack(">I", data[pos + 8 + n:pos + 12 + n])
        if crc != zlib.crc32(kind + body):
            raise ValueError(f"bad CRC in {kind!r}")
        if kind == b"IHDR" and body != struct.pack(">IIBBBBB", W, H, 4, 3, 0, 0, 0):
            raise ValueError(f"unexpected IHDR {body.hex()}")
        elif kind == b"PLTE":
            pal = [(r >> 3) << 11 | (g >> 2) << 5 | b >> 3 for r, g, b in struct.iter_unpack("BBB", body)]
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    raw = zlib.decompress(idat)
    stride = W // 2 + 1
    if len(raw) != H * stride:
        raise ValueError(f"{len(raw)} bytes of scanlines")
    pix = []
    for y in range(H):
        row = raw[y * stride:(y + 1) * stride]
        if row[0] != 0:
            raise ValueError(f"filter {row[0]} in row {y}")
        for b in row[1:]:
            pix += (b >> 4, b & 15)
    return pal, pix


def rgb565(data: bytes) -> list[int]:
    """The screen's pixels as RGB565, as the old raw read-back gave them."""
    pal, pix = read_png(data)
    return [pal[i] for i in pix]
