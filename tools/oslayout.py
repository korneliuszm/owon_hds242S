"""The flash layout and the on-flash formats, read from src/layout.h (the single source of truth) for the tools.

    import oslayout as L;  L.COMMIT_PAGE, L.BOARD_1M.app_base, L.slot_header(version, image), L.vectors_ok(img, base) ...
"""
import re
import struct
import zlib
from dataclasses import dataclass
from pathlib import Path

LAYOUT_H = Path(__file__).resolve().parent.parent / "src" / "layout.h"


def parse(path: Path = LAYOUT_H) -> dict:
    """Every object-like #define that evaluates to an integer, with UL(x) as x and earlier names substituted. Where a
    name is defined twice (under #ifdef) the first definition counts."""
    defs = {}
    for m in re.finditer(r"^#define[ \t]+(\w+)[ \t]+(.+?)[ \t]*(?://.*)?$", path.read_text(), re.M):
        defs.setdefault(m.group(1), m.group(2))
    values: dict = {}
    for _ in range(len(defs)):  # repeat until the dependencies resolve
        for name, text in defs.items():
            if name in values:
                continue
            expr = re.sub(r"UL\(([^)]*)\)", r"(\1)", text)
            expr = re.sub(r"\b(0[xX][0-9A-Fa-f]+|\d+)[uU]\b", r"\1", expr)
            try:
                values[name] = int(eval(expr, {"__builtins__": {}}, values))  # noqa: S307 (our own header)
            except Exception:
                pass
    return values


_L = parse()
globals().update({k: v for k, v in _L.items() if k.isupper()})

LOADER_VERSION = _L["LOADER_VERSION_DEFAULT"]
SLOT_BASES = (_L["SLOT_A_BASE"], _L["SLOT_B_BASE"])


@dataclass(frozen=True)
class Board:
    """What differs between the two boards (src/boardmap.c's table, for the tools)."""
    name: str
    stage0_base: int
    stage0_version: int
    app_base: int
    app_max: int


BOARD_512K, BOARD_1M = (Board(f"{n} KB" if s == "512K" else f"{n} MB", *(_L[f"{k}_{s}"] for k in (
    "STAGE0_BASE", "STAGE0_VERSION", "APP_BASE", "APP_MAX"))) for s, n in (("512K", 512), ("1M", 1)))


def vectors_ok(img: bytes, base: int, length: int | None = None) -> bool:
    length = len(img) if length is None else length
    sp, reset = struct.unpack_from("<II", img)
    return (_L["RAM_BASE"] < sp <= _L["MAILBOX_ADDR"] and sp % 8 == 0 and reset & 1
            and base <= reset - 1 < base + length)


def loader_tag(img: bytes) -> int | None:
    """The loader image's version from its tag at LOADER_TAG_OFF, None without a valid tag."""
    off = _L["LOADER_TAG_OFF"]
    if len(img) < off + 8:
        return None
    magic, version = struct.unpack_from("<II", img, off)
    return version if magic == _L["LOADER_TAG_MAGIC"] and version else None


def check_loader(img: bytes, slot: int, name: str = "loader") -> int:
    """Raises ValueError unless IMG is a loader linked for SLOT and fits it; returns its version."""
    if not 8 <= len(img) <= _L["SLOT_IMAGE_MAX"]:
        raise ValueError(f"{name}: {len(img)} bytes does not fit a slot's {_L['SLOT_IMAGE_MAX']}")
    if not vectors_ok(img, SLOT_BASES[slot]):
        raise ValueError(f"{name}: not linked at slot {'AB'[slot]} ({SLOT_BASES[slot]:#x})")
    version = loader_tag(img)
    if version is None:
        raise ValueError(f"{name}: no loader tag at {_L['LOADER_TAG_OFF']:#x}")
    return version


def slot_header(version: int, image: bytes) -> bytes:
    magic, crc, length = _L["SLOT_MAGIC"], zlib.crc32(image), len(image)
    return struct.pack("<5I", magic, version, length, crc, ~(magic ^ version ^ length ^ crc) & 0xFFFFFFFF)


def slot_page(image: bytes, slot: int) -> bytes:
    """A whole slot as flashed: the image, FF up to the header page, the header page (FF after the header)."""
    version = check_loader(image, slot, f"slot {'AB'[slot]} loader")
    out = image + b"\xff" * (_L["SLOT_HEADER_OFF"] - len(image)) + slot_header(version, image)
    return out + b"\xff" * (_L["SLOT_SIZE"] - len(out))


def stage0_tag(page: bytes) -> int:
    """The stage 0 version from its tag at STAGE0_TAG_OFF; 1 for a stage 0 without one (the first build)."""
    off = _L["STAGE0_TAG_OFF"]
    if len(page) < off + 8:
        return 1
    magic, version = struct.unpack_from("<II", page, off)
    return version if magic == _L["STAGE0_TAG_MAGIC"] else 1


def lead_ok(app: bytes) -> bool:
    """APP is an app.bin for both boards: its lead page has our tag, the image after it its own, both start the same
    way, and the page does not pass for a 1 MB board's stage 0 (boardmap.c)."""
    size, link = _L["LEAD_SIZE"], _L["APP_LINK_BASE"]
    if len(app) < size + _L["APP_TAG_OFF"] + 8:
        return False
    return (struct.unpack_from("<3I", app, _L["LEAD_TAG_OFF"]) == (_L["LEAD_TAG_MAGIC"], _L["LEAD_VERSION"], link)
            and struct.unpack_from("<2I", app, size + _L["APP_TAG_OFF"]) == (_L["APP_TAG_MAGIC"], link)
            and app[:8] == app[size:size + 8] and vectors_ok(app[size:], link)
            and struct.unpack_from("<I", app, _L["STAGE0_TAG_OFF"])[0] != _L["STAGE0_TAG_MAGIC"])


def commit_record(app: bytes) -> bytes:
    magic, length, crc = _L["COMMIT_MAGIC"], len(app), zlib.crc32(app)
    return struct.pack("<4I", magic, length, crc, ~(magic ^ length ^ crc) & 0xFFFFFFFF)
