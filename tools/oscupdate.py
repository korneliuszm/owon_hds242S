#!/usr/bin/env python3
"""Update FreeHDS's main image through its resident loader (no probe), over USB or BLE.

    python tools/oscupdate.py build/app.bin
    python tools/oscupdate.py --ble build/app.bin   # through the C3 bridge
    python tools/oscupdate.py [--ble] build/app.bin fpga.bin   # both, the firmware first
    python tools/oscupdate.py [--ble] fpga.bin      # the FPGA image alone, which the scope then installs by itself
    python tools/oscupdate.py [--ble] --fpga-stock  # stock's FPGA image back from the scope's own copy, and it stays
    python tools/oscupdate.py --status [--ble]      # which side answers (main image or loader) and the loader's state

Run with this repo's .venv (pyusb, bleak); the hds25s library is tools/host/.

The running main image is asked into the loader (:SYSTem:LOADer); the loader takes the image in order, writes it
page by page, checks the CRC over the flash and commits it last, then starts it. A cut-short update leaves no
commit, so the loader stays in charge (LED blinking) and this can simply be run again, over either link. Holding
F1 at power-on also keeps the scope in the loader. The first install is over SWD:
tools/re/mcuflash.py write-app build/install.bin. BLE needs loader 0.2 or later (the first loader listens on USB only).

An FPGA image (packed by tools/gateware.py pack) goes to the running main image, which keeps it in its data flash and
installs it by itself once that is safe (docs/gateware.md "By itself"). It is sent in windows of lines as below; cut short, the
scope holds no image and this is run again. A scope where Owon's image was chosen (Restore Stock) gets none without --anyway. --fpga-stock needs no screen: it is the way back if one of ours leaves it dark. Given with a firmware, both must be for the same FPGA register map, or nothing is sent.

The loader says where the main image goes with :LOADer:LAYout? (layout V3, loader V21 and later), and the image is
checked against it before anything is sent. One app.bin suits every board: a scope with a 512 KB MCU takes it whole at
0x0800D000 (as it takes older files, up to 0.24); on the newer HDS242S with 1 MB, whose loader says 0x0800D800, its
first 2 KB, the lead page, are left out, and a file without one is refused (docs/models.md). A loader of layout V2 (48 KB
slots, loaders up to V20) takes nothing from here: the unit needs the one-time move to V3 first, with the migration
image M3 built from tag layout-v2-migration (docs/install-recovery.md section 8). A loader that does not answer it is
of the first layout (tag layout-v1-migration): refused.

Over BLE the scope's UART has no flow control, and a flash erase stalls the MCU long enough to lose bytes, so
nothing is sent while the loader writes flash. Loader 0.3 takes a window of lines (default 4 KB of image) back to
back, as writes without response: :LOADer:PUT <offset>,<base64>,<crc32> has no reply, the window's last line is
:LOADer:PUT?, which writes the complete pages and answers with the bytes received in order. Every line carries
its CRC-32, so a damaged, lost or repeated line is simply sent again from that count. An older loader (no
:LOADer:WINdow?) gets one :LOADer:DATA? line (hex) at a time, each answered. --hex forces that.
"""
import argparse
import base64
import re
import sys
import time
import zlib
from dataclasses import dataclass
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "host"))  # the hds25s library
import hds25s  # noqa: E402

# Repeated from FreeHDS src/layout.h (its tools/check_layout.py compares them): the main image
# follows stage 0 and ends at loader slot A, below B and the commit page (layout V3)
STAGE0_BASE_512K, STAGE0_BASE_1M = 0x0800C800, 0x0800D000
STAGE0_SIZE = 0x800
COMMIT_PAGE = 0x0807C800
SLOT_SIZE = 0x8000
SLOT_B_BASE = COMMIT_PAGE - SLOT_SIZE
SLOT_A_BASE = SLOT_B_BASE - SLOT_SIZE
APP_BASE_512K, APP_BASE_1M = STAGE0_BASE_512K + STAGE0_SIZE, STAGE0_BASE_1M + STAGE0_SIZE
APP_MAX_512K, APP_MAX_1M = SLOT_A_BASE - APP_BASE_512K, SLOT_A_BASE - APP_BASE_1M
# app.bin's lead page and the tag in the image after it (src/lead.c)
LEAD_SIZE, LEAD_TAG_OFF, LEAD_TAG_MAGIC, LEAD_VERSION = 0x800, 0x10, 0x4F534C50, 1
APP_LINK_BASE, APP_TAG_OFF, APP_TAG_MAGIC = 0x0800D800, 0x100, 0x4F534154
STAGE0_TAG_OFF, STAGE0_TAG_MAGIC = 0x7F0, 0x4F535330
LAYOUT_NUMBER = 3  # the layout this tool sends to (:LOADer:LAYout?'s third field)
CHUNK = 112  # bytes per :LOADer:DATA line: header + 224 hex digits (+ CRC over BLE) within 256 characters
BLE_NAME = "HDS25S"
BLE_TRIES = 8  # attempts in a row without progress before giving up (BLE)
BLE_REPLY_MS = 3000  # a DATA? reply: one line out and back, plus a page erase (45 ms typ, 800 ms max)
WINDOW = 4096  # image bytes sent between acknowledgements; a multiple of FLASH_PAGE, at most the loader's
FLASH_PAGE = 2048
# The bridge stays awake 2 s after a write for the reply to start (bridge/main/main.c REPLY_TIMEOUT_MS); the loader answers
# PUT? after erasing and programming the window's pages, 800 ms each at worst: more than two pages can outlast that.
BRIDGE_AWAKE_MS = 2000
PAGE_WORST_MS = 800
WINDOW_MAX = max(1, BRIDGE_AWAKE_MS // PAGE_WORST_MS) * FLASH_PAGE
RUN_WAIT_S = 15.0 # after :LOADer:RUN: how long to wait for something other than the loader to answer
# After the last line of a window: the rest of its UART time (up to ~0.5 s), then one erase and program per
# page (45 ms typ, 800 ms max each: 1.7 s for 4 KB), then the reply.
BLE_ACK_MS = 8000


def connect(timeout_s: float = 10.0) -> hds25s.HDS25S:
    """The scope once it answers (it re-enumerates after each hand-off)."""
    end = time.time() + timeout_s
    while True:
        try:
            return hds25s.HDS25S()
        except (hds25s.HDS25SError, OSError):  # OSError: pyusb's, from a device caught leaving or just arriving
            if time.time() > end:
                raise
            time.sleep(0.3)


def idn_retry(s: hds25s.HDS25S, tries: int = 4) -> str:
    """*IDN? over BLE, where a hand-off may cost the first line (the USART restarts), and a cut-short
    run's last reply can arrive first (a byte count, an error with its text): only a name of ours is taken at
    once. Anything else with a comma is given back only if it stays."""
    idn = ""
    for i in range(tries):
        try:
            idn = s.idn()
            if idn_is_loader(idn) or hds25s.is_open_idn(idn) or ("," in idn and i == tries - 1):
                return idn
        except hds25s.HDS25SError:
            if i == tries - 1:
                raise
        time.sleep(0.5)
    raise hds25s.HDS25SError("no *IDN? reply (stale replies only)")


def idn_is_loader(idn: str) -> bool:
    return "loader" in idn


def is_loader(s: hds25s.HDS25S) -> bool:
    return idn_is_loader(s.idn())


def wait_running(get_idn, wait_s: float = RUN_WAIT_S, sleep=time.sleep, clock=time.monotonic) -> str:
    """The identity of what answers after :LOADer:RUN, once it is not the loader. get_idn() returns it or raises
    HDS25SError/OSError, TimeoutError included (the link is still coming back). The loader still answering at the end means RUN did not
    start the image: exit with that, nonzero."""
    end, last = clock() + wait_s, "no answer"
    while True:
        try:
            idn = get_idn()
            last = idn
            if not idn_is_loader(idn):
                return idn
        except (hds25s.HDS25SError, OSError) as e:
            last = f"no answer ({e})"
        if clock() >= end:
            raise SystemExit(f"the image did not start after :LOADer:RUN: {last}. The loader is still in charge: "
                             "check `oscupdate.py --status`, run the update again")
        sleep(0.5)


def effective_window(requested: int, loader_limit: int) -> int:
    """The window to send: whole flash pages, at most the loader's and WINDOW_MAX, at least one page."""
    return max(FLASH_PAGE, min(requested, loader_limit, WINDOW_MAX) // FLASH_PAGE * FLASH_PAGE)


def check(s: hds25s.HDS25S, what: str):
    err = s.query(":SYSTem:ERRor?")
    if not err.startswith("0"):
        status = s.query(":LOADer:STATus?") if is_loader(s) else ""
        raise SystemExit(f"{what}: {err} {status}")


def clear_errors(s: hds25s.HDS25S):
    for _ in range(16):  # errors left by an earlier, cut-short run
        if s.query(":SYSTem:ERRor?").startswith("0"):
            break


def only_freehds(idn: str):
    """Ends the tool on a scope that isn't FreeHDS's (stock, OpenOSC): it gets no command of ours. A loader is ours."""
    if not idn_is_loader(idn) and not hds25s.is_open_idn(idn):
        raise SystemExit(f"not a FreeHDS scope: {idn}. Nothing sent; the first install needs a probe (tools/re/mcuflash.py)")


def into_loader() -> hds25s.HDS25S:
    s = connect()
    idn = s.idn()
    if idn_is_loader(idn):
        return s
    try:
        only_freehds(idn)
    except SystemExit:
        s.close()
        raise
    print(f"main image: {idn}; into the loader")
    s.write(":SYSTem:LOADer")
    s.close()
    time.sleep(1.0)
    s = connect()
    if not is_loader(s):
        raise SystemExit(f"still the main image after :SYSTem:LOADer: {s.idn()}")
    return s


def into_loader_ble(s: hds25s.HDS25S) -> str:
    """The same over the bridge: the BLE link stays up, only the scope's side changes."""
    idn = idn_retry(s)
    if "loader" in idn:
        return idn
    only_freehds(idn)
    print(f"main image: {idn}; into the loader")
    s.write(":SYSTem:LOADer")  # no reply, as over USB
    time.sleep(1.0)
    idn = idn_retry(s)
    if "loader" not in idn:
        raise SystemExit(f"still the main image after :SYSTem:LOADer: {idn}. The installed loader likely "
                         "predates BLE updates: install the new one by SWD (FreeHDS "
                         "tools/re/mcuflash.py write-app install.bin)")
    return idn


@dataclass(frozen=True)
class Layout:
    """Where a loader puts the main image: its base, the most bytes, the layout number, and whether it writes nothing
    (a loader started for a rehearsal; the loaders still know that mode)."""
    number: int
    base: int
    max: int
    dry: bool = False


LAYOUT_512K = Layout(LAYOUT_NUMBER, APP_BASE_512K, APP_MAX_512K)
LAYOUT_1M = Layout(LAYOUT_NUMBER, APP_BASE_1M, APP_MAX_1M)  # the newer HDS242S (docs/models.md)
# The same board first installed by korneliuszm/owon_hds242S's own build (before it synced to FreeHDS): the image goes to
# the same place, its loader slots lie 12 KB higher, so it takes more (docs/v12-first-build.md). app.bin runs under it
LAYOUT_1M_FIRST = Layout(LAYOUT_NUMBER, APP_BASE_1M, 0x0806F800 - APP_BASE_1M)


def parse_layout(reply: str) -> Layout:
    """The reply of :LOADer:LAYout?: <base hex>,<max bytes>,<layout number>,<1 in a rehearsal>."""
    parts = reply.strip().split(",")
    return Layout(int(parts[2]), int(parts[0], 16), int(parts[1]), len(parts) > 3 and parts[3] == "1")


def loader_layout(s: hds25s.HDS25S, tries: int = 2) -> Layout:
    """The loader's layout. Asked twice (over BLE a late reply of another query can stand in for it); a loader that
    never answers is of the first layout (loaders up to V6), which is refused: nothing is sent to it."""
    for _ in range(tries):
        try:
            return parse_layout(s.query(":LOADer:LAYout?"))
        except (hds25s.HDS25SError, ValueError, IndexError):
            continue
    raise SystemExit("the loader does not answer :LOADer:LAYout?: a loader of the first layout (V6 or older), which "
                     "is no longer supported; install by SWD (FreeHDS tools/re/mcuflash.py write-app)")


def words(img: bytes, off: int, n: int) -> tuple[int, ...]:
    """N 32-bit words of IMG at OFF; FF past its end, as in erased flash."""
    part = img[off:off + 4 * n].ljust(4 * n, b"\xff")
    return tuple(int.from_bytes(part[i:i + 4], "little") for i in range(0, 4 * n, 4))


def vectors_ok(img: bytes, layout: Layout = LAYOUT_512K) -> bool:
    sp, reset = words(img, 0, 2)
    return 0x20000000 < sp <= 0x2000FFF0 and bool(reset & 1) and layout.base <= reset - 1 < layout.base + len(img)


def has_lead_page(img: bytes) -> bool:
    """IMG is an app.bin for both boards: our lead page, then an image with its own tag, both for APP_LINK_BASE."""
    return (words(img, LEAD_TAG_OFF, 3) == (LEAD_TAG_MAGIC, LEAD_VERSION, APP_LINK_BASE)
            and words(img, LEAD_SIZE + APP_TAG_OFF, 2) == (APP_TAG_MAGIC, APP_LINK_BASE))


def check_image(img: bytes, layout: Layout) -> str | None:
    """Why the file IMG does not go to a loader of LAYOUT (None if it does): a loader that writes nothing, its layout,
    a file for the other board, its size, the address it is linked at."""
    if layout.dry:
        return "the loader is in a rehearsal: it writes nothing; power-cycle"
    if layout.number == 2:
        return ("the loader serves layout V2 (48 KB loader slots): this unit needs the one-time move to layout V3 "
                "first with the migration image M3, built from tag layout-v2-migration and sent by that tag's "
                "tools/oscupdate.py --migrate (FreeHDS docs/install-recovery.md section 8)")
    if layout not in (LAYOUT_512K, LAYOUT_1M, LAYOUT_1M_FIRST):
        return (f"the loader serves layout V{layout.number} at {layout.base:#x} ({layout.max} bytes): this tool knows "
                f"V{LAYOUT_NUMBER} at {APP_BASE_512K:#x} ({APP_MAX_512K}) and at {APP_BASE_1M:#x} ({APP_MAX_1M}, the 1 MB "
                "board).")
    if words(img, STAGE0_TAG_OFF, 1)[0] == STAGE0_TAG_MAGIC:
        return "a stage 0 or an install image: those are written with a probe (tools/re/mcuflash.py). Take app.bin"
    if layout.base == APP_BASE_1M and not has_lead_page(img):
        return ("this scope is the newer HDS242S with a 1 MB MCU, and the file is not an app.bin for it: those up to "
                "0.24 are for the 512 KB boards alone")
    sent = to_send(img, layout)
    if not 8 <= len(sent) <= layout.max:
        return f"{len(sent)} bytes; the loader (layout V{layout.number}) takes 8 to {layout.max}"
    if not vectors_ok(sent, layout):
        return f"not a main image linked at {layout.base:#x} ({len(img)} bytes): an old build of the first layout?"
    magic, link = words(sent, APP_TAG_OFF, 2)
    if magic == APP_TAG_MAGIC and link != layout.base:
        return f"an app.bin without its first {LEAD_SIZE} bytes: take the whole file"
    return None


def to_send(img: bytes, layout: Layout) -> bytes:
    """What the loader gets of the file IMG: all of it, on the 1 MB board without the lead page."""
    return img[LEAD_SIZE:] if layout.base == APP_BASE_1M else img


FPGA_MAGIC, FPGA_FORMAT, FPGA_HEAD = b"OSGW", 1, 64   # src/gwstore.h: the header, then the image
FPGA_PUT = ":SYST:GATE:STOR:PUT"
FPGA_LINE = 160           # image bytes a line
FPGA_INSTALL_S = 600.0    # the scope's own install of an earlier image, waited for
FPGA_ERASE_S = 180.0      # 157 sectors, 800 ms each at worst, 45 ms typical


def fpga_package(data: bytes) -> tuple[bytes, int, int]:
    """(image, BUILD, VERSION) of a file made by gateware.py pack; SystemExit if it is damaged."""
    w = [int.from_bytes(data[i:i + 4], "little") for i in range(0, FPGA_HEAD, 4)]
    img = data[FPGA_HEAD:]
    if len(data) <= FPGA_HEAD or w[1] != FPGA_FORMAT or w[15] != zlib.crc32(data[:60]) or \
            w[2] != len(img) or w[3] != zlib.crc32(img):
        raise SystemExit("a damaged FPGA image file: download or pack it again")
    return img, w[4], w[5]


def firmware_map(app: bytes) -> int | None:
    """The FPGA register map a main image drives (src/gwinstall.h GWI_MAP_TEXT); None: it takes no FPGA image."""
    m = re.search(rb"FPGA-MAP:(\d+)\0", app)
    return int(m[1]) if m else None


def sort_files(paths: list[Path]) -> list[Path]:
    """The files in the order they are sent, the firmware first; SystemExit unless they belong together."""
    if len(paths) < 2:
        return paths
    data = [p.read_bytes() for p in paths]
    fpga = [d.startswith(FPGA_MAGIC) for d in data]
    if len(paths) > 2 or sum(fpga) != 1:
        raise SystemExit("give one firmware (app.bin), one FPGA image (fpga.bin), or one of each")
    app, image = data[fpga.index(False)], data[fpga.index(True)]
    drives, version = firmware_map(app), fpga_package(image)[2]
    if drives is None:
        raise SystemExit("this firmware takes no FPGA image: nothing sent")
    if drives != version:
        raise SystemExit(f"the firmware drives FPGA map {drives}, the FPGA image has map {version}: nothing sent. "
                         "Take both from the same release")
    return [paths[fpga.index(False)], paths[fpga.index(True)]]


def stock_chosen(s) -> str | None:
    """What AUTO? says while a lasting choice keeps our image off (docs/gateware.md); None: no such choice, or a firmware
    without the command."""
    try:
        on, _, text = s.query(":SYST:GATE:AUTO?").partition(",")
    except hds25s.HDS25SError:
        return None
    return text if on == "0" else None


def store_fpga(s, data: bytes, window: int = WINDOW, say=print, sleep=time.sleep, anyway: bool = False):
    """Sends a packed FPGA image to the main image S is connected to; not against a lasting choice of what is there
    (Restore Stock), which a new image would end, unless ANYWAY."""
    img, build, version = fpga_package(data)
    crc = zlib.crc32(img)
    idn = idn_retry(s)
    if idn_is_loader(idn):
        raise SystemExit("the loader runs: the FPGA image goes to the main image, start that first (power off and on)")
    only_freehds(idn)
    held_back = stock_chosen(s)
    chosen = "the scope keeps the FPGA image it has, by an earlier choice (Restore Stock, or a computer wrote its FPGA flash)" \
        + (f": {held_back}" if held_back not in (None, "", "-") else "")
    try:
        held = s.query(":SYST:GATE:STOR?")
    except hds25s.HDS25SError:
        raise SystemExit("this firmware takes no FPGA image: update it first (app.bin)") from None
    if held == f"{len(img)},{crc:08X},{build:08X},{version}":
        if held_back is not None:  # sending the same one again would not end the choice (gwauto.c)
            raise SystemExit(f"{chosen}. Image {build:08X} is stored on it already; to install it: System > FPGA image > Install FreeHDS")
        say(f"FPGA image {build:08X} is on the scope already")
        return
    if held_back is not None and not anyway:
        raise SystemExit(f"{chosen}. Our image isn't sent; --anyway sends it and ends that choice")
    end = time.monotonic() + FPGA_INSTALL_S
    while s.query(":SYST:GATE:INST?").startswith("busy"):
        if time.monotonic() > end:
            raise SystemExit("the scope is still installing its stored FPGA image")
        sleep(1.0)
    clear_errors(s)

    def state() -> list[str]:
        return s.query(":SYST:GATE:STOR:STAT?").split(",", 4)

    def wait(until: str):
        end = time.monotonic() + FPGA_ERASE_S
        while (st := state())[0] == "busy":
            if time.monotonic() > end:
                raise SystemExit("the scope is still busy with its data flash")
            sleep(0.2)
        if st[0] != until:
            again = "" if "stock's" in st[4] else ". Run again"  # nothing was erased: the same next time
            raise SystemExit(f"FPGA image: {st[0]}, {st[4]}{again}")

    def order(cmd: str):
        s.write(cmd)
        err = s.query(":SYST:ERR?")
        if not err.startswith("0"):
            raise SystemExit(f"the scope refused {cmd.split(' ')[0]}: {err} (an install running, or no usable data flash)")

    order(f":SYST:GATE:STOR:BEG {len(img)},{crc:08X},{build:08X},{version}")
    say("erasing")
    wait("receiving")
    shown = [-1]

    def progress(off: int):
        if 10 * off // len(img) > shown[0]:
            shown[0] = 10 * off // len(img)
            say(f"  {shown[0] * 10} %")

    def ask(lines: list[str]) -> str:
        s.burst(lines)
        return s.reply(BLE_REPLY_MS).decode("ascii", "replace")

    try:
        send_windowed(ask, img, window, FPGA_LINE, progress, put=FPGA_PUT)
    except RuntimeError as e:
        raise SystemExit(f"{e}; {','.join(state())}. Run again") from None
    order(":SYST:GATE:STOR:END")
    wait("done")
    say(f"FPGA image {build:08X} is on the scope, which installs it by itself within minutes and says when it is done")


def fpga_stock(s, say=print, sleep=time.sleep):
    """Has the main image S is connected to put stock's FPGA image back, and waits for it."""
    idn = idn_retry(s)
    if idn_is_loader(idn):
        raise SystemExit("the loader runs: the main image does this, start that first (power off and on)")
    only_freehds(idn)

    def state() -> list[str]:
        return s.query(":SYST:GATE:INST?").split(",", 3)

    end = time.monotonic() + FPGA_INSTALL_S

    def wait(what: str) -> list[str]:
        while (st := state())[0] == "busy":
            if time.monotonic() > end:
                raise SystemExit(f"{what} still runs after {FPGA_INSTALL_S:.0f} s")
            sleep(1.0)
        return st

    try:
        wait("an install")
    except hds25s.HDS25SError:
        raise SystemExit("this firmware can't put stock's FPGA image back: update it first (app.bin)") from None
    clear_errors(s)
    s.write(":SYST:GATE:INST STOC")
    err = s.query(":SYST:ERR?")
    if not err.startswith("0"):
        raise SystemExit(f"the scope refused: {state()[3]} ({err})")
    say("putting stock's FPGA image back: leave the scope on")
    st = wait("the restore")
    if st[0] != "done" or st[1] != "stock":
        raise SystemExit(f"stock's FPGA image is not back: {st[3]}")
    say(f"{st[3]}. Switch the scope off and on")


def data_line(img: bytes, off: int) -> str:
    """The acknowledged form: offset, hex bytes, CRC-32 of those bytes."""
    part = img[off:off + CHUNK]
    return f":LOAD:DATA? {off},{part.hex().upper()},{zlib.crc32(part):08X}"


def send_acked(ask, img: bytes, progress=None, tries: int = BLE_TRIES) -> dict:
    """Sends img with :LOADer:DATA? lines, one at a time. ask(line) -> reply text, or raises TimeoutError.
    Goes on from whatever count the loader reports; stops after `tries` replies in a row without progress."""
    off, stalls, stats = 0, 0, {"lines": 0, "resent": 0, "timeouts": 0}
    while off < len(img):
        line = data_line(img, off)
        stats["lines"] += 1
        try:
            reply = ask(line).strip()
        except TimeoutError:
            reply = None
            stats["timeouts"] += 1
        if reply is not None and not reply.isdigit():
            raise RuntimeError(f"data at {off}: {reply!r}")  # "error": the job failed, BEGin again
        got = int(reply) if reply is not None else off
        if got > len(img):
            raise RuntimeError(f"data at {off}: the loader counts {got} of {len(img)} bytes")
        if got > off:
            stalls = 0
        else:
            stalls += 1
            stats["resent"] += 1
            if stalls >= tries:
                raise RuntimeError(f"data at {off}: no progress after {tries} tries")
        off = got  # normally off + CHUNK; after a lost or damaged line, where the loader stands
        if progress:
            progress(off)
    return stats


def put_line(img: bytes, off: int, n: int, ack: bool, put: str = ":LOAD:PUT") -> str:
    """Window form: offset, unpadded base64, CRC-32 of the bytes; PUT? (answered) or PUT (silent)."""
    part = img[off:off + n]
    b64 = base64.b64encode(part).decode().rstrip("=")
    return f"{put}{'?' if ack else ''} {off},{b64},{zlib.crc32(part):08X}"


def window_lines(img: bytes, off: int, end: int, line_bytes: int, put: str = ":LOAD:PUT") -> list[str]:
    """Lines for img[off:end]: silent PUT lines, then the last as PUT?."""
    starts = range(off, end, line_bytes)
    return [put_line(img, o, min(line_bytes, end - o), o + line_bytes >= end, put) for o in starts]


def send_windowed(ask, img: bytes, window: int, line_bytes: int, progress=None, tries: int = BLE_TRIES,
                  put: str = ":LOAD:PUT") -> dict:
    """Sends img a window at a time. ask(lines) writes them back to back and returns the reply to the last one
    (the loader's count), or raises TimeoutError; ask([put + "?"]) just asks. After a timeout it asks where the loader
    stands, then goes on from whatever count it reports; stops after `tries` replies in a row without progress.
    A window ends on a multiple of `window`, so a resend after a lost line stays inside the same window."""
    off, stalls = 0, 0
    stats = {"lines": 0, "resent": 0, "timeouts": 0, "windows": 0}
    while off < len(img):
        end = min(len(img), (off // window + 1) * window)
        lines = window_lines(img, off, end, line_bytes, put)
        stats["lines"] += len(lines)
        stats["windows"] += 1
        reply = None
        for attempt in (lines, [put + "?"]):
            try:
                reply = ask(attempt).strip()
                break
            except TimeoutError:
                stats["timeouts"] += 1
        if reply is not None and not reply.isdigit():
            raise RuntimeError(f"data at {off}: {reply!r}")  # "error": the job failed, BEGin again
        got = int(reply) if reply is not None else off
        if got > len(img):
            raise RuntimeError(f"data at {off}: the loader counts {got} of {len(img)} bytes")
        if got > off:
            stalls = 0
        else:
            stalls += 1
            if stalls >= tries:
                raise RuntimeError(f"data at {off}: no progress after {tries} tries")
        if got < end:
            stats["resent"] += 1  # the rest of this window goes again
        off = got
        if progress:
            progress(off)
    return stats


def loader_window(s: hds25s.HDS25S) -> tuple[int, int] | None:
    """(window bytes, bytes per PUT line) of a loader 0.3 or later, None for an older one."""
    try:
        w, line = (int(x) for x in s.query(":LOADer:WINdow?").split(","))
    except (hds25s.HDS25SError, ValueError):
        return None
    return w, line


def update_ble(img: bytes, name: str, window: int = WINDOW, hex_mode: bool = False):
    s = hds25s.HDS25S(ble=name, timeout_ms=BLE_REPLY_MS)
    try:
        print(f"loader: {into_loader_ble(s)}")
        layout = loader_layout(s)
        refusal = check_image(img, layout)
        if refusal:
            raise SystemExit(refusal)
        img = to_send(img, layout)
        crc = zlib.crc32(img)
        limits = None if hex_mode else loader_window(s)
        clear_errors(s)  # also the -113 of WINdow? on an older loader
        if limits:
            wanted = window
            window = effective_window(window, limits[0])
            if wanted > WINDOW_MAX and window == WINDOW_MAX:
                print(f"--window {wanted} clamped to {WINDOW_MAX}: more flash work than the bridge stays awake for "
                      f"({BRIDGE_AWAKE_MS} ms, {PAGE_WORST_MS} ms a page at worst) loses the acknowledgement")
            print(f"windows of {window} bytes, {limits[1]} bytes a line (base64)")
        else:
            print("one :LOADer:DATA? line at a time (hex)")
        status = s.query(f":LOADer:BEGin {len(img)},{crc:08X};:SYSTem:ERRor?")  # one line: the erase stalls RX
        if not status.startswith("0"):
            raise SystemExit(f"begin: {status} {s.query(':LOADer:STATus?')}")
        t0, shown, tty = time.time(), [0.0, -1], sys.stdout.isatty()

        def progress(off: int):
            now, pct = time.time(), off * 100 // len(img)
            if tty and (now - shown[0] >= 1.0 or off == len(img)) or not tty and pct // 10 > shown[1]:
                shown[0], shown[1] = now, pct // 10
                rate = off / max(now - t0, 1e-3)
                left = (len(img) - off) / rate if rate else 0
                print(f"\r{pct:3d} %  {rate / 1000:.1f} kB/s  {left:4.0f} s left ",
                      end="" if tty else "\n", flush=True)

        def ask(line: str) -> str:
            try:
                return s.query_raw(line).decode("ascii", "replace")
            except hds25s.HDS25SError as e:
                if "no reply" in str(e):
                    raise TimeoutError from None
                raise

        def ask_window(lines: list[str]) -> str:
            s.burst(lines)
            return s.reply(BLE_ACK_MS).decode("ascii", "replace")  # TimeoutError if none

        try:
            stats = (send_windowed(ask_window, img, window, limits[1], progress) if limits
                     else send_acked(ask, img, progress))
        except RuntimeError as e:
            print()
            raise SystemExit(f"{e}; {s.query(':LOADer:STATus?')}. Run again: the loader stays in charge")
        try:  # the loader's USART0 counters: whether a resend was our receive (framing, overrun) or the radio
            uart = s.query(":SYSTem:UART:BAUD?")
            errs = [s.query(":SYSTem:ERRor?") for _ in range(4)]  # a line lost in the line ring is -363 there
            uart += "; errors " + " | ".join(e for e in errs if not e.startswith("0"))
        except hds25s.HDS25SError:
            uart = "?"
        reply = s.query_raw(":LOADer:END?", timeout_ms=10000).decode().strip()
        elapsed = time.time() - t0
        print(f"\rloader UART (rate, bytes, framing, overrun, ...): {uart}")
        print(f"\r100 %, {len(img)} bytes in {elapsed:.1f} s ({len(img) / elapsed / 1000:.1f} kB/s, "
              f"{stats['lines']} lines, {stats.get('windows', stats['lines'])} acks, "
              f"{stats['resent']} resent, {stats['timeouts']} timeouts): {reply}")
        if reply != "OK":
            raise SystemExit(f"end: {reply} {s.query(':LOADer:STATus?')}")
        s.write(":LOADer:RUN")  # no reply: the loader jumps
        time.sleep(1.5)
        print(f"running: {wait_running(lambda: idn_retry(s, 1))}")
    finally:
        s.close()


def update(path: Path, ble: str | None = None, window: int = WINDOW, hex_mode: bool = False, anyway: bool = False):
    img = path.read_bytes()
    if img.startswith(FPGA_MAGIC):
        s = hds25s.HDS25S(ble=ble, timeout_ms=BLE_REPLY_MS) if ble else connect()
        try:  # over USB a line at a time, each answered
            store_fpga(s, img, effective_window(window, WINDOW) if ble else FPGA_LINE, anyway=anyway)
        finally:
            s.close()
        return
    if ble:
        update_ble(img, ble, window, hex_mode)
        return
    s = into_loader()
    print(f"loader: {s.idn()}")
    layout = loader_layout(s)
    clear_errors(s)
    refusal = check_image(img, layout)
    if refusal:
        s.close()
        raise SystemExit(f"{path}: {refusal}")
    img = to_send(img, layout)
    crc = zlib.crc32(img)
    t0 = time.time()
    s.write(f":LOADer:BEGin {len(img)},{crc:08X}")
    check(s, "begin")
    for off in range(0, len(img), CHUNK):
        s._send(f":LOADer:DATA {off},{img[off:off + CHUNK].hex()}")  # paced by USB flow control
        if off // CHUNK % 64 == 63:
            check(s, f"data at {off}")
            print(f"\r{off * 100 // len(img):3d} %", end="", flush=True)
    reply = s.query_raw(":LOADer:END?", timeout_ms=10000).decode().strip()
    elapsed = time.time() - t0
    print(f"\r100 %, {len(img)} bytes in {elapsed:.1f} s ({len(img) / elapsed / 1000:.1f} kB/s): {reply}")
    if reply != "OK":
        check(s, "end")
        raise SystemExit(f"end: {reply}")
    s.write(":LOADer:RUN")  # no reply: the loader detaches and jumps
    s.close()
    time.sleep(1.0)

    def usb_idn() -> str:
        t = connect(2.0)
        try:
            return t.idn()
        finally:
            t.close()

    print(f"running: {wait_running(usb_idn)}")


def status(ble: str | None = None):
    s = hds25s.HDS25S(ble=ble) if ble else connect()
    try:
        idn = idn_retry(s) if ble else s.idn()
        print(idn)
        if "loader" in idn:
            lay = loader_layout(s)
            clear_errors(s)
            print(f"layout V{lay.number}, main image at {lay.base:#010x}, up to {lay.max} bytes"
                  + (", REHEARSAL (writes no flash)" if lay.dry else ""))
            print(s.query(":LOADer:STATus?"))
    finally:
        s.close()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", nargs="*", type=Path, help="build/app.bin of FreeHDS, a packed FPGA image, or both (the "
                    "firmware goes first)")
    ap.add_argument("--status", action="store_true")
    ap.add_argument("--fpga-stock", action="store_true", help="put stock's FPGA image back (no file)")
    ap.add_argument("--anyway", action="store_true", help="send the FPGA image although Owon's was chosen on the scope (Restore Stock)")
    ap.add_argument("--ble", action="store_true", help="through the BLE bridge inside the scope")
    ap.add_argument("--ble-name", default=BLE_NAME, help=f"the bridge's BLE name (default {BLE_NAME})")
    ap.add_argument("--window", type=int, default=WINDOW, help=f"BLE: image bytes between acks (default {WINDOW}, "
                    f"a multiple of 2048, at most the loader's and {WINDOW_MAX}: the bridge stays awake 2 s)")
    ap.add_argument("--hex", action="store_true", help="BLE: one hex :LOADer:DATA? line at a time (any loader)")
    args = ap.parse_args()
    ble = args.ble_name if args.ble else None
    if args.fpga_stock:
        if args.image or args.status:
            ap.error("--fpga-stock goes alone")
        s = hds25s.HDS25S(ble=ble, timeout_ms=BLE_REPLY_MS) if ble else connect()
        try:
            fpga_stock(s)
        finally:
            s.close()
    elif args.status or not args.image:
        status(ble)
    else:
        for i, path in enumerate(sort_files(args.image)):
            try:
                update(path, ble, args.window, args.hex, args.anyway)
            except (SystemExit, hds25s.HDS25SError):
                if i:
                    print("The firmware is updated; the FPGA image was not sent:")
                raise
    return 0


if __name__ == "__main__":
    sys.exit(main())
