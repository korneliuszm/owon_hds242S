#!/usr/bin/env python3
"""The FPGA's gateware over USB (or BLE): its flash, loading it again, and the pin mapping. No probe.

    python tools/gateware.py status
    python tools/gateware.py keep              # once: stock's image also into the golden slot
    python tools/gateware.py test-golden       # once: empties the primary slot: does the FPGA fall back on golden?
    python tools/gateware.py restore           # stock's image back into the primary slot, from the golden one
    python tools/gateware.py prove             # once: stock's image written back over USB and checked
    python tools/gateware.py write IMAGE.bin   # an image of ours into the primary slot
    python tools/gateware.py reload [golden]   # the FPGA loads the primary (or golden) image now
    python tools/gateware.py map               # the pin mapping, with its gateware running (docs/gateware-pinmap.md)
    python tools/gateware.py read OUT.bin      # the whole flash, 2 MB
    python tools/gateware.py pack IMAGE.bin fpga.bin --build 8D942482   # no scope: for tools/oscupdate.py and the scope's
                                               # own installer (docs/gateware.md "Install from the scope")
    python tools/gateware.py check-crc         # no scope: is the backup's stock image the one the firmware knows?

Run with this repo's .venv. --backup names the FPGA flash dump that tools/re/backup.py made over SWD: the stock image is
known by it, and nothing is written without it. The steps marked once go in this order; write refuses anything but stock's
image until prove has succeeded for this dump, and any image that drives a ball it must not. Stock's gateware can't load another image by itself: after a first write, switch the scope off and on.
How it works and what is untested: docs/gateware.md "Gateware store".
"""
import argparse
import base64
import hashlib
import json
import re
import sys
import time
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path[:0] = [str(HERE / "host"), str(HERE / "re"), str(HERE / "re/fabric"), str(ROOT / "gateware/pinmap")]
import balls  # noqa: E402
import drivers  # noqa: E402
import fpgaio  # noqa: E402
import hds25s  # noqa: E402

PINMAP_SHA = "9ad32426e9606a266cc1cdcb74670e95ff27d1bd6af1b90b822a4379b9a81f0d"   # the mapping bitstream (docs/development.md)
SLOT, GOLDEN, SECTOR, HEAD, SIZE = 0xC0000, 0xD0000, 0x1000, 0x80, 0x200000  # src/fpgaflash.h, checked against INFO?
LINE, BLOCK = 160, 2048      # bytes in a PUT? line (256 characters) and a READ? block
START = bytes.fromhex("cc55aa33f000000600014c35")  # sync word and the EG4X20's IDCODE, after FF padding
JOB_S = 300.0                # the longest job: 192 sectors at 300 ms, and reading
TRIES = 8                    # lines in a row that got no further
BACK_S = 25.0                # after a reload: how long the scope may take to answer again
PEEK = 0x10000               # of a slot: enough to tell its image from another
PINMAP = ROOT / "out/pinmap/pinmap.bin"
ERR = hds25s.HDS25SError


class Refused(ERR):
    pass


def image_ok(img: bytes) -> str | None:
    if not img or len(img) > SLOT:
        return f"{len(img)} bytes: an image has 1 to {SLOT}"
    body = img.lstrip(b"\xff")
    if not body.startswith(START) or len(img) - len(body) > 0x100:
        return "not a flash image for the EG4X20 (TD's .bin starts with FF, then CC 55 AA 33 and the IDCODE)"
    return None


def balls_refused(img: bytes, path: Path) -> list[str]:
    """The balls an image could drive beside the bus's data and the groups open so far (tools/re/fabric/drivers.py
    OPENED), and the data balls it could drive outside a read. The mapping gateware drives what it has found."""
    mapping = hashlib.sha256(img).hexdigest() == PINMAP_SHA
    allowed = set(balls.TWO_WAY if mapping else drivers.trace.DATA)
    out = set() if mapping else drivers.signal_balls(drivers.OPENED)
    try:
        bits, _ = fpgaio.parse(img, None)
    except (ValueError, IndexError) as e:
        raise ERR(f"its balls can't be read: {e}") from None
    used = {b: r for b, r in fpgaio.decode(bits, fpgaio.load_db()).items() if r["direction"] != "unused"}
    if not used:
        raise ERR("no ball is used in it: not a design for this board, or it can't be read")
    bad = [f"{b} ({r['direction']})" for b, r in used.items()
           if r["direction"] != "in" and not (b in allowed and r["direction"] == "in/out")
           and not (b in out and r["direction"] == "out")]
    if bad or mapping:
        return bad
    if not drivers.MAP.exists():
        raise ERR(f"{drivers.MAP} is missing, so what the image can drive can't be proven (docs/development.md)")
    return drivers.faults(str(path), out=out)


def part_end(at: int, n: int) -> int:
    """An image of n bytes goes from 0x1000 up, from 0x80 up, and its start last and whole (src/fpgaflash.c)."""
    return min(n, HEAD if at < HEAD else SECTOR if at < SECTOR else n)


class Backup:
    """The dump over SWD: stock's slot and its CRC."""

    def __init__(self, path: Path):
        if not path.exists():
            raise ERR(f"{path}: no backup there. Make it with tools/re/backup.py, or name it with --backup")
        data = path.read_bytes()
        if len(data) != SIZE:
            raise ERR(f"{path}: {len(data)} bytes, the FPGA's flash has {SIZE}")
        self.slot = data[:SLOT]
        why = image_ok(self.slot)
        if why:
            raise ERR(f"{path}: {why}")
        self.crc = zlib.crc32(self.slot)
        self.spare = data[GOLDEN:GOLDEN + SLOT]
        self.proof = path.with_name("fpgaflash-restore-proven.json")

    def notes(self) -> dict:
        """What was done with this dump: emptied, restored, proven."""
        try:
            d = json.loads(self.proof.read_text())
            return d if d["crc32"] == f"{self.crc:08X}" else {}
        except (OSError, ValueError, KeyError, TypeError):
            return {}

    def note(self, what: str):
        d = self.notes() | {"crc32": f"{self.crc:08X}", what: time.strftime("%Y-%m-%d %H:%M:%S")}
        self.proof.write_text(json.dumps(d) + "\n")

    def proven(self) -> bool:
        return "proven" in self.notes()


class Gateware:
    def __init__(self, scope, say=print):
        self.s, self.say = scope, say
        try:
            f = scope.query(":SYST:GATE:INFO?").split(",")
        except ERR as e:
            raise ERR(f"{e}: is this FreeHDS's main image, with :SYSTem:GATEware?") from None
        if len(f) != 6 or not all(x.strip().isdecimal() for x in f[2:]) or \
                [int(x) for x in f[2:5]] != [0, GOLDEN, SLOT] or int(f[5]) < LINE:
            raise ERR(f"another layout than this tool's: {f}")
        self.jedec, self.running = f[0], f[1]

    def clear_errors(self):
        for _ in range(20):
            if self.s.query(":SYST:ERR?").startswith("0"):
                break

    def accepted(self, cmd: str):
        e = self.s.query(":SYST:ERR?")
        if not e.strip():
            raise ERR(f"no answer to whether {cmd.split(' ')[0]} was accepted")
        if not e.startswith("0"):
            raise Refused(f"the scope refused {cmd.split(' ')[0]}: {e} (battery low without USB, a job running, the "
                      "flash still busy, or stock's gateware where ours is needed)")

    def order(self, cmd: str):
        self.clear_errors()
        self.s.write(cmd)
        self.accepted(cmd)

    def state(self) -> dict:
        for left in (2, 1, 0):  # asking changes nothing, so a lost reply costs only time
            try:
                f = self.s.query(":SYST:GATE:STAT?").split(",", 6)
                if len(f) == 7:
                    break
            except ERR:
                if not left:
                    raise
            self.s.link.drain()
        else:
            raise ERR(f"not a state: {f}")
        return dict(state=f[0], job=f[1], done=int(f[2]), total=int(f[3]), crc=int(f[4], 16), next=int(f[5]), why=f[6])

    def wait(self, what: str, until: str = "done") -> dict:
        end, shown = time.monotonic() + JOB_S, -1
        while True:
            st = self.state()
            if st["state"] == until:
                return st
            if st["state"] != "busy":
                raise ERR(f"{what}: {st['state']}, {st['why']}")
            part = 100 * st["done"] // max(st["total"], 1) // 10 * 10
            if part > shown:
                self.say(f"  {what}: {part} %")
                shown = part
            if time.monotonic() > end:
                raise ERR(f"{what}: still running after {JOB_S:.0f} s")
            time.sleep(0.1)

    def crc(self, addr: int, n: int) -> int:
        self.order(f":SYST:GATE:CRC {addr},{n}")
        return self.wait(f"reading {n // 1024} KB at {addr:#x}")["crc"]

    def read(self, addr: int, n: int) -> bytes:
        out = b""
        while len(out) < n:
            k = min(BLOCK, n - len(out))
            part = self.s.query_ieee(f":SYST:GATE:READ? {addr + len(out)},{k}")
            if len(part) != k:
                raise ERR(f"{len(part)} of {k} bytes at {addr + len(out):#x}")
            out += part
        if zlib.crc32(out) != self.crc(addr, n):
            raise ERR("what arrived has another CRC than the flash")
        return out

    def slots(self, stock_crc: int) -> tuple[bool, bool]:
        """Whether each slot holds stock's image: primary, golden."""
        return self.crc(0, SLOT) == stock_crc, self.crc(GOLDEN, SLOT) == stock_crc

    def keep(self, b: Backup):
        self.order(f":SYST:GATE:KEEP {b.crc:08X}")
        self.wait("copying stock's image to the golden slot")

    def restore(self, b: Backup):
        self.order(f":SYST:GATE:REST {b.crc:08X}")
        self.wait("copying the golden image back")

    def begin(self, img: bytes, b: Backup):
        self.order(f":SYST:GATE:BEG {len(img)},{zlib.crc32(img):08X},{b.crc:08X}")
        self.wait("checking golden, erasing the primary slot", "receiving")

    def write(self, img: bytes, b: Backup):
        self.begin(img, b)
        at, sent, stuck, shown = self.state()["next"], 0, 0, -1
        while sent < len(img):
            end = part_end(at, len(img))
            part = img[at:min(at + LINE, end)]
            after = (len(img) if sent + len(part) == len(img) else at + len(part) if at + len(part) < end
                     else HEAD if at >= SECTOR else 0)
            b64 = base64.b64encode(part).decode().rstrip("=")
            try:
                got = int(self.s.query(f":SYST:GATE:PUT? {at},{b64},{zlib.crc32(part):08X}"))
            except (ERR, ValueError):  # a lost or late reply: ask where it stands
                time.sleep(0.2)
                self.s.link.drain()
                st = self.state()
                if st["state"] != "receiving":
                    raise ERR(f"writing: {st['state']}, {st['why']}") from None
                got = st["next"]
            if got == after:
                at, sent, stuck = after, sent + len(part), 0
            elif got == at and stuck < TRIES:
                stuck += 1
            else:
                raise ERR(f"writing stopped at {at:#x}: the scope wants {got:#x}")
            if 100 * sent // len(img) // 10 > shown:
                shown = 100 * sent // len(img) // 10
                self.say(f"  writing: {shown * 10} %")
        self.order(":SYST:GATE:END")
        self.wait("checking what was written")

    def reload(self, which: str) -> tuple[float, str]:
        """Sends it and closes the link: when it was sent, and what the link said as the scope left. A scope that takes
        the command leaves at once, before it answers ERR? (src/main.c), so only a refusal gets an answer; that it
        did start over is checked afterwards (back())."""
        cmd, gone = f":SYST:GATE:REL {which}", ""
        self.clear_errors()
        sent = time.monotonic()
        self.s.write(cmd)  # an error here is a real one: the command did not arrive
        try:
            self.accepted(cmd)
        except Refused:
            raise
        except (ERR, OSError) as e:
            gone = str(e)
        hang_up(self.s)
        return sent, gone

    def uptime(self) -> float:
        """Seconds since the main image started (struct status in src/main.c: millis at +8)."""
        data = self.s.query_ieee(":DEB:STAT?")
        if len(data) < 12:
            raise ERR(f"a status block of {len(data)} bytes")
        return int.from_bytes(data[8:12], "little") / 1000

    def expected(self) -> str:
        """What runs when the primary image does, judged by its start: golden is always stock's."""
        if self.crc(0, PEEK) == self.crc(GOLDEN, PEEK):
            return "stock"
        if PINMAP.exists():
            img = PINMAP.read_bytes()[:PEEK]
            if img and self.crc(0, len(img)) == zlib.crc32(img):
                return "none"
        return "freehds"


def hang_up(scope):
    """Closes a link whose other end may be gone."""
    try:
        scope.close()
    except (ERR, OSError):
        pass


def back(connect, sent: float, gone: str = "", say=print, seconds: float = BACK_S) -> Gateware:
    """The scope once it answers again after a reload sent at `sent`: started over, so up for less time than that."""
    time.sleep(1.0)
    while True:
        s = None
        try:
            s = connect()
            g = Gateware(s, say)
            if g.uptime() < time.monotonic() - sent:
                return g
            raise ERR("it answers, but did not start over")
        except (ERR, OSError) as e:
            if s is not None:
                hang_up(s)
            if time.monotonic() - sent > seconds:
                raise ERR(f"reload sent, but the scope is not back after {seconds:.0f} s: {e}"
                          + (f" (as it left: {gone})" if gone else "")) from None
        time.sleep(0.5)


def check_crc(path: Path, say=print) -> int:
    """Is the backup's stock image the one the firmware knows (GWI_STOCK_CRC)? Reads the file, says match or no match."""
    known = re.search(r"#define GWI_STOCK_CRC 0x([0-9A-F]{8})U", (ROOT / "src/gwinstall.h").read_text())
    same = int(known[1], 16) == Backup(path).crc
    say("match" if same else "no match")
    return 0 if same else 1


def pack(a, say=print) -> int:
    """An image as the scope stores it (src/gwstore.h), after the same proof of what it can drive as write asks for."""
    img = Path(a.file).read_bytes()
    why = image_ok(img)
    if why:
        raise ERR(f"{a.file}: {why}")
    pad = len(img) - len(img.lstrip(b"\xff"))
    if pad + len(START) > HEAD:  # the start is programmed last, whole, from the first HEAD bytes (release review)
        raise ERR(f"{a.file}: its start lies past the first {HEAD:#x} bytes ({pad} bytes of FF before it)")
    if hashlib.sha256(img).hexdigest() == PINMAP_SHA:
        raise ERR("the mapping gateware is for the bench: write it")
    bad = balls_refused(img, Path(a.file))
    if bad:
        raise ERR(f"{a.file}: it can drive balls that nothing of ours may drive: {', '.join(bad)}")
    for rec in (Path(a.file).with_suffix(".json"), Path(a.file).with_name("summary.json")):  # gw_build.py's, a copy or its own
        if rec.exists():
            built = json.loads(rec.read_text())["build"]
            if int(built, 16) != int(a.build, 16):
                raise ERR(f"{a.file}: {rec.name} says BUILD {built}, not {a.build.upper()}: the scope would wait for an ID that never comes")
            break
    words = (int.from_bytes(b"OSGW", "little"), 1, len(img), zlib.crc32(img), int(a.build, 16), a.map_version)
    head = b"".join(w.to_bytes(4, "little") for w in words).ljust(60, b"\0")
    data = head + zlib.crc32(head).to_bytes(4, "little") + img
    Path(a.out).write_bytes(data)
    say(f"{a.out}: BUILD {a.build.upper()}, {len(data)} bytes, SHA-256 {hashlib.sha256(data).hexdigest()}")
    return 0


def command(a, connect, say=print) -> int:
    g = Gateware(connect(), say)
    if a.cmd == "read":
        Path(a.file).write_bytes(g.read(0, SIZE))
        say(f"{a.file}: {SIZE} bytes, SHA-256 {hashlib.sha256(Path(a.file).read_bytes()).hexdigest()}")
        return 0
    if a.cmd == "map":
        if g.running != "none":
            raise ERR(f"refused: {g.running}'s gateware runs, not the mapping one, and would take the codes for writes")
        data = g.s.query_ieee(":SYST:GATE:MAP?", 15000)
        out = Path(a.file or ROOT / "out/pinmap/result.bin")
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(data)
        import decode
        return int(decode.decode(data, out.with_suffix(".csv")))
    if a.cmd == "reload":
        golden = a.file == "golden"
        sent, gone = g.reload("GOLD" if golden else "PRIM")
        g = back(connect, sent, gone, say)
        try:
            say(f"the scope is back after {time.monotonic() - sent:.0f} s; gateware running: {g.running}")
            want = "stock" if golden else g.expected()
        finally:
            hang_up(g.s)
        if g.running != want:
            raise ERR(f"{g.running} runs, but the {a.file or 'primary'} slot holds "
                      + {"stock": "stock's image", "none": "the mapping gateware", "freehds": "another image than stock's"}[want]
                      + (": the FPGA fell back on golden" if g.running == "stock" else ""))
        return 0
    b = None
    try:
        b = Backup(Path(a.backup))
    except ERR as e:
        if a.cmd != "status":
            raise
        say(str(e))
    if a.cmd == "status":
        say(f"flash {g.jedec}, gateware running: {g.running} (none: nothing known answers, as with the mapping gateware)")
        if b:
            for name, stock in zip(("primary", "golden"), g.slots(b.crc)):
                say(f"{name} slot: {'stock image, as in the backup' if stock else 'not the stock image'}")
            say("writing stock back: " + ("proven" if b.proven() else "not proven yet (prove)"))
        return 0
    if a.cmd == "keep":
        if b.spare.strip(b"\xff") and b.spare != b.slot:
            raise ERR("the backup has something else where the golden slot goes: look at it first")
        g.keep(b)
        say("the golden slot holds stock's image")
    elif a.cmd == "prove":
        if not g.slots(b.crc)[1]:
            raise ERR("the golden slot is not stock's image: keep first")
        if "restored" not in b.notes():
            raise ERR("test-golden and restore first: they show that a write cut short can be put right")
        g.write(b.slot, b)
        if g.read(0, SLOT) != b.slot:
            raise ERR("the primary slot differs from the backup")
        b.note("proven")
        say("stock's image written back and read back whole. Switch the scope off and on: it must work as before")
    elif a.cmd == "test-golden":
        if g.slots(b.crc) != (True, True):
            raise ERR("both slots must hold stock's image: keep first, or restore")
        b.note("emptied")
        g.begin(b.slot, b)
        say("the primary slot is empty. Switch the scope off and on, then run status: 'stock' means the fallback works, "
            "'none' that it doesn't. Either way run restore afterwards")
    elif a.cmd == "write":
        img = Path(a.file).read_bytes()
        why = image_ok(img)
        if why:
            raise ERR(f"{a.file}: {why}")
        if not b.proven() and img != b.slot[:len(img)]:
            raise ERR("writing stock's image back is not proven for this backup yet: run prove first (AGENTS.md)")
        if img != b.slot[:len(img)]:
            bad = balls_refused(img, Path(a.file))
            if Path(a.file).read_bytes() != img:    # the proof reads the file again
                raise ERR(f"{a.file} changed while it was checked")
            if bad:
                raise ERR(f"{a.file}: it can drive balls that nothing of ours may drive: {', '.join(bad)}")
        g.write(img, b)
        say("written and checked. " + ("Switch the scope off and on to load it: stock's gateware can't by itself" if g.running == "stock"
                                       else "Load it with reload"))
    elif a.cmd == "restore":
        g.restore(b)
        if "emptied" in b.notes():
            b.note("restored")
        say("stock's image is back in the primary slot. Load it with reload, or switch the scope off and on")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices="status keep prove test-golden write reload map restore read pack check-crc".split())
    ap.add_argument("file", nargs="?", help="write: the image; read, map: where to put it; reload: golden; pack: the image")
    ap.add_argument("out", nargs="?", help="pack: the file to make")
    ap.add_argument("--build", help="pack: the image's build ID, 8 hex digits (tools/gw_build.py; docs/development.md)")
    ap.add_argument("--map-version", type=int, default=1, help="pack: its VERSION register (default 1)")
    ap.add_argument("--backup", help="the FPGA flash's dump (default: the only out/backup/*/fpgaflash.bin, else out/firmware/'s)")
    ap.add_argument("--ble", nargs="?", const="HDS25S", help="over the BLE bridge (its name)")
    a = ap.parse_args(argv)
    if a.cmd == "pack":
        if not a.file or not a.out or not a.build or len(a.build) != 8 or a.build.strip("0123456789abcdefABCDEF"):
            ap.error("pack needs the image, the file to make and --build with 8 hex digits")
        try:
            return pack(a)
        except (ERR, OSError) as e:
            print(f"FAIL: {e}", file=sys.stderr)
            return 1
    made = sorted(ROOT.glob("out/backup/*/fpgaflash.bin"))
    if not a.backup and len(made) > 1:
        ap.error("several backups: name this scope's with --backup\n  " + "\n  ".join(map(str, made)))
    a.backup = a.backup or (made[0] if made else ROOT / "out/firmware/fpgaflash.bin")
    if a.cmd == "check-crc":
        try:
            return check_crc(Path(a.backup))
        except (ERR, OSError) as e:
            print(f"FAIL: {e}", file=sys.stderr)
            return 1
    if a.cmd in ("write", "read") and not a.file:
        ap.error(f"{a.cmd} needs a file")
    if a.cmd == "reload" and a.file not in (None, "golden", "primary"):
        ap.error("reload takes golden or primary")
    try:
        return command(a, lambda: hds25s.HDS25S(ble=a.ble) if a.ble else hds25s.HDS25S())
    except (ERR, OSError) as e:
        print(f"FAIL: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
