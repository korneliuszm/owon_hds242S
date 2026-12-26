#!/usr/bin/env python3
"""Builds the image of a first install (and any layout change) over SWD, from stage0.bin or stage0-1mb.bin,
loader_a.bin, loader_b.bin and app.bin, in layout V3 (src/layout.h): stage 0 padded with FF to the main image, the
main image, FF up to slot A, both loader slots with their headers (same version, so A boots), and the commit record,
so the loader starts the image at once. Stage 0 names the board: for the 1 MB one app.bin goes in without its lead
page. Written with `tools/re/mcuflash.py write-app build/install.bin` (install-1mb.bin).

    tools/mkinstall.py stage0.bin loader_a.bin loader_b.bin app.bin install.bin      (run by the build)
"""
import sys
from pathlib import Path

import oslayout as L


def build(stage0: bytes, loader_a: bytes, loader_b: bytes, app: bytes) -> bytes:
    board = next((b for b in (L.BOARD_512K, L.BOARD_1M)
                  if 8 <= len(stage0) <= L.STAGE0_SIZE and L.vectors_ok(stage0, b.stage0_base, L.STAGE0_SIZE)), None)
    if board is None:
        raise ValueError(f"stage 0: {len(stage0)} bytes, linked for neither board or too big")
    if L.stage0_tag(stage0) < board.stage0_version:
        raise ValueError(f"stage 0 has no version tag of {board.stage0_version} at page offset {L.STAGE0_TAG_OFF:#x}")
    if not L.lead_ok(app):
        raise ValueError("main image: no lead page and tags for both boards (src/lead.c)")
    if board is L.BOARD_1M:
        app = app[L.LEAD_SIZE:]
    if not 8 <= len(app) <= board.app_max or not L.vectors_ok(app, board.app_base):
        raise ValueError(f"main image: {len(app)} bytes (of {board.app_max}), or not linked at {board.app_base:#x}")
    a, b = L.slot_page(loader_a, 0), L.slot_page(loader_b, 1)
    if L.loader_tag(loader_a) != L.loader_tag(loader_b):
        raise ValueError("the two loader links have different versions")
    out = stage0 + b"\xff" * (L.STAGE0_SIZE - len(stage0)) + app + b"\xff" * (board.app_max - len(app)) + a + b
    out += L.commit_record(app)
    assert len(out) == L.COMMIT_PAGE - board.stage0_base + 16
    return out


def main() -> int:
    if len(sys.argv) != 6:
        sys.exit(__doc__)
    stage0, a, b, app = (Path(p).read_bytes() for p in sys.argv[1:5])
    try:
        out = build(stage0, a, b, app)
    except ValueError as e:
        sys.exit(f"mkinstall: {e}")
    Path(sys.argv[5]).write_bytes(out)
    print(f"{Path(sys.argv[5]).name}: stage 0 {len(stage0)} of {L.STAGE0_SIZE}, loaders {len(a)} and {len(b)} of "
          f"{L.SLOT_IMAGE_MAX} (version {L.loader_tag(a)}), app.bin {len(app)} of {L.APP_MAX_512K} bytes, committed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
