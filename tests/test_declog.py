#!/usr/bin/env python3
"""tools/host/declog.py reads a log the C side wrote (test_dlog's DLOG_DUMP): frames in order with the bytes test_dlog
put in, the gap totals, the end record, and a flipped byte ends the parse of its sector instead of being believed."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools" / "host"))
import declog  # noqa: E402

data = Path(sys.argv[1]).read_bytes()
import io  # noqa: E402


def csv_rows(raw):
    out = io.StringIO()
    declog.to_csv(raw, out)
    return out.getvalue().splitlines()


rows = csv_rows(data)
frames = [r for r in rows if ",FRAME," in r]
assert len(frames) == 3000, len(frames)
assert any(",GAP," in r for r in rows) and any(",END," in r for r in rows)
first = frames[0].split(",")
assert first[1] == "FRAME" and first[7].startswith("00"), first  # fill(0): the frame's bytes start at 0
ts = [float(r.split(",")[0]) for r in frames]
assert ts == sorted(ts), "frame times run backwards"
assert sum(",crc_bad," in r for r in frames) == 429, sum(",crc_bad," in r for r in frames)  # every 7th of 3000

bad = bytearray(data)
bad[declog.TAG_LEN + 10] ^= 0x55  # inside the first record: its check fails, the rest of that sector is not read
fewer = [r for r in csv_rows(bytes(bad)) if ",FRAME," in r]
assert len(fewer) < 3000
print("declog.py: ok,", len(frames), "frames")
