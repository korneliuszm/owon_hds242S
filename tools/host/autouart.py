"""Offline UART reference analysis. Run with a .npz file or --capture CH."""
import argparse
import json
from itertools import product

import numpy as np

COMMON = (300, 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200,
          230400, 460800, 921600, 1000000, 2000000)
EXTRA = (10400, 31250, 74880, 100000, 250000, 420000, 1500000)
QUICK = ("8N1", "8E1", "8O1", "7E1", "8N2")


def capture(scope, ch, path):
    meta = {key: scope.query(f"CHAN{ch}:{cmd}?") for key, cmd in
            (("probe", "PROB"), ("scale", "SCAL"), ("offset", "OFFS"), ("coupling", "COUP"))}
    pre, data = scope.record(ch)
    np.savez(path, data=data, channel=ch, **meta, **pre)


def trial(level, spb, fmt):
    bits, parity, stops = int(fmt[0]), fmt[1], int(fmt[2])
    width = 1 + bits + (parity != "N") + stops
    starts = np.flatnonzero(level[:-1] & ~level[1:]) + 1
    end = full = valid = covered = 0
    data = []
    for start in starts:
        if start < end:
            continue
        if start + spb * width > len(level) + .5:
            break
        sample = level[(start + spb * (np.arange(width) + .5)).astype(int)]
        if sample[0]:
            continue
        value = sum(int(b) << i for i, b in enumerate(sample[1:bits+1]))
        data.append(value)
        full += 1
        good = parity == "N" or (value.bit_count() + int(sample[bits+1])) % 2 == (parity == "O")
        valid += int(good and all(sample[-stops:]))
        end = int(start + spb * (width - stops + .5))
        covered += np.count_nonzero(np.diff(level[start-1:int(start + spb * width)]))
    return full, valid, covered, bytes(data[:12]).hex(" ")


def analyze(volts, fs, deep=False):
    x = np.asarray(volts, dtype=float)
    if x.ndim != 1 or len(x) < 2 or not np.isfinite(x).all() or not 0 < fs <= 1e9:
        return {"error": "Invalid record"}
    low, high = np.quantile(x, [.0005, .9995])
    if high <= low:
        return {"error": "No activity"}
    level = x > (low + high) / 2
    edges = np.flatnonzero(np.diff(level))
    gaps = np.diff(edges)[:512]
    report = dict(low=float(low), high=float(high), histogram=np.histogram(x, 64)[0].tolist(),
                  gaps=gaps.tolist(), candidates=[])
    if len(gaps) < 4:
        return report
    seeds = [(fs / rate, rate) for rate in COMMON + (EXTRA if deep else ())]
    if deep:
        seeds.extend((d / k, None) for d in np.unique(gaps)[:32] for k in range(1, 11))
    rates = {}
    for period, nominal in seeds:
        if period < 15.5 or period * 21 > len(x):
            continue
        for _ in range(3):
            k = np.rint(gaps / period)
            residual = np.abs(gaps / period - k)
            keep = (k > 0) & (k <= 12) & (residual <= .24)
            if keep.sum() < 4:
                break
            period = np.dot(k[keep], gaps[keep]) / np.dot(k[keep], k[keep])
        else:
            fit = 1 - np.where(keep, residual * 3, 1)[k <= 12].mean()
            measured = round(fs / period)
            rate = nominal or measured
            if (fit >= .65 and period >= 15.5 and 50 <= rate <= 10000000
                    and abs(measured / rate - 1) <= .04):
                rates[rate] = max(rates.get(rate, (0, 0)), (float(fit), measured))
    formats = ["".join(f) for f in product("8765", "NOE", "12")] if deep else QUICK
    for rate, (fit, measured) in sorted(rates.items(), key=lambda item: -item[1][0])[:8]:
        for inv, fmt in product((False, True), formats):
            full, valid, covered, preview = trial(level ^ inv, fs / rate, fmt)
            cover = min(covered / len(edges), 1)
            if valid < 3 or valid < .75 * full or cover < .55:
                continue
            score = round((30*fit + 35*valid/full + 20*cover + 10*min(valid/24, 1))*100/95)
            if score >= 75:
                report["candidates"].append(dict(baud=rate, measured=measured, fmt=fmt, inv=inv,
                                                  valid=valid, full=full, score=score, preview=preview))
    report["candidates"].sort(key=lambda m: -m["score"])
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", help="record.npz")
    parser.add_argument("--capture", type=int, choices=(1, 2))
    parser.add_argument("--deep", action="store_true")
    args = parser.parse_args()
    if args.capture:
        from hds25s import HDS25S
        with HDS25S() as scope:
            capture(scope, args.capture, args.file)
    with np.load(args.file, allow_pickle=False) as rec:
        volts = (rec["data"].astype(float) - rec["yref"] - rec["yorg"]) * rec["yinc"]
        print(json.dumps(analyze(volts, float(1 / rec["xinc"]), args.deep), indent=2))
