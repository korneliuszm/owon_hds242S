#!/usr/bin/env python3
"""Find which FPGA register values depend on which part of the calibration record (emulation only).

    uv run --no-project --with unicorn python tools/re/fpgacaldep.py [-o out/firmware/caldep.txt] [--step 16]

The stock app keeps the 0x674-byte "TXT" calibration record in RAM at 0x20001E30 (loaded from
1:/system/table.bin, which holds the settings followed by a copy of that record). For each block of the
record this adds 8 to every 16-bit word in RAM, replays a fixed list of SCPI commands that rewrite the
front end, timebase and generator, and lists the registers whose final value differs from an unpatched
run. Nothing is written to any file except the report. Built on fpgaemu.py (boot snapshot).
"""
import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fpgaemu  # noqa: E402

TXT_RAM, TXT_LEN = 0x20001E30, 0x674
COMMANDS = [":CH1:SCALe 500mV", ":CH1:OFFSet 1", ":CH2:DISPlay ON", ":CH2:SCALe 2.00V", ":HORizontal:SCALe 1.0us",
            ":HORizontal:SCALe 2.0ms", ":TRIGger:SINGle:EDGe:LEVel 1V", ":FUNCtion:AMPLitude 1.5",
            ":FUNCtion:OFFSet 0.25", ":FUNCtion:FREQuency 12345"]


def run(snap, off, step):
    emu = fpgaemu.Emu()
    emu.restore(snap)
    if off is not None:
        raw = bytearray(emu.rd(TXT_RAM + off, step))
        for i in range(0, len(raw) - 1, 2):
            struct.pack_into("<H", raw, i, (struct.unpack_from("<H", raw, i)[0] + 8) & 0xFFFF)
        emu.uc.mem_write(TXT_RAM + off, bytes(raw))
    n0 = len(emu.log)
    for c in COMMANDS:
        emu.scpi(c, 20)
    state = {}
    for e in emu.log[n0:]:
        if e[0] == "W" and e[1] not in (0x01, 0x02, 0x84):
            state[e[1]] = e[2]
    return state


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("-o", "--out")
    p.add_argument("--from", dest="start", type=lambda x: int(x, 0), default=0x1E0)
    p.add_argument("--to", type=lambda x: int(x, 0), default=TXT_LEN)
    p.add_argument("--step", type=lambda x: int(x, 0), default=16)
    a = p.parse_args()
    snap = (fpgaemu.FW / "emu-boot.snap").read_bytes()  # made by `fpgaemu.py boot`
    base = run(snap, None, a.step)
    lines = ["# record offset: registers whose value changed (base>patched); commands: " + "; ".join(COMMANDS)]
    for off in range(a.start, a.to, a.step):
        st = run(snap, off, min(a.step, a.to - off))
        diff = ["%02X %04X>%04X" % (r, base.get(r, 0), st.get(r, 0)) for r in sorted(set(base) | set(st))
                if base.get(r) != st.get(r)]
        lines.append("%03X-%03X: %s" % (off, off + a.step - 1, "  ".join(diff) or "-"))
        print(lines[-1], flush=True)
    if a.out:
        Path(a.out).write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
