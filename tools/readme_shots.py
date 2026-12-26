#!/usr/bin/env python3
"""The README's four pictures, docs/images/{scope-decode,meter,gen,menu-root}.png, taken from the scope on USB.

    readme_shots.py [-o DIR]        # default docs/images

Before every release (docs/releasing.md): run it on the release's firmware, then look at each picture. A 1X probe from
Gen Out to CH1, the meter's jacks empty. The generator sends "FreeHDS" as a UART at 115200 baud; without its decode
nothing is written. Settings are given back, the output is off at the end. Run in this repo's .venv.
"""

import argparse
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE / "host")]
from featcheck import KEYS  # noqa: E402

TEXT, BAUD, GAP = b"FreeHDS", 115200, 60  # GAP: idle bits after the text
MORE = ("MEAS:SHOW", "DEC:PROT", "DEC:UART:BAUD", "DEC:UART:POL", "DEC:UART:SOUR", "DEC:UART:FORM")
SCENE = (
    "RUN", "ACQ:MODE RTIM", "ACQ:TYPE NORM", "ACQ:ROLL OFF", "ACQ:MDEP 8000", "CHAN2:DISP OFF", "CHAN1:PROB 1", "CHAN1:COUP DC",
    "CHAN1:BWL OFF", "CHAN1:SCAL 1", "CHAN1:OFFS -1", "TIM:SCAL 1e-4", "TIM:OFFS 4e-4", "TRIG:MODE EDGE", "TRIG:COUP DC",
    "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:SLOP NEG", "TRIG:EDGE:LEV 1.5", "TRIG:HOLD 7e-4", "TRIG:SWE AUTO", "MEAS:SHOW COUN,VPP",
    "DEC:UART:BAUD AUTO", "DEC:UART:POL NORM", "DEC:UART:SOUR CHAN1", "DEC:UART:FORM ASC", "DEC:PROT UART", "DISP:CONT THINTRACE,1",
    "OUTP:LOAD INF", "SOUR:VOLT 3.3", "SOUR:VOLT:OFFS 1.65",
)  # fmt: skip


def uart(text: bytes) -> list[int]:
    """TEXT as 8N1 and GAP bits of idle, two points a bit."""
    bits = [b for c in text for b in (0, *(c >> k & 1 for k in range(8)), 1)] + [1] * GAP
    return [4095 * b for b in bits for _ in range(2)]


def upload(s, data: bytes):
    s.link.write(f"SOUR:ARB:DATA #{len(str(len(data)))}{len(data)}".encode() + data + b"\n", 2000)


def shot(s) -> bytes:
    time.sleep(1.5)  # the screen settles, a decode runs twice a second
    return s.query_ieee("DISP:DATA?", timeout_ms=8000)


def take(s) -> dict[str, bytes]:
    out = {}
    codes = uart(TEXT)
    for c in SCENE:
        s.write(c)
    s.write(f"SOUR:ARB:SRAT {2 * BAUD}")
    upload(s, b"".join(c.to_bytes(2, "little") for c in codes))
    for c in ("SOUR:FUNC ARB", "SOUR:ARB:WAVE USER", "OUTP ON"):
        s.write(c)
    out["scope-decode"] = shot(s)
    rows = [r.split(",") for r in s.query_ieee("DEC:DATA?").decode().split("\n") if r.count(",") >= 4]
    got = bytes(int(r[2], 16) for r in rows if r[2])
    if TEXT not in got:
        raise SystemExit(f"CH1 decodes as {got!r}, not {TEXT!r}: is the probe (1X) on Gen Out?")
    for c in ("DEC:PROT OFF", "SOUR:FUNC SIN", "SOUR:FREQ 1000", "SOUR:VOLT 3", "SOUR:VOLT:OFFS 0", "SYST:MODE GEN"):
        s.write(c)
    out["gen"] = shot(s)
    for c in ("OUTP OFF", "SYST:MODE DMM", "CONF:VOLT:DC"):
        s.write(c)
    time.sleep(3)
    out["meter"] = shot(s)
    s.write("SYST:MODE SCOP")
    time.sleep(1)
    s.write(":SYSTem:KEY MENU")
    try:
        out["menu-root"] = shot(s)
    finally:
        s.write(":SYSTem:KEY BACK")
        time.sleep(0.5)
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-o", type=Path, default=HERE.parent / "docs/images", metavar="DIR", help="where to (docs/images)")
    a = ap.parse_args()
    from io import BytesIO

    import hds25s
    from PIL import Image

    s = hds25s.HDS25S()
    try:
        idn = s.query("*IDN?").split(",")
        table = s.query_ieee("SOUR:ARB:DATA?") if int(s.query("SOUR:ARB:POIN?")) else b""
        mode, thin = s.query("ACQ:MODE?"), s.query("DISP:CONT? THINTRACE")[0]
        try:
            with s.kept(*KEYS, *MORE):
                try:
                    shots = take(s)
                finally:
                    s.write("OUTP OFF")
                    if table:
                        s.link.drain()
                        upload(s, table)
        finally:
            s.write(f"ACQ:MODE {mode}")
            if thin in "01":  # "N"AN under stock's gateware
                s.write(f"DISP:CONT THINTRACE,{thin}")
    finally:
        s.close()
    a.o.mkdir(parents=True, exist_ok=True)
    for name, bmp in shots.items():
        im = Image.open(BytesIO(bmp))
        im.resize((2 * im.width, 2 * im.height), Image.NEAREST).save(a.o / f"{name}.png", optimize=True)
    print(f"{len(shots)} pictures of an {idn[1]} with {idn[0]} {idn[-1]} in {a.o}: look at each, and check the README's caption")
    return 0


if __name__ == "__main__":
    sys.exit(main())
