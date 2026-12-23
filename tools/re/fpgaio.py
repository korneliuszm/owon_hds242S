#!/usr/bin/env python3
"""Decode the I/O settings of every ball from an Anlogic EG4X20BG256 bitstream (offline; touches no hardware).

    python3 tools/re/fpgaio.py design.bit                       # TD's .bit or .bin, or a flash dump
    python3 tools/re/fpgaio.py image.bin --offset 0x20 --csv    # raw container: where its sync word CC 55 AA 33 is
    python3 tools/re/fpgaio.py pack.upp --upp-key-dump flash-a.bin   # Owon package, section 0 (untested)
    python3 tools/re/fpgaio.py --selftest

Prints one line per ball: direction, I/O standard, drive, slew, pull, PCI clamp, register use, and the bits it rests on.
Positions and patterns come from fpgaio-db.json, measured by fpgaiodb.py on our own TD designs. Settings that give
the same bits are all listed ("LVCMOS33/LVTTL33"); a pattern never seen in a TD design is shown as "?", not guessed.
Two columns rest on the routing beside the pad and are hints: "fabric" data can still be a constant (0 and 1 are sure),
and "likely read back" / "not seen" was wrong on about one in seven balls that have an output enable.
"""
import argparse
import csv
import json
import os
import sys

SYNC = bytes.fromhex("cc55aa33")
DB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fpgaio-db.json")
IDCODE = 0x00014C35
FRAMES, FRAME_BYTES = 1259, 488
UPP_SYNC = 0xE8  # section 0 at 0xC8, its sync word 0x20 further (docs/install-recovery.md "Obfuscation")
KEY_AT = 0x7B80  # the package key's offset in a dump of the MCU flash, same section


def _crc_table():
    t = []
    for i in range(256):
        c = i << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x8005 if c & 0x8000 else c << 1) & 0xFFFF
        t.append(c)
    return t


CRC = _crc_table()


def crc16(data, c=0):
    """CRC-16/BUYPASS, continued from c."""
    for x in data:
        c = (c << 8 & 0xFF00) ^ CRC[c >> 8 ^ x]
    return c


def read_frames(data, p, count):
    """The frames of the block at p -> their data, the position after them. Every CRC is checked."""
    if p + 4 + count * (FRAME_BYTES + 6) > len(data):
        raise ValueError("file ends inside the configuration frames")
    crc = crc16(data[p:p + 4])  # the first frame's CRC also covers the block's own header
    p += 4
    out = []
    for f in range(count):  # each frame: data, CRC, 4 zero bytes
        fr = data[p:p + FRAME_BYTES]
        if crc16(fr, 0 if f else crc) != int.from_bytes(data[p + FRAME_BYTES:p + FRAME_BYTES + 2], "big"):
            raise ValueError("bad CRC in frame %d at 0x%X" % (f, p))
        out.append(fr)
        p += FRAME_BYTES + 6
    return out, p


def parse(data, offset=None):
    """Container at offset (default: the first sync word) -> set of (frame, bit) that are 1, header words by command.

    Owon's files load one or two frames at a time before the block with all of them; only that one is decoded; its header
    entry "early" counts the others, and those not repeated in it."""
    p = data.find(SYNC) if offset is None else offset
    if p < 0 or data[p:p + 4] != SYNC:
        raise ValueError("no sync word CC 55 AA 33" + ("" if offset is None else " at 0x%X" % offset))
    p += 4
    hdr, early = {}, []
    while True:  # command, flag 0, length, data, CRC; zeros may stand between
        while data[p:p + 1] == b"\0":
            p += 1
        n = int.from_bytes(data[p + 2:p + 4], "big")
        if data[p:p + 1] == b"\xEC":
            if hdr.get(0xC7) != bytes.fromhex("%04x%04x" % (FRAMES, FRAME_BYTES)) or not 0 < n <= FRAMES:
                raise ValueError("unexpected frame count or size")
            frames, p = read_frames(data, p, n)
            if n == FRAMES:
                break
            early += frames
            continue
        if n < 2 or p + 4 + n > len(data) or data[p + 1]:
            raise ValueError("unexpected block at 0x%X" % p)
        hdr[data[p]] = data[p + 4:p + 2 + n]
        p += 4 + n
    if int.from_bytes(hdr.get(0xF0, b""), "big") & 0x0FFFFFFF != IDCODE:
        raise ValueError("IDCODE %s is not an EG4X20BG256's" % hdr.get(0xF0, b"").hex())
    hdr["early"] = len(early), sum(x not in frames for x in early)
    bits = set()
    for f, fr in enumerate(frames):
        for i, x in enumerate(fr):
            if x:
                bits.update((f, i * 8 + k) for k in range(8) if x >> (7 - k) & 1)
    return bits, hdr


def unwrap_bit(data):
    """TD's .bit: text lines, an empty line, then blocks each preceded by its length in bits. Returns the blocks joined."""
    p = data.index(b"\n\n") + 2
    out = bytearray()
    while p + 2 <= len(data):
        n = (int.from_bytes(data[p:p + 2], "big") + 7) // 8
        out += data[p + 2:p + 2 + n]
        p += 2 + n
    return bytes(out)


def undo_upp(data, key):
    """Undo an Owon package's obfuscation: plain[n] = enc[n] + key[n mod 8], n the file offset. Untested."""
    if len(key) != 8:
        raise ValueError("the key is 8 bytes")
    return bytes((x + key[i & 7]) & 0xFF for i, x in enumerate(data))


def read_bits(path, offset=None, key=None):
    with open(path, "rb") as f:
        data = f.read()
    if key is not None:
        data, offset = undo_upp(data, key), UPP_SYNC if offset is None else offset
    elif offset is None and data.startswith(b"#"):
        data = unwrap_bit(data)
    return parse(data, offset)


def ball_order(b):
    """Sort key: row letter, then column."""
    return b[0], int(b[1:])


def load_db(path=DB):
    with open(path) as f:
        return json.load(f)


def pattern(bits, places):
    """One character per role: 1 all its bits are on, 0 none, x some of them."""
    out = ""
    for p in places:
        n = sum(tuple(b) in bits for b in p)
        out += "0" if not n else "1" if n == len(p) else "x"
    return out


def uniq(items):
    return list(dict.fromkeys(items))


def clamp_place(pads):
    """Index of the PCI clamp's bit in the pad group: what a PCI33 input has and an LVCMOS33 input lacks."""
    a, b = (next(p for p, seen in pads.items() if "I|" + s in seen) for s in ("PCI33", "LVCMOS33"))
    return next(i for i, (x, y) in enumerate(zip(a, b)) if x == "1" and y == "0")


def decode(bits, db):
    """Ball -> decoded settings. Lists hold every candidate; an empty list or "?" is a pattern the database lacks."""
    res = {}
    at = clamp_place(db["tables"]["pad"])
    for ball, e in db["balls"].items():
        pat = {g: pattern(bits, [e["bits"].get(n, ()) for n in ns]) for g, ns in db["groups"].items()}
        val = {g: list(db["tables"][g].get(p, {})) for g, p in pat.items()}
        # PCICLAMP = ON sets one more bit on any single-ended pad (TD, 2026-12-17); PCI33 always has it
        clamp = pat["pad"][at] == "1" and any(x == "1" for x in pat["pad"][:at])
        if clamp:
            val["pad"] += [p for p in db["tables"]["pad"].get(pat["pad"][:at] + "0" + pat["pad"][at + 1:], {})
                           if not p.startswith("D") and "PCI33" not in p]
        pads = [p.split("|") for p in val["pad"]]
        kinds = uniq(p[0] for p in pads)
        one = {g: v[0] if len(v) == 1 else "?" for g, v in val.items()}
        mux = {w: [b for b in m if tuple(b) in bits] for w, m in e["mux"].items() if w in ("data", "oe", "in")}
        r = dict(clamp=clamp, site=e["site"], bank=e["bank"], clock=e["clock"], pattern=pat,
                 direction="/".join(uniq({"U": "unused", "I": "in", "DI": "in", "DIN": "in", "O": "out", "DO": "out",
                                          "DON": "out", "IO": "in/out"}[k] for k in kinds)) or "?",
                 diff={"DI": "P", "DO": "P", "DIN": "N", "DON": "N"}.get(kinds[0], "") if kinds else "",
                 standard=uniq(p[1] for p in pads if len(p) > 1), drive=uniq(p[2] for p in pads if len(p) > 2),
                 slew=uniq(p[3] for p in pads if len(p) > 3), pull=one["pull"],
                 registers=["/".join(val[g]) or "?" for g in ("ireg", "oreg", "treg") if val[g] != ["NONE"]],
                 reg={g: val[g] for g in ("ireg", "oreg", "treg")},
                 delay=int(one["delay"]) if one["delay"] != "?" else "?", data="", enable="", reads=None)
        if r["direction"] in ("out", "in/out"):  # no routing bits at all reads as 1
            zero = mux["data"] == e["mux"].get("data0")
            r["data"] = "fabric" if mux["data"] and not zero else "0" if zero else "1"
        if r["direction"] == "in/out":
            r["enable"] = "fabric" if mux["oe"] and mux["oe"] != e["mux"].get("oe0") else "constant"
            r["reads"] = bool(mux["in"])
        own = sorted(tuple(b) for ps in e["bits"].values() for b in ps if tuple(b) in bits)
        r["bits"] = own + [tuple(b) for w in mux.values() for b in w]
        res[ball] = r
    return res


def bank_supplies(res, db):
    """bank -> (supplies that fit every used ball in it, balls used). An inference: TD allows one supply per bank."""
    out = {}
    for r in res.values():
        if r["standard"]:
            v = {db["supply"][s] for s in r["standard"]}
            have, n = out.get(r["bank"], (v, 0))
            out[r["bank"]] = have & v, n + 1
    return out


def rows(res, db, everything=False):
    """The table: one list of strings per ball, along the chip's edge within each bank."""
    out = []

    def place(item):
        s = item[1]["site"]
        return item[1]["bank"], s[:2], int(s[2:-1]), s[-1]

    for ball, r in sorted(res.items(), key=place):
        cfg = db["refused"].get(ball, [""])[0]
        if r["direction"] == "unused" and r["pull"] == "PULLUP" and not everything:
            continue
        note = [x for x in (r["diff"] and "pair " + r["diff"], r["clock"] and "clock pin", cfg and "config " + cfg,
                            r["delay"] and "delay %s" % r["delay"], r["clamp"] and "PCI clamp") if x]
        if r["direction"] == "in/out":
            note.append({"fabric": "enable wired", "constant": "enable constant"}[r["enable"]])
            note.append("likely read back" if r["reads"] else "read-back wiring not seen")
        out.append([ball, r["site"], str(r["bank"]), r["direction"], "/".join(r["standard"]), "/".join(r["drive"]),
                    "/".join(r["slew"]), r["pull"], "+".join(r["registers"]), r["data"], ", ".join(note),
                    " ".join("%d:%d" % b for b in r["bits"])])
    return out


HEAD = ["ball", "site", "bank", "direction", "standard", "drive", "slew", "pull", "registers", "data", "notes",
        "bits (frame:bit)"]


def selftest(db):
    """Container reading, then every stored pattern written onto a ball and decoded again. Needs no TD and no image."""
    img = bytearray(FRAMES * FRAME_BYTES)
    want = {}
    balls = list(db["balls"])
    turn = {g: 0 for g in db["tables"]}
    for ball in balls:  # walk the patterns of each group over the balls, skipping those a ball has no bits for
        e = db["balls"][ball]
        want[ball] = {}
        for g, names in db["groups"].items():
            pats = [p for p, seen in db["tables"][g].items() if "x" not in p
                    and not any(s.startswith("D") and "|" in s for s in seen)
                    and all(c == "0" or n in e["bits"] for c, n in zip(p, names))]  # a pair's two balls share bits
            p = pats[turn[g] % len(pats)]
            turn[g] += 1
            want[ball][g] = p
            for c, n in zip(p, names):
                for f, b in e["bits"].get(n, ()) if c == "1" else ():
                    img[f * FRAME_BYTES + b // 8] |= 0x80 >> b % 8
    head = bytes.fromhex("f00000060%07x0000c700000604eb01e80000" % IDCODE)
    raw, block = SYNC + head, bytes.fromhex("ecf004eb")
    for f in range(FRAMES):
        fr = bytes(img[f * FRAME_BYTES:(f + 1) * FRAME_BYTES])
        raw += (b"" if f else block) + fr + crc16(fr, 0 if f else crc16(block)).to_bytes(2, "big") + bytes(4)
    data = bytes(UPP_SYNC) + raw
    key = b"selftest"
    hidden = bytes((x - key[i & 7]) & 0xFF for i, x in enumerate(data))
    bits = parse(undo_upp(hidden, key), UPP_SYNC)[0]
    got = decode(bits, db)
    bad = [b for b in balls if got[b]["pattern"] != want[b]]
    if bad or bits != parse(data)[0]:
        print("selftest: FAILED on", *bad[:10])
        return 1
    broken = bytearray(data)
    broken[UPP_SYNC + 4 + len(head) + 4 + 5 * (FRAME_BYTES + 6) + 9] ^= 1
    try:
        parse(bytes(broken))
    except ValueError:
        n = ", ".join("%d %s patterns" % (len(t), g) for g, t in db["tables"].items())
        print("selftest: ok, %d balls, %s" % (len(balls), n))
        return 0
    print("selftest: FAILED, a damaged frame was accepted")
    return 1


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("image", nargs="?")
    p.add_argument("--offset", type=lambda x: int(x, 0), help="file offset of the sync word (default: the first one found)")
    p.add_argument("--upp-key", help="the package's 8-character key")
    p.add_argument("--upp-key-dump", metavar="BIN", help="MCU flash dump to take the key from")
    p.add_argument("--all", action="store_true", help="list unused balls too")
    p.add_argument("--csv", action="store_true", help="comma-separated, with the bits each line rests on")
    p.add_argument("--db", default=DB)
    p.add_argument("--selftest", action="store_true")
    a = p.parse_args()
    db = load_db(a.db)
    if a.selftest:
        sys.exit(selftest(db))
    if not a.image:
        p.error("give an image, or --selftest")
    key = a.upp_key.encode() if a.upp_key else None
    if a.upp_key_dump:
        with open(a.upp_key_dump, "rb") as f:
            key = f.read()[KEY_AT:KEY_AT + 8]
    try:
        bits, _ = read_bits(a.image, a.offset, key)
    except ValueError as e:
        sys.exit("%s: %s" % (a.image, e))
    res = decode(bits, db)
    table = rows(res, db, a.all)
    if a.csv:
        csv.writer(sys.stdout).writerows([HEAD] + table)
        return
    table = [HEAD[:-1]] + [r[:-1] for r in table]
    width = [max(len(r[i]) for r in table) for i in range(len(HEAD) - 1)]
    for r in table:
        print("  ".join(c.ljust(w) for c, w in zip(r, width)).rstrip())
    used = [r for r in res.values() if r["direction"] != "unused"]
    odd = [b for b, r in res.items() if "?" in (r["direction"], r["pull"], r["delay"], *r["registers"])]
    print("\n%d balls used, %d unused" % (len(used), len(res) - len(used)))
    if odd:
        print("patterns not in the database on", *odd)
    print("Inferred, one supply per bank (V x 10):", "; ".join(
        "bank %d: %s from %d balls" % (b, "/".join(map(str, sorted(v))) or "conflict", n)
        for b, (v, n) in sorted(bank_supplies(res, db).items())))


if __name__ == "__main__":
    main()
