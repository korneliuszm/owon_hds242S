#!/usr/bin/env python3
"""Reads the images test_vfat writes as a FAT16 volume, independently of vfat.c: boot sector fields, the two FATs, the
root directory, every file's cluster chain and bytes, free clusters, no cluster used twice."""
import datetime
import struct
import sys
from pathlib import Path


def pattern(f, off):
    return (f * 131 + off * 7 + (off >> 8) * 13) & 0xFF


_tiles = {}


def expect(f, size):
    # pattern() repeats every 65536 bytes: one tile, repeated
    if f not in _tiles:
        _tiles[f] = bytes(pattern(f, o) for o in range(65536))
    t = _tiles[f]
    return (t * (size // 65536 + 1))[:size]


def fat16(fat, n):
    return fat[2 * n] | fat[2 * n + 1] << 8


def check(d, name):
    img = (d / f"{name}.img").read_bytes()
    man = (d / f"{name}.txt").read_text().split("\n")
    sectors = int(man[0].split()[1])
    files = {}
    for line in man[1:]:
        if line:
            _, idx, nm, size, when = line.split()
            files[nm] = (int(idx), int(size), int(when))
    assert len(img) == sectors * 512, "image length"
    b = img[:512]
    assert b[510:512] == b"\x55\xaa"
    bps, spc, rsv, nfats, rootent, tot16, media, spf = struct.unpack_from("<HBHBHHBH", b, 11)
    assert (bps, spc, rsv, nfats, rootent, tot16, media, spf) == (512, 16, 1, 2, 128, 0, 0xF8, 156), "BPB"
    assert struct.unpack_from("<I", b, 32)[0] == sectors, "32-bit sector count"
    assert b[54:62] == b"FAT16   " and b[38] == 0x29
    fat1 = img[512:512 + 156 * 512]
    fat2 = img[512 + 156 * 512:512 + 312 * 512]
    assert fat1 == fat2, "FATs differ"
    root = img[313 * 512:321 * 512]
    data0 = 321
    nclust = (sectors - data0) // spc
    assert 4085 <= nclust < 65525 and data0 + nclust * spc == sectors  # FAT16 by its cluster count, as a host decides
    assert fat16(fat1, 0) == 0xFFF8 and fat16(fat1, 1) == 0xFFFF
    cl = 512 * spc

    def cluster(c):
        return img[(data0 + (c - 2) * spc) * 512:(data0 + (c - 1) * spc) * 512]
    used = set()
    seen = {}
    label = False
    for i in range(0, len(root), 32):
        e = root[i:i + 32]
        if e[0] == 0:
            assert not any(root[i:]), "entries after the end"
            break
        nm = e[:8].decode().rstrip() + "." + e[8:11].decode().rstrip()
        attr = e[11]
        if attr == 8:
            assert e[:11] == b"FREEHDS    "
            label = True
            continue
        assert attr == 1, "read-only files"
        first, size = struct.unpack_from("<H", e, 26)[0], struct.unpack_from("<I", e, 28)[0]
        assert nm in files, f"unexpected entry {nm}"
        idx, want, when = files[nm]
        cdate, wtime, wdate = (struct.unpack_from("<H", e, o)[0] for o in (16, 22, 24))
        if when:  # local seconds: as UTC, the clock's own reading
            t = datetime.datetime.fromtimestamp(when, datetime.UTC)
            assert (wdate, wtime) == ((t.year - 1980) << 9 | t.month << 5 | t.day, t.hour << 11 | t.minute << 5 | t.second // 2), f"{nm}: date"
        else:
            assert (wdate, wtime) == ((2026 - 1980) << 9 | 11 << 5 | 30, 0), f"{nm}: fixed date"
        assert cdate == wdate
        assert size == want, f"{nm} size {size} != {want}"
        chain = []
        if size == 0:
            assert first == 0, "empty file has no cluster"
        else:
            c = first
            while True:
                assert 2 <= c < nclust + 2 and c not in used, f"{nm}: cluster {c}"
                used.add(c)
                chain.append(c)
                nxt = fat16(fat1, c)
                if nxt >= 0xFFF8:
                    break
                assert nxt == c + 1, f"{nm}: chain not contiguous"
                c = nxt
        assert len(chain) == (size + cl - 1) // cl, f"{nm}: chain length"
        whole = b"".join(cluster(c) for c in chain)
        assert whole[:size] == expect(idx, size), f"{nm}: content"
        assert whole[size:] == bytes(len(whole) - size), f"{nm}: slack not zero"
        seen[nm] = True
    assert label and set(seen) == set(files), f"directory {sorted(seen)} vs {sorted(files)}"
    blank = bytes(cl)
    for c in range(2, nclust + 2):
        if c not in used:
            assert fat16(fat1, c) == 0, f"cluster {c} should be free"
            assert cluster(c) == blank, f"free cluster {c} not zero"
    # the meter logs before the shots; each CSV right after its shot in the directory
    names = [root[i:i + 11] for i in range(32, len(root), 32) if root[i]]
    kinds = [n[:4] for n in names]
    assert kinds == sorted(kinds, key=lambda k: [b"INFO", b"SETT", b"LOG ", b"CAL ", b"METE"].index(k) if k in
                           (b"INFO", b"SETT", b"LOG ", b"CAL ", b"METE") else 9), "directory order"
    for k, n in enumerate(names):
        if n.startswith(b"WAV"):
            assert names[k - 1] == b"SHOT" + n[3:7] + b"PNG", f"{n} not after its shot"
    print(f"{name}: ok ({len(files)} files, {len(used)} clusters)")


def main():
    d = Path(sys.argv[1])
    for name in ("empty", "one", "mixed", "full", "rolled"):
        check(d, name)
        if name != "full":  # 330 MB each; full.img stays for fsck_msdos (docs/learnings.md)
            (d / f"{name}.img").unlink()
    print("test_vfat.py: all passed")


main()
