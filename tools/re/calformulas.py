#!/usr/bin/env python3
"""Compute the calibration-dependent FPGA register values the stock HDS25S firmware (V8.8.0) writes, from a
unit's calibration record. Pure Python, no hardware. Formulas: docs/re/fpga-registers.md, "Calibration formulas".

    python tools/re/calformulas.py record                         # where the record is, model string, key fields
    python tools/re/calformulas.py gen 1.0 0 1000 [--load 50] [--off]   # Vpp, offset V, Hz -> 54, 5B, 56
    python tools/re/calformulas.py tdelay 1ms [--depth 4K] [--hoff 0]   # timebase -> 22/23, 24
    python tools/re/calformulas.py tdelay --rate 250 --zip 1 --interp 20 # or the acquisition values directly
    python tools/re/calformulas.py trig 0.48 1.0 [--pos 0] [--fall]     # level V, V/div -> 33/34 (or 35/36)
    python tools/re/calformulas.py check                          # this unit: compare with SWD and emulation values

The record (0x674 bytes, "TXT") is read from out/firmware/gd32f303-flash-a.bin at 0x0807D800 unless --record
names a raw record file or --table names 1:/system/table.bin (record at 0x1C0). Integer and float steps follow
stock's (C truncation, float32 where stock uses single precision) so results are bit-exact, not approximate.
"""
import argparse
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parents[2]
FLASH = HERE / "out" / "firmware" / "gd32f303-flash-a.bin"
REC_FLASH_OFF, REC_LEN = 0x7D800, 0x674

RATES = [1000.0, 500.0, 250.0, 125.0, 100.0, 62.5, 50.0, 25.0, 12.5, 10.0]  # MS/s, stock table 08046AA4 (start)
SB_TABLE = [0, 1, 2, 4]  # ADC samples per FPGA clock -> row (08046DD4)
INTERP_TABLE = [0, 1, 2, 3, 4, 5, 7, 8, 10, 13, 20, 25, 40, 50, 80, 100]  # 08046D98, index + 22
ZIP_TABLE = [2, 3, 4, 5, 8, 10, 13, 20, 25, 40, 50, 80, 100, 125, 200, 250, 400, 500, 800, 1000, 1250, 2000]  # 08046DA8


def f32(x):
    """Round to IEEE single, as stock's float variables do."""
    return struct.unpack("<f", struct.pack("<f", x))[0]


def cdiv(a, b):
    """Cortex-M sdiv: truncates toward zero, and x / 0 = 0 (stock hits that when interpolating below 125 MS/s)."""
    if b == 0:
        return 0
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def cmod(a, b):
    return a - b * cdiv(a, b)


def s16(x):
    x &= 0xFFFF
    return x - 0x10000 if x & 0x8000 else x


class Record:
    def __init__(self, raw):
        if len(raw) < REC_LEN:
            raise SystemExit("record too short: %d bytes" % len(raw))
        self.raw = bytearray(raw[:REC_LEN])

    def h(self, off):
        return struct.unpack_from("<h", self.raw, off)[0]

    def H(self, off):
        return struct.unpack_from("<H", self.raw, off)[0]

    def i(self, off):
        return struct.unpack_from("<i", self.raw, off)[0]

    @property
    def model(self):
        return self.raw[0x3C:0x50].split(b"\0")[0].decode("ascii", "replace")

    # model switches stock tests on this string (08016A64 ... 08016C68)
    def has_ls(self):  # "_LS" after position 3 (08016BC0)
        m = self.model
        return any(m[k:k + 3] == "_LS" for k in range(4, len(m)))

    def is_20(self):  # bytes +0x40/+0x41 == "20" (08016A94); "10" is 08016A64
        return self.raw[0x40:0x42] == b"20"

    def is_10(self):
        return self.raw[0x40:0x42] == b"10"


def load_record(a):
    if a.record:
        return Record(Path(a.record).read_bytes())
    if a.table:
        return Record(Path(a.table).read_bytes()[0x1C0:0x1C0 + REC_LEN])
    return Record(FLASH.read_bytes()[REC_FLASH_OFF:REC_FLASH_OFF + REC_LEN])


# ---- generator: 54 (range), 5B (amplitude DAC), 56 (offset DAC); writer 0801E554 ------------------------
FLAT_BANDS = [  # (lower edge in uHz, record word at the edge, word at the next edge, span in 10 kHz units)
    (25e12, 0x1F8, 0x1EC, 500), (20e12, 0x1F6, 0x1F8, 500), (15e12, 0x1F4, 0x1F6, 500),
    (10e12, 0x1F2, 0x1F4, 500), (5e12, 0x1F0, 0x1F2, 500), (1e12, 0x1EE, 0x1F0, 400)]


def flatness(rec, f_uhz, top_mhz=30):
    """Correction in 0.01 % (flag +0x7E = 1) or raw counts (flag != 1), float32 as stock keeps it."""
    if top_mhz == 30 and not f_uhz <= 29999999999999.0:
        return f32(rec.h(0x1EC))
    bands = FLAT_BANDS if top_mhz == 30 else FLAT_BANDS[1:]
    if top_mhz == 25 and not f_uhz <= 24999999999999.0:  # *likely* (0801F2AA, not reachable on this unit)
        return f32(rec.h(0x1F8))
    for edge, lo, hi, span in bands:
        if not f_uhz <= edge - 1:
            frac = (f_uhz - edge) / 1e10
            return f32(float(rec.h(lo)) + frac * (f32(rec.h(hi) - rec.h(lo)) / span))
    return 0.0


def gen(rec, amp_mv, off_mv, freq_hz, load_ohm=None, output_on=True):
    """Register values for amplitude (mV peak-to-peak at the load), offset (mV) and frequency (Hz)."""
    divisor = 1.0 if load_ohm is None else float(load_ohm) / float(load_ohm + 50)  # 080182E4: 50-ohm source
    amp = int(amp_mv / divisor)
    off = int(off_mv / divisor)
    n = rec.H(0x46A)
    xs = [rec.H(0x476 + 4 * k) for k in range(2 * n + 1)]
    ys = [rec.H(0x478 + 4 * k) for k in range(2 * n + 1)]
    i = next((k for k in range(2 * n) if xs[k] >= amp), 2 * n)
    r54 = rec.H(0x46C + 2 * (i // 2))
    if i % 2 == 0:
        dac = ys[i]
    else:
        dac = cdiv((amp - xs[i - 1]) * (ys[i] - ys[i - 1]), xs[i] - xs[i - 1]) + ys[i - 1]
    f_uhz = freq_hz * 1e6
    if rec.raw[0x7E] == 1:  # multiplicative flatness (this unit)
        corr = flatness(rec, f_uhz, 30)
        dac = int(f32(dac) * (corr / 10000 + 1.0))
    else:  # additive, scaled by amplitude above 500 mV (*likely*, not reachable on this unit)
        top = 30 if ("E" in rec.model or "U" in rec.model) else 25
        corr = flatness(rec, f_uhz, top)
        corr = f32(f32(f32(amp - 500) * corr) / f32(1500.0)) if amp > 500 else 0.0
        dac += int(corr)
    r5b = min(max(dac, 0), 0xFFFF)
    x0, y0, x1, y1 = (rec.i(0x4A0 + 4 * k) for k in range(4))
    v = off if output_on else 0  # output off: the 0 V code (settings +0x1A0)
    r56 = (cdiv((v - x0) * (y1 - y0), x1 - x0) + y0) & 0xFFFF
    return {"54": r54, "5B": r5b, "56": r56, "range": i // 2, "amp_mV": amp, "off_mV": off}


# ---- trigger-delay compensation 22/23 and 24 (08038EA4, fine start from 0803B758) -------------------------
TIMEBASES = {  # s/div -> (rate MS/s, zip = samples per column, interp), 8K, one channel (emulated)
    "5ns": (250, 1, 20), "10ns": (250, 1, 10), "20ns": (250, 1, 5), "50ns": (250, 1, 2), "100ns": (250, 1, 1),
    "200ns": (250, 2, 1), "500ns": (250, 5, 1), "1us": (250, 10, 1), "2us": (250, 20, 1), "5us": (125, 25, 1),
    "10us": (62.5, 25, 1), "20us": (25, 20, 1), "50us": (10, 25, 1), "100us": (5, 20, 1),
}


def tdelay_entry(rec, row, idx):
    """(coarse, fine) as stock reads them, after the corrections stock writes into its RAM copy."""
    base = {3: 0x53C, 4: 0x5CC}.get(row, 0x2BA + 0x90 * row)
    raw = bytearray(rec.raw)
    if row == 3 and not rec.has_ls():
        struct.pack_into("<hh", raw, 0x5C0, -57, 0)  # row 3, entry 33 (08039186)
    if row in (0, 1, 2) and not (rec.has_ls() and rec.is_20()):
        struct.pack_into("<hh", raw, 0x466, -31, 22)  # row 2, entry 35 (08039210)
    off = base + 4 * idx
    if off + 4 > len(raw):
        raise ValueError("entry outside the record")
    return struct.unpack_from("<hh", raw, off)


def fine_start(rec, rate, zip_, interp, hoff_cols):
    """The part of 24 that comes from the horizontal offset (0803B758, running acquisition only)."""
    cols_per_sample = f32(interp) if interp > 1 else f32(1.0 / zip_)  # 20001BF4
    if not cols_per_sample > f32(1.1):
        return 0
    sb = 8.0 / (1000.0 / f32(rate))
    n = int(cols_per_sample * sb)
    if rec.has_ls() and rec.is_20():  # *likely*, other models
        return int((0 - cmod(1000000 + hoff_cols - 1, n)) + cols_per_sample * sb)
    if hoff_cols < -150:
        fine = -(n - cmod(abs(hoff_cols + 150), n))
        return 0 if abs(fine) == n else fine
    fine = -(n - cmod(150 - hoff_cols, n))
    if fine == -n:
        fine = 0
    if sb > 1.0 and n in (20, 4):
        fine += int(cols_per_sample)
    return fine


def tdelay(rec, rate, zip_, interp, depth8k=True, hoff_cols=0):
    sb = int(8.0 / (1000.0 / f32(rate)))  # ADC samples per 8 ns FPGA clock
    row = SB_TABLE.index(sb) if sb in SB_TABLE else 4
    if zip_ < 2:
        idx = 22 + (INTERP_TABLE.index(interp) if interp in INTERP_TABLE else 16)
    else:
        idx = ZIP_TABLE.index(zip_) if zip_ in ZIP_TABLE else 22
    coarse, fine = tdelay_entry(rec, row, idx)
    if zip_ >= 2:
        fine = 0  # stock zeroes it in RAM (080391F2)
    start = s16(int(0 - f32(zip_) * 8)) if interp < 2 else 0
    c = s16(start + coarse)
    if depth8k:
        c = s16(c - 16)
    if rec.is_10():
        raise ValueError("model '10' adds +-1 steps (08039266-080394AA) that are not modelled")
    r24 = (fine_start(rec, rate, zip_, interp, hoff_cols) + fine) & 0xFFFF
    return {"22": c & 0xFFFF, "23": (c >> 16) & 0xFFFF, "22/23": c, "24": r24, "row": row, "idx": idx,
            "coarse": coarse, "fine": fine}


def timebase_args(tb):
    t = tb.replace(".0", "").replace("µ", "u").lower()
    if t in TIMEBASES:
        return TIMEBASES[t]
    for suffix, mul in (("ms", 1e-3), ("us", 1e-6), ("s", 1.0)):
        if t.endswith(suffix):
            secs = float(t[:-len(suffix)]) * mul
            break
    else:
        raise SystemExit("unknown timebase " + tb)
    if secs >= 100e-6:  # 100 us/div and slower (8K): 20 samples per column, rate below 125 MS/s (row 0)
        return (1.0, 20, 1)
    raise SystemExit("give --rate/--zip/--interp for " + tb)


# ---- trigger level 33-36 (08021278) ---------------------------------------------------------------------
def trig(level_v, vdiv_v, pos_counts=0, falling=False):
    """Upper/lower thresholds in ADC counts (25 per division, signed, same scale as the samples)."""
    lvl = int(f32(level_v / vdiv_v * 25)) + pos_counts
    lvl = max(-100, min(100, lvl))  # *likely*: stock clamps the level to the screen (+-4 div)
    upper, lower = (lvl + 12, lvl) if falling else (lvl, lvl - 12)
    return {"level": lvl, "upper": upper & 0xFFFF, "lower": lower & 0xFFFF}


# ---- this unit's checks ---------------------------------------------------------------------------------
CHECKS_GEN = [  # (amp mV, off mV, Hz, load, output on) -> 54, 5B, 56; S = swd-boot.log, E = emulation
    ("S boot", 1000, 0, 100e3, None, False, 0x0A8C, 0x29BE, 0x1B0B),
    ("E 2 V", 2000, 0, 1, None, True, 0x0A8C, 0x5390, 0x1B0B),
    ("E 0.1 V", 100, 0, 1, None, True, 0x2134, 0x1742, 0x1B0B),
    ("E +0.5 V", 100, 500, 1, None, True, 0x2134, 0x1742, 0x17B7),
    ("E -0.5 V (stored -490)", 100, -490, 1, None, True, 0x2134, 0x1742, 0x1E4E),
    ("E 1 V into 50", 1000, -240, 100e3, 50, False, 0x0A8C, 0x5390, 0x1B0B),
    ("E 12 MHz", 1000, -490, 12e6, None, True, 0x0A8C, 0x2B73, 0x1E4E),
    ("E 27.5 MHz", 1000, -490, 27.5e6, None, True, 0x0A8C, 0x318C, 0x1E4E),
    ("E 40 MHz", 1000, -490, 40e6, None, True, 0x0A8C, 0x32F7, 0x1E4E),
    ("E 0.4 V 3 MHz", 400, -490, 3e6, None, True, 0x2134, 0x5D4D, 0x1E4E),
    ("E 5 V 3 MHz", 5000, -490, 3e6, None, True, 0x0A8C, 0xD1C8, 0x1E4E),
    ("E 6 V", 6000, -490, 3e6, None, True, 0xFFFF, 0xFFFF, 0x1E4E),
    ("E 10 mV", 10, -490, 3e6, None, True, 0x2134, 0x04B0, 0x1E4E),
    ("E 501 mV", 501, -490, 3e6, None, True, 0x0A8C, 0x14F3, 0x1E4E),
    ("E off +2.5 V", 501, 2500, 3e6, None, True, 0x0A8C, 0x14F3, 0x0A68),
    ("E off -3 V", 501, -3000, 3e6, None, True, 0x0A8C, 0x14F3, 0x2F01),
]
CHECKS_TD = [  # (name, rate, zip, interp, 8K, hoff columns) -> 22/23 (signed), 24
    ("E 5ns", 250, 1, 20, True, 0, -66, 0xFFFA), ("E 10ns", 250, 1, 10, True, 0, -55, 0x0005),
    ("E 20ns", 250, 1, 5, True, 0, -76, 0), ("E 50ns", 250, 1, 2, True, 0, -137, 0),
    ("E 100ns", 250, 1, 1, True, 0, -46, 0), ("E 200ns", 250, 2, 1, True, 0, -49, 0),
    ("E 500ns", 250, 5, 1, True, 0, -64, 0), ("E 1us", 250, 10, 1, True, 0, -93, 0),
    ("E 2us", 250, 20, 1, True, 0, -154, 0), ("S+E 5us", 125, 25, 1, True, 0, -177, 0),
    ("E 10us", 62.5, 25, 1, True, 0, -177, 0), ("S+E 20us", 25, 20, 1, True, 0, -147, 0),
    ("E 50us", 10, 25, 1, True, 0, -177, 0), ("S+E 1ms", 0.5, 20, 1, True, 0, -147, 0),
    ("E 1ms 4K", 0.25, 10, 1, False, 0, -71, 0),
    ("E 5ns hoff +1 div", 250, 1, 20, True, 25, -66, 0xFFE1), ("E 5ns hoff +0.4", 250, 1, 20, True, 10, -66, 0xFFF0),
    ("E 5ns hoff -0.4", 250, 1, 20, True, -10, -66, 0x0004), ("E 5ns hoff -7", 250, 1, 20, True, -175, -66, 0xFFF5),
    ("E 10ns hoff -87", 250, 1, 10, True, -87, -55, 0x000C), ("E 10ns hoff +5", 250, 1, 10, True, 5, -55, 0),
]
CHECKS_TRIG = [  # (name, level V, V/div, position counts, falling) -> upper, lower
    ("S+E 480 mV 1 V/div", 0.48, 1.0, 0, False, 0x000C, 0x0000), ("E 0 V", 0.0, 1.0, 0, False, 0x0000, 0xFFF4),
    ("E 1 V", 1.0, 1.0, 0, False, 0x0019, 0x000D), ("E -0.99 V", -0.99, 1.0, 0, False, 0xFFE8, 0xFFDC),
    ("E falling 480 mV", 0.48, 1.0, 0, True, 0x0018, 0x000C), ("E 250 mV", 0.25, 1.0, 0, False, 0x0006, 0xFFFA),
    ("E 270 mV", 0.27, 1.0, 0, False, 0x0006, 0xFFFA), ("E pos +1 div", 0.48, 1.0, 25, False, 0x0025, 0x0019),
    ("E 500 mV/div", 0.48, 0.5, 25, False, 0x0031, 0x0025), ("E 2 V/div", 0.48, 2.0, 25, False, 0x001F, 0x0013),
    ("E 20 V clamped", 20.0, 2.0, 0, False, 0x0064, 0x0058),
]


def check(rec):
    bad = 0
    for name, amp, off, hz, load, on, e54, e5b, e56 in CHECKS_GEN:
        g = gen(rec, amp, off, hz, load, on)
        ok = (g["54"], g["5B"], g["56"]) == (e54, e5b, e56)
        bad += not ok
        print("%-4s gen  %-24s 54=%04X 5B=%04X 56=%04X%s" % ("ok" if ok else "FAIL", name, g["54"], g["5B"],
                                                             g["56"], "" if ok else "  want %04X %04X %04X" %
                                                             (e54, e5b, e56)))
    for name, rate, z, it, d8, hoff, e22, e24 in CHECKS_TD:
        t = tdelay(rec, rate, z, it, d8, hoff)
        ok = (t["22/23"], t["24"]) == (e22, e24)
        bad += not ok
        print("%-4s tdel %-24s 22/23=%d 24=%04X%s" % ("ok" if ok else "FAIL", name, t["22/23"], t["24"],
                                                      "" if ok else "  want %d %04X" % (e22, e24)))
    for name, lv, vd, pos, fall, eu, el in CHECKS_TRIG:
        t = trig(lv, vd, pos, fall)
        ok = (t["upper"], t["lower"]) == (eu, el)
        bad += not ok
        print("%-4s trig %-24s upper=%04X lower=%04X%s" % ("ok" if ok else "FAIL", name, t["upper"], t["lower"],
                                                           "" if ok else "  want %04X %04X" % (eu, el)))
    print("%d cases, %d failed (expected values are this unit's: swd-boot.log, emulation)" %
          (len(CHECKS_GEN) + len(CHECKS_TD) + len(CHECKS_TRIG), bad))
    return bad


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--record", help="raw 0x674-byte record file")
    p.add_argument("--table", help="1:/system/table.bin (record at 0x1C0)")
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("record")
    g = sub.add_parser("gen")
    g.add_argument("vpp", type=float, help="amplitude, V peak-to-peak at the load")
    g.add_argument("offset", type=float, help="offset, V")
    g.add_argument("freq", type=float, help="Hz")
    g.add_argument("--load", type=float, help="load in ohms (default High-Z)")
    g.add_argument("--off", action="store_true", help="output off (56 gets the 0 V code)")
    t = sub.add_parser("tdelay")
    t.add_argument("timebase", nargs="?", help="e.g. 5ns, 2us, 1ms (8K, one channel, as emulated)")
    t.add_argument("--rate", type=float, help="sample rate, MS/s")
    t.add_argument("--zip", type=int, help="samples per column (reg 1E)")
    t.add_argument("--interp", type=int, help="interpolation factor (reg 25)")
    t.add_argument("--depth", default="8K", choices=["4K", "8K"])
    t.add_argument("--hoff", type=int, default=0, help="horizontal offset in columns (25 per div)")
    tr = sub.add_parser("trig")
    tr.add_argument("level", type=float, help="V")
    tr.add_argument("vdiv", type=float, help="V/div at the BNC")
    tr.add_argument("--pos", type=int, default=0, help="channel position in counts (reg 37/38)")
    tr.add_argument("--fall", action="store_true")
    sub.add_parser("check")
    a = p.parse_args()
    rec = load_record(a)
    if a.cmd == "record":
        print("model %r, flatness flag +0x7E = %d, ranges +0x46A = %d" % (rec.model, rec.raw[0x7E], rec.H(0x46A)))
        print("54 per range: " + " ".join("%04X" % rec.H(0x46C + 2 * k) for k in range(rec.H(0x46A) + 1)))
        print("amplitude points (mV, DAC): " + " ".join("(%d, %d)" % (rec.H(0x476 + 4 * k), rec.H(0x478 + 4 * k))
                                                       for k in range(2 * rec.H(0x46A))))
        print("flatness 1/5/10/15/20/25/30 MHz: " + " ".join(str(rec.h(o)) for o in
                                                            (0x1EE, 0x1F0, 0x1F2, 0x1F4, 0x1F6, 0x1F8, 0x1EC)))
        print("offset points (mV, DAC): (%d, %d) (%d, %d)" % tuple(rec.i(0x4A0 + 4 * k) for k in range(4)))
    elif a.cmd == "gen":
        r = gen(rec, int(f32(a.vpp * 1000)), int(f32(a.offset * 1000)), a.freq, a.load, not a.off)
        print("54=%04X 5B=%04X 56=%04X  (range %d, %d mV pp open-circuit, offset %d mV)" % (
            r["54"], r["5B"], r["56"], r["range"], r["amp_mV"], r["off_mV"]))
    elif a.cmd == "tdelay":
        if a.rate is not None:
            rate, z, it = a.rate, a.zip or 1, a.interp or 1
        else:
            rate, z, it = timebase_args(a.timebase)
        r = tdelay(rec, rate, z, it, a.depth == "8K", a.hoff)
        print("22/23=%d (%04X %04X) 24=%04X  (row %d, entry %d: coarse %d, fine %d)" % (
            r["22/23"], r["22"], r["23"], r["24"], r["row"], r["idx"], r["coarse"], r["fine"]))
    elif a.cmd == "trig":
        r = trig(a.level, a.vdiv, a.pos, a.fall)
        print("upper=%04X lower=%04X  (level %d counts)" % (r["upper"], r["lower"], r["level"]))
    elif a.cmd == "check":
        sys.exit(1 if check(rec) else 0)


if __name__ == "__main__":
    main()
