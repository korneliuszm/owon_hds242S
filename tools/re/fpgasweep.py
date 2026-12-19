#!/usr/bin/env python3
"""Step the emulated stock app through SCPI commands and show which FPGA registers each one writes.

    uv run --no-project --with unicorn python tools/re/fpgasweep.py ":HORizontal:SCALe 1.0ms" ":HORizontal:SCALe 2.0ms" ...
    uv run --no-project --with unicorn python tools/re/fpgasweep.py --group timebase [--full] [-o FILE]
    uv run --no-project --with unicorn python tools/re/fpgasweep.py --keys 18 16 ...   # key numbers instead of SCPI

For every command: the reply (if any), then the registers whose last written value changed against the state
before the command ("reg old>new"), then GPIO line changes. --full lists the whole write sequence too.
Accesses the idle main loop makes anyway (LCD frame, status polls, measurement reads) are left out; --all
keeps them. Built on fpgaemu.py (same snapshot, same assumptions). --group runs a built-in command list.
"""
import argparse
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fpgaemu  # noqa: E402

TB = ["5.0ns", "10ns", "20ns", "50ns", "100ns", "200ns", "500ns", "1.0us", "2.0us", "5.0us", "10us", "20us", "50us",
      "100us", "200us", "500us", "1.0ms", "2.0ms", "5.0ms", "10ms", "20ms", "50ms", "100ms", "200ms", "500ms", "1.0s",
      "2.0s", "5.0s", "10s", "20s", "50s", "100s", "200s", "500s", "1000s"]
VDIV = ["10.0mV", "20.0mV", "50.0mV", "100mV", "200mV", "500mV", "1.00V", "2.00V", "5.00V", "10.0V"]
STREAMS = (0x84,)  # generator waveform table
GROUPS = {
    "timebase": [":HORizontal:SCALe " + t for t in TB],
    "vdiv": [":CH1:SCALe " + v for v in VDIV] + [":CH2:DISPlay ON"] + [":CH2:SCALe " + v for v in VDIV],
    "channel": [":CH1:COUPling AC", ":CH1:COUPling GND", ":CH1:COUPling DC", ":CH1:PROBe 10X", ":CH1:PROBe 1X",
                ":CH1:OFFSet 1", ":CH1:OFFSet 2", ":CH1:OFFSet -1", ":CH1:OFFSet 0", ":CH1:BANDwidth ON",
                ":CH1:BANDwidth OFF", ":CH1:DISPlay OFF", ":CH1:DISPlay ON", ":CH2:DISPlay ON", ":CH2:COUPling AC",
                ":CH2:COUPling DC", ":CH2:OFFSet 1", ":CH2:OFFSet 0", ":CH2:BANDwidth ON", ":CH2:DISPlay OFF"],
    "trigger": [":TRIGger:SINGle:EDGe FALL", ":TRIGger:SINGle:EDGe RISE", ":TRIGger:SINGle:EDGe:LEVel 0mV",
                ":TRIGger:SINGle:EDGe:LEVel 480mV", ":TRIGger:SINGle:EDGe:LEVel 1V", ":TRIGger:SINGle:EDGe:LEVel -1V",
                ":CH2:DISPlay ON", ":TRIGger:SOURce CH2", ":TRIGger:SOURce CH1", ":TRIGger:SWEep NORMal",
                ":TRIGger:SWEep SINGle", ":TRIGger:SWEep AUTO", ":TRIGger:COUPling AC", ":TRIGger:COUPling DC",
                ":HORizontal:OFFSet 1", ":HORizontal:OFFSet 2", ":HORizontal:OFFSet -1", ":HORizontal:OFFSet 0"],
    "acquire": [":ACQuire:MODe PEAK", ":ACQuire:MODe SAMPle", ":ACQuire:DEPMem 4K", ":ACQuire:DEPMem 8K",
                ":RUNNing STOP", ":RUNNing RUN", ":HORizontal:XY ON", ":HORizontal:XY OFF", ":HORizontal:COUNter ON",
                ":HORizontal:COUNter OFF", ":HORizontal:REFResh ON", ":HORizontal:REFResh OFF",
                ":MEASurement:DISPlay ON", ":MEASurement:DISPlay OFF"],
    "readout": [":DATa:WAVe:SCReen:CH1?", ":DATa:WAVe:SCReen:CH2?", ":TRIGger:STATus?", ":MEASurement:CH1:PKPK?",
                ":MEASurement:CH1:FREQuency?", ":MEASurement:CH1:PERiod?", ":MEASurement:CH1:AVERage?",
                ":MEASurement:CH1:RTime?", ":MEASurement:CH1:PWIDth?", ":MEASurement:CH1:RMS?",
                ":MEASurement:CH2:MAX?"],
    "gen": [":CHANnel ON", ":FUNCtion SINE", ":FUNCtion:FREQuency 1000", ":FUNCtion:FREQuency 2000",
            ":FUNCtion:FREQuency 1000000", ":FUNCtion:FREQuency 1", ":FUNCtion:AMPLitude 1", ":FUNCtion:AMPLitude 2",
            ":FUNCtion:AMPLitude 0.1", ":FUNCtion:OFFSet 0.5", ":FUNCtion:OFFSet -0.5", ":FUNCtion:OFFSet 0",
            ":FUNCtion SQUare", ":FUNCtion RAMP", ":FUNCtion:SYMMetry 25", ":FUNCtion PULSe", ":FUNCtion:DTYCycle 25",
            ":FUNCtion:WIDTh 0.0001", ":FUNCtion:RISing 0.00005", ":FUNCtion:FALing 0.00002", ":FUNCtion AmpALT",
            ":FUNCtion Sinc", ":FUNCtion:LOAD 50", ":FUNCtion:LOAD INF", ":FUNCtion SINE", ":CHANnel OFF",
            ":CHANnel ON"],
    "mode": [":MODe DMM", ":MODe AG", ":MODe OSC", ":DISPlay:BRIGhtness 50", ":DISPlay:BRIGhtness 100",
             ":FUNCtion:BUZZer ON", ":FUNCtion:BUZZer OFF"],
}


NOISY = (0x01, 0x02, 0xD6, 0xD7, 0xD8, 0xD9, 0xF2, 0xF3)  # LCD frame; thresholds recomputed every loop pass


def noise(e):
    return (e[0], e[1], e[3], e[2] if e[0] == "W" else 0)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("commands", nargs="*")
    p.add_argument("--group", choices=sorted(GROUPS))
    p.add_argument("--keys", action="store_true", help="commands are key numbers 1-18")
    p.add_argument("--full", action="store_true", help="also list the write sequence")
    p.add_argument("--all", action="store_true", help="keep the idle loop's accesses")
    p.add_argument("--settle", type=int, default=15)
    p.add_argument("--set", action="append", default=[], metavar="REG=VAL", help="FPGA read answer (hex)")
    p.add_argument("-o", "--out")
    a = p.parse_args()
    a.tick, a.verbose, a.frames, a.fresh = 3000, False, None, False
    emu = fpgaemu.booted(a)
    for kv in a.set:
        k, v = kv.split("=")
        emu.fpga.answers[int(k, 16)] = int(v, 16)
    n0 = len(emu.log)
    emu.settle(60)
    # idle noise: reads by (register, site); writes only when the same value recurs at the same site
    idle = set() if a.all else {(e[0], e[1], e[3], e[2] if e[0] == "W" else 0) for e in emu.log[n0:]}
    state = {}
    for e in emu.log:
        if e[0] == "W":
            state[e[1]] = e[2]
    lines = []
    for cmd in (GROUPS[a.group] if a.group else a.commands):
        n0, t0 = len(emu.log), len(emu.uart_tx)
        r = emu.key(int(cmd), a.settle) if a.keys else emu.scpi(cmd, a.settle)
        for _ in range(100):  # long jobs (waveform table reloads): run on until the loop is idle again
            n1 = len(emu.log)
            emu.run(100)
            if all(noise(e) in idle or e[1] in NOISY for e in emu.log[n1:]):
                break
        new = [e for e in emu.log[n0:] if noise(e) not in idle and e[1] not in NOISY]
        lines.append("## %s%s" % (cmd, "" if r == "ticks" else "  -> " + str(r)))
        if len(emu.uart_tx) > t0:
            rep = bytes(emu.uart_tx[t0:])
            lines.append("   reply: %r%s" % (rep[:80], " (%d bytes)" % len(rep) if len(rep) > 80 else ""))
        before = dict(state)
        seen = []
        for e in new:
            if e[0] == "W":
                state[e[1]] = e[2]
                if e[1] not in seen:
                    seen.append(e[1])
        for r_ in STREAMS:  # value streams: show length and CRC instead of the last value
            vals = [e[2] for e in new if e[0] == "W" and e[1] == r_]
            if vals:
                crc = zlib.crc32(b"".join(v.to_bytes(2, "little") for v in vals))
                lines.append("   stream %02X: %d values, crc %08X, min %04X max %04X, first %s" % (
                    r_, len(vals), crc, min(vals), max(vals), " ".join("%04X" % v for v in vals[:8])))
                seen.remove(r_)
                state.pop(r_, None)
        ch = ["%02X %s>%04X" % (r_, "%04X" % before[r_] if r_ in before else "----", state[r_])
              for r_ in sorted(seen) if before.get(r_) != state[r_]]
        same = ["%02X" % r_ for r_ in sorted(seen) if before.get(r_) == state[r_]]
        if ch:
            lines.append("   changed: " + "  ".join(ch))
        if same:
            lines.append("   rewritten, same value: " + " ".join(same))
        rd = sorted({e[1] for e in new if e[0] == "R"})
        if rd:
            lines.append("   read: " + " ".join("%02X" % x for x in rd))
        for e in new:
            if e[0] == "G":
                lines.append("   gpio port %s lines %04X at %08X" % ("ABCDE"[e[1] - 2], e[2], e[3]))
        if a.full:
            lines += ["      " + x for x in fpgaemu.fmt_log(new)]
        if emu.stop_reason:
            lines.append("# stopped: " + emu.stop_reason)
            break
    text = "\n".join(lines) + "\n"
    if a.out:
        Path(a.out).write_text(text)
        print("%d lines -> %s" % (len(lines), a.out))
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
