#!/usr/bin/env python3
"""Read the open firmware's debug log over SWD (debugprobe on the MCU header), without halting.

Reads the log ring in RAM (addresses from the build's app.elf), prints new lines with the Mac's time, saves them
to out/swdlog/<time>.log, and moves the firmware's `tail` on so the ring never fills. Don't run it alongside a
BLE `LOG?` poll (blelog.py): both consume the ring.
"""
import argparse
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from meterlink import Ocd  # noqa: E402

ELF = HERE.parents[1] / "build" / "app.elf"
NM = "arm-none-eabi-nm"


def symbols(elf: Path) -> dict[str, tuple[int, int]]:
    """name -> (address, size) for the log module's statics."""
    out = subprocess.run([NM, "-S", str(elf)], check=True, capture_output=True, text=True).stdout
    syms = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[3] in ("ring", "head", "tail", "dropped"):
            syms[parts[3]] = (int(parts[0], 16), int(parts[1], 16))
    missing = {"ring", "head", "tail", "dropped"} - syms.keys()
    if missing:
        raise SystemExit(f"{elf}: no symbols {', '.join(sorted(missing))} (not a build with log.c?)")
    return syms


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--elf", type=Path, default=ELF, help=f"default: {ELF}")
    ap.add_argument("--interface", default="interface/cmsis-dap.cfg")
    ap.add_argument("-t", "--time", type=float, help="stop after SECONDS (default: until Ctrl-C)")
    ap.add_argument("--interval", type=float, default=0.25)
    args = ap.parse_args()

    s = symbols(args.elf)
    ring, size = s["ring"]
    out = HERE.parents[1] / "out" / "swdlog"
    out.mkdir(parents=True, exist_ok=True)
    path = out / f"{time.strftime('%Y%m%d-%H%M%S')}.log"
    ocd = Ocd(args.interface)
    pos, partial, end = None, b"", (time.time() + args.time) if args.time else None
    try:
        with path.open("w") as f:
            print(f"logging to {path}")
            while end is None or time.time() < end:
                head = ocd.read(s["head"][0], 32, 1)[0]
                if pos is None:
                    pos = ocd.read(s["tail"][0], 32, 1)[0]
                if head - pos > size:  # more than a ring behind: the oldest is gone
                    print(f"(skipped {head - pos - size} bytes)")
                    pos = head - size
                if head != pos:
                    n, start = head - pos, pos % size
                    first = min(n, size - start)  # up to the ring's end, then the wrapped rest
                    data = bytes(ocd.read(ring + start, 8, first))
                    if n > first:
                        data += bytes(ocd.read(ring, 8, n - first))
                    ocd.cmd(f"mww {s['tail'][0]:#x} {head:#x}")
                    pos = head
                    partial += data
                    *lines, partial = partial.split(b"\r\n")
                    for ln in lines:
                        text = f"{time.strftime('%H:%M:%S')}  {ln.decode(errors='replace')}"
                        print(text)
                        f.write(text + "\n")
                    f.flush()
                time.sleep(args.interval)
    except KeyboardInterrupt:
        pass
    finally:
        dropped = ocd.read(s["dropped"][0], 32, 1)[0]
        if dropped:
            print(f"firmware dropped {dropped} lines (ring full)")
        ocd.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
