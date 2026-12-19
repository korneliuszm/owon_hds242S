#!/usr/bin/env python3
"""Hardware check of OpenOSC's newer SCPI on the scope (docs/scpi.md "Menu rows", "Settings paths", "Self calibration"):
SYST:CAP?, SYST:SET, <menu>:CONT, ANAL:ACT, SYST:CAL and the Mode key's tap and hold.

    openosc_scpi_check.py [--ble [NAME]]

Run in this repo's .venv with the scope on the open firmware, on the scope screen. Everything it changes is put
back (brightness, grid, trigger level, screen); it starts no calibration, touches no generator output and selects
no meter current path. Prints one line per check and exits 1 if any failed.
"""
import argparse
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
fails = 0


def connect(ble):
    sys.path.append(str(HERE / "host"))
    import hds25s  # noqa: E402
    return hds25s.HDS25S(ble=ble) if ble else hds25s.HDS25S()


def check(name: str, ok: bool, got):
    global fails
    fails += not ok
    print(f"{'ok  ' if ok else 'FAIL'} {name}: {got}")


def err(s) -> int:
    return int(s.query("SYST:ERR?").split(",")[0])


def set_err(s, cmd: str) -> int:
    """A write and the error it left (0: none)."""
    s.write(cmd)
    return err(s)


def mode_after(s, key: str, wait: float) -> str:
    s.write(f":SYSTem:KEY {key}")
    time.sleep(wait)
    return s.query("SYST:MODE?")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ble", nargs="?", const="HDS25S", help="through the BLE bridge (its name, default HDS25S)")
    s = connect(ap.parse_args().ble)
    while err(s):  # an older session's errors
        pass
    start = s.query("SYST:MODE?")
    if not start.startswith("SCOP"):
        s.write("SYST:MODE SCOP")
        time.sleep(0.5)

    cap = s.query("SYST:CAP?")
    check("SYST:CAP? lists CONT, MENU and CAL", "CONT;MENU" in cap and "CAL=ZERO" in cap, cap)

    keys = s.query('SYST:SET:KEYS? ""')
    check("SYST:SET:KEYS? \"\"", keys.startswith("12,12,"), keys)
    bright = s.query('SYST:SET? "display.brightness"')
    try:
        e = set_err(s, 'SYST:SET "display.brightness",65')
        got = s.query('SYST:SET? "display.brightness"')
        check("brightness 65 -> nearest level", e == 0 and got == "70", f"{got}, error {e}")
        e = set_err(s, 'SYST:SET "display.brightness",5')
        check("brightness 5 refused", e == -222, e)
    finally:
        s.write(f'SYST:SET "display.brightness",{bright}')
    got = s.query('SYST:SET? "display.brightness"')
    check("brightness back", got == bright, got)
    check("power.wake reads a name", s.query('SYST:SET? "power.wake"').startswith('"'), s.query('SYST:SET? "power.wake"'))
    check("swap_channels false", s.query('SYST:SET? "display.swap_channels"') == "false", "")
    check("unknown path -224", set_err(s, 'SYST:SET "nope",1') == -224, "")
    for old in ("SYST:DISP:BRIG 7", "SYST:POW:WAKE OFF", "MEAS:SPAN REC", "CURS:DISP ON", "DISP:GRID ON",
                "SYST:TRIM:ABOR"):
        check(f"retired {old}", set_err(s, old) == -113, "")

    grid = s.query("DISP:CONT? GRID")
    idx = int(grid.split(",")[0])
    try:
        e = set_err(s, f"DISP:CONT GRID,{1 - idx}")
        got = s.query("DISP:CONT? GRID")
        check("DISP:CONT GRID flips", e == 0 and got.startswith(f"{1 - idx},"), f"{grid} -> {got}")
    finally:
        s.write(f"DISP:CONT GRID,{idx}")
    check("grid back", s.query("DISP:CONT? GRID") == grid, grid)
    check("CHAN1:CONT? SCALE", '"' in s.query("CHAN1:CONT? SCALE"), s.query("CHAN1:CONT? SCALE"))
    check("CHAN2:CONT:OPT? SCALE", s.query("CHAN2:CONT:OPT? SCALE").startswith("19,19,"), s.query("CHAN2:CONT:OPT? SCALE"))
    scale = int(s.query("CHAN1:CONT? SCALE").split(",")[0])
    probe = int(s.query("CHAN1:CONT? PROBE").split(",")[0])
    e = set_err(s, f"CHAN1:CONT SCALE,{18 if probe < 3 else 0}")  # outside this probe's ten: not taken
    got = int(s.query("CHAN1:CONT? SCALE").split(",")[0])
    check("CHAN1:CONT SCALE outside the probe's window -222", e == -222 and got == scale, f"error {e}, index {got}")
    check("MEAS:CONT? BASIS", '"' in s.query("MEAS:CONT? BASIS"), s.query("MEAS:CONT? BASIS"))
    got = s.query("ACQ:CONT? TIMEBASE")
    check("ACQ:CONT? TIMEBASE NAN", got == "NAN" and err(s) == -224, got)
    got = s.query("SYST:DMM:CONT? RELATIVE")
    check("the meter's menu off its screen", got == "NAN" and err(s) == -113, got)

    level = s.query("TRIG:EDGE:LEV?")
    try:
        check("ANAL:ACT TRIGGERMIDPOINT", set_err(s, "ANAL:ACT TRIGGERMIDPOINT") == 0, s.query("TRIG:EDGE:LEV?"))
    finally:
        s.write(f"TRIG:EDGE:LEV {level}")
    check("trigger level back", s.query("TRIG:EDGE:LEV?") == level, level)
    check("ANAL:ACT SAVECSV -241", set_err(s, "ANAL:ACT SAVECSV") == -241, "")
    check("ANAL:ACT unknown -224", set_err(s, "ANAL:ACT SIDEWAYS") == -224, "")

    stat = s.query("SYST:CAL:STAT?")
    check("SYST:CAL:STAT? idle", len(stat.split(",")) == 5 and stat.split(",")[1] == "IDLE", stat)
    check("SYST:CAL:ABOR with nothing running", set_err(s, "SYST:CAL:ABOR") == 0, "")
    check("SYST:CAL:GAIN -241", set_err(s, "SYST:CAL:GAIN") == -241, "")
    check("SYST:CAL:ZERO unknown kind -224", set_err(s, "SYST:CAL:ZERO SIDEWAYS") == -224, "")

    try:  # Mode: a tap at its release, a hold at 1 s (OpenOSC #293)
        got = mode_after(s, "MODE", 0.8)
        check("Mode tap: scope -> meter", got.startswith("DMM"), got)
        got = s.query("SYST:DMM:CONT? RESETSTATISTICS")
        check("SYST:DMM:CONT? RESETSTATISTICS on the meter", got == "ACTION", got)
        got = mode_after(s, "MODE", 0.8)
        check("Mode tap: meter -> scope", got.startswith("SCOP"), got)
        got = mode_after(s, "MODE,1200", 1.6)
        check("Mode hold: scope -> generator", got.startswith("GEN"), got)
        got = mode_after(s, "MODE,1200", 1.6)
        check("Mode hold: generator -> meter", got.startswith("DMM"), got)
        s.write("SYST:MODE GEN")
        time.sleep(0.5)
        got = mode_after(s, "MODE", 0.8)
        check("Mode tap: generator -> scope", got.startswith("SCOP"), got)
    finally:
        s.write(f"SYST:MODE {start[:4] if start.startswith('SCOP') else start}")
        time.sleep(0.5)
    check("errors left", err(s) == 0, "")
    s.close()
    print(f"{fails} failed")
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
