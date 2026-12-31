#!/usr/bin/env python3
"""Host check of scope_init(): builds src/scope.c and its backends (stock's chosen) against stub headers, runs
it with this unit's calibration record, and compares its FPGA writes with stock's boot logged over SWD (out/firmware,
git-ignored).

    tools/scope_boot_check.py [--dumps out/firmware]

Stock writes left out on purpose: the generator table and DACs, LCD (frame, palette, backlight, 0xFC list), 0xAA.
"""
import argparse
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SKIP = {0x01, 0x02, 0x54, 0x56, 0x5B, 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8A,
        0x8B, 0xAA, 0xAD, 0xFC} | set(range(0xC0, 0xCE))
REC_OFF, REC_LEN = 0x7D800, 0x674

STUBS = {
    "fpga.h": """#include <stdint.h>
#include <stdio.h>
static inline void fpga_write(uint8_t i, uint16_t v) { printf("W %02X %04X\\n", i, v); }
static inline uint16_t fpga_read(uint8_t i) { (void)i; return 0; }
enum { FPGA_READY = 0x49 };
""",
    "board.h": """#include <stdint.h>
static inline uint32_t board_millis(void) { static uint32_t t; return t++; }
static inline void board_watchdog_feed(void) {}
""",
    "log.h": """#include <stdarg.h>
#include <stdio.h>
static inline void log_printf(const char *f, ...) { va_list a; va_start(a, f); fputs("# ", stdout);
    vprintf(f, a); va_end(a); putchar('\\n'); }
""",
    "host.c": """#include <stdio.h>
#include <stdint.h>
#include "scope.h"
uint8_t rec_image[0x674];
int main(int argc, char **argv) {
    FILE *f = fopen(argv[1], "rb");
    if (argc < 2 || !f || fseek(f, 0x7D800, SEEK_SET) || fread(rec_image, 1, sizeof rec_image, f) != sizeof rec_image)
        return 2;
    scope_init();
    return 0;
}
""",
}


def stock_writes(log: pathlib.Path) -> list[tuple[int, int]]:
    """Writes up to the generator's final 0xB8, plus the first main-loop 0x03/0xAE/0x7F."""
    out, after_gen, loop = [], False, set()
    for line in log.read_text().splitlines():
        m = re.match(r"W\s+([0-9A-F]{2})\s+([0-9A-F]{4})(?:\s+x(\d+))?\s+at", line)
        if not m:
            continue
        reg, val, rep = int(m[1], 16), int(m[2], 16), int(m[3] or 1)
        if after_gen:
            if reg in (0x03, 0xAE, 0x7F) and reg not in loop:
                loop.add(reg)
                out.append((reg, val))
            if len(loop) == 3:
                break
            continue
        if reg not in SKIP:
            out.extend([(reg, val)] * rep)
        if reg == 0xB8 and out.count((0x90, 0)) == 1:
            after_gen = True
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dumps", type=pathlib.Path, default=ROOT / "out" / "firmware")
    args = ap.parse_args()
    dump = args.dumps / "gd32f303-flash-a.bin"
    if not dump.is_file():
        print(f"scope_boot_check: no MCU flash dump at {dump} (the HDS25S's, docs/hardware/README.md)", file=sys.stderr)
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        t = pathlib.Path(tmp)
        for name, text in STUBS.items():
            (t / name).write_text(text)
        srcs = ("scope.c", "scope_hw.c", "scope_hw_fh.c", "scope_hw_stock.c", "cal.c", "boardmap.c", "timebase.c", "vdiv.c", "screenfreq.c",
                "ilv.c", "ctrfilter.c", "topbase.c", "sinc.c")
        for name in srcs + ("scope.h", "scope_priv.h", "scope_hw.h", "deepread.h", "cal.h", "boardmap.h", "layout.h", "fpga_regs.h", "timebase.h", "vdiv.h", "screenfreq.h",
                            "ilv.h", "ctrfilter.h", "topbase.h", "sinc.h", "sinc_coef.h", "hot.h"):
            (t / name).write_text((ROOT / "src" / name).read_text())
        (t / "rec.h").write_text("#include <stdint.h>\nextern uint8_t rec_image[];\n")
        exe = t / "host"
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-ffp-contract=off", "-include",
                        str(t / "rec.h"), "-DREC_BASE=((uintptr_t)rec_image)", f"-I{t}",
                        *(str(t / n) for n in srcs), str(t / "host.c"), "-o", str(exe)], check=True)
        run = subprocess.run([str(exe), str(dump)], capture_output=True,
                             text=True, check=True)
    ours, notes = [], []
    for line in run.stdout.splitlines():
        if line.startswith("W "):
            _, r, v = line.split()
            ours.append((int(r, 16), int(v, 16)))
        else:
            notes.append(line)
    stock = stock_writes(args.dumps / "swd-boot.log")
    print("\n".join(notes))
    bad = 0
    for i in range(max(len(ours), len(stock))):
        a = ours[i] if i < len(ours) else None
        b = stock[i] if i < len(stock) else None
        if a != b:
            bad += 1
            fa = f"{a[0]:02X}={a[1]:04X}" if a else "-"
            fb = f"{b[0]:02X}={b[1]:04X}" if b else "-"
            print(f"write {i + 1}: ours {fa}  stock {fb}")
    print(f"{len(ours)} writes, stock {len(stock)}, {bad} differ")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
