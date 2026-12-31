# The HDS200 family: which models FreeHDS can run on

What Owon's firmware packages, their emulation and the EEVblog HDS200 thread say about the HDS25's sister models
(2026-12-12). **FreeHDS runs on the owner's HDS25S and, since 2026-12-19, on an HDS242S;** nothing here has been tried on another model. The packages (V1.4.1 to V8.8.2)
are in `out/firmware/upp/` on the Mac they were fetched on; Owon code and bitstreams stay out of git.

## Summary

The HDS252 (50 MHz) is known only from Owon's firmware, which has limits for a "52" model; it isn't sold (owner,
2026-12-21), so the docs leave it out while `src/model.c` still knows the string.

| | HDS25, 242, 272 (with or without S) | 100 MHz, early (`HDS2102x_1`) | 100 MHz (`HDS2102x_LS`) | 200 MHz (`HDS2202x_LS`) |
|---|---|---|---|---|
| ADC | MXT2088 | HMCAD1511 | LS08D1500 | LS08D1500, clocked by an IDT 8V97051 (OpenHDS) |
| Top rate, one channel | 250 MS/s | 500 MS/s | 500 MS/s | 1 GS/s |
| ADC and clock setup at boot (`FE`/`FF` writes) | none | 34 | 44 | 44 |
| FPGA | EG4X20, the same image on all with V8 firmware | same chip ID, another image | same chip ID, another image | same chip ID (OpenHDS), not seen by us |
| FreeHDS | HDS25S, HDS242S (the newer one with 1 MB [too](#the-1-mb-boards)); the others prepared, untested | no | no | no |

The S is the generator. Every package carries the same FPGA IDCODE (`00014C35`), so the chip type is one; the images are
not interchangeable, as the pins may be wired differently.

## The 1 MB boards

Owon sells a newer board under the same names. Known with it: HDS242S units whose About page says V11.0.0
([OpenHDS](https://github.com/FromAtotheZ/OpenHDS), 2026-12-21) or V12.1.0, and the HDS320S on V6.1.0. Known with 512 KB: V2.5.1, V4.7.1
and V8.8.2. The version alone doesn't tell: the HDS242's V6.1.0 is for the 512 KB board, and OpenHDS's notes differ on the HDS272S with V7.

**One `app.bin` serves both boards** (since 2026-12-24). The port is korneliuszm's (PR #11), a build of its own that ran on one HDS242S (PCB V2.0,
GD32F303VGT6, stock V12.1.0; from 2026-12-19). The present form, one image that tells the board by itself, passed on a 512 KB HDS242S (2026-12-24: updates by the
0.24.0 and the new tool, one cut short, down to 0.24.0 and up, the loader's move to V28, a start from either slot, the feature checks). **On the 1 MB HDS242S it passed
too** (korneliuszm, 2026-12-24, `one-image-test1`, our FPGA image with it): `install-1mb.bin` by J-Link at 200 kHz, the board and its calibration record found, a power cycle, a start from either slot,
an update over USB, one cut at 58 % and recovered without the probe, keys, meter, generator, trigger, deep read, UART and Modbus decoding. **`restore-app` has not been tried there**, nor this form under
stock's FPGA image. OpenOCD's own probe calls that flash 512 KiB: no harm, as we write only the first bank. No other 1 MB board has been tried. What was found on that unit, from its backup, stock's program in the
emulator and the hardware:

| | 512 KB boards | HDS242S, 1 MB |
|---|---|---|
| MCU | GD32F303VET6, 64 KB of RAM | GD32F303VGT6, 96 KB (ours uses the first 64) |
| Device ID `0xE0042000`; flash size `0x1FFFF7E0` | `0x414`; 512 | `0x21040430`, so `0x430`; 1024, the upper half 96 (RAM in KB): read on that one unit by its firmware, without a probe, three times the same (korneliuszm, 2026-12-24) |
| Owon's bootloader jumps to | `0x0800C800` | `0x0800D000` |
| Upgrade flag; unit record and calibration | `0x0807D000`; `0x0807D800` | `0x080FC000`; `0x080FD000` (the same record layout) |
| Our stage 0, main image | `0x0800C800`, `0x0800D000` | `0x0800D000`, `0x0800D800` |
| Loader slots A and B, commit page | `0x0806C800`, `0x08074800`, `0x0807C800` | the same |
| Panel setup register, stock's FPGA image | `FC` | `FD` (under our gateware `FC` on both) |
| Deep read, stock's FPGA image | `4E` rises after `39` = 1 | only once `11` = 1 is taken too: written every ms until it does (`scope_hw_stock.c` `wait_mode`) |

- **How one file fits both.** The image is linked at `0x0800D800`. `app.bin` is a 2 KB lead page (`src/lead.c`), then the image. A 512 KB scope takes the
  whole file at `0x0800D000`, from any V3 loader and any tool released with one: the lead page starts with the image's stack and reset vectors, so it passes for an image's first page. On the 1 MB
  board stage 0 has that page; its loader says so in `:LOADer:LAYout?` (`0800D800,389120,3,0`), and `oscupdate.py` and the browser flasher send the file without its first
  2 KB. They refuse a file without the lead page's tag (`OSLP`), so an `app.bin` up to 0.24 never goes there, and the loader itself takes there only an image tagged
  for that address (`OSAT` at its offset `0x100`). A released tool refuses that scope by its layout.
- **How the firmware knows the board** (`src/boardmap.c`, loader and main image, once at the start): by our own stage 0, whose tag lies in the page at `0x0800D000` on the 1 MB board and at
  `0x0800C800` on the others. Not by the device ID or the flash size: the boot log names the size and says when it is not the board's. The build fails if the lead page carried that tag.
- **Stage 0 is a build for each board** (`stage0.bin`, `stage0-1mb.bin`), and so is the first install's image (`install.bin`, `install-1mb.bin`), all from one build. The 1 MB one is tagged 4:
  PR #11's, tagged 3, looks for its slots 12 KB higher, where ours would overwrite one. **A scope with PR #11's build needs `install-1mb.bin` by probe once**; the browser flasher refuses its loader; this
  repository's `oscupdate.py` sends it `app.bin` over USB ([v12-first-build.md](v12-first-build.md)).
- Everything of ours stays in the first flash bank (512 KB), the only one `flash.c` drives: Owon's pages are in the second, which nothing of ours writes.
  Stock's program reaches into the second bank and its tail stays there, so `restore-app` brings stock back from the 1 MB dump by writing the first
  bank alone, after checking that the second still matches the dump.
- FPGA bus, register map, the other MCU pins, the panel's setup values and the boot's register writes are the 512 KB board's. The ADC is marked MXT2144, not MXT2088.
- Its FPGA image is another one (CRC-32 of the first `0xC0000` bytes `01DF5F91`), so the scope's own install of our gateware (`GWI_STOCK_CRC`), and with it
  Restore Stock and the way back by itself, refuse it: left so on purpose. Our gateware itself, `freehds-fpga-0.24.0.fpga` written with
  `tools/gateware.py`, runs on that unit: picture, both channels, generator, UART trigger. Its fast timebases, the ADC's phase and self calibration under it are unchecked.
- On slow timebases a deep read under stock's image waits about a record's length (0.8 s at 50 ms/div; from 100 ms/div it gives up after 1 s), so the decoder
  leaves at least twice that free between its reads there (`scope_ui.c` `decode_gap`).
- **The model string is the same**, `HDS242S_1`, so it can't tell the boards apart. The command-line tools go by the file (an install image or a stage 0 by where it is linked, a dump by its
  size) and by the MCU: device ID and flash size must both be the board's, or every session but `resume`'s ends before anything is halted or written (`swd_guard.tcl` `right_chip`, which refuses a read-protected MCU too).
- The browser flasher updates a 1 MB scope over USB; its install by probe still refuses one (`identify`). Its page carries the release's files for the 512 KB boards' install only.

First install (the backup comes first; the probe's interface as in [install-recovery.md](install-recovery.md)), then updates as on every scope:

    cmake -S . -B build && cmake --build build
    python3 tools/re/backup.py
    python3 tools/re/mcuflash.py write-app build/install-1mb.bin
    python3 tools/oscupdate.py build/app.bin

## Why the 242/272 should work

- The FPGA image of the HDS272S V8.8.2 package, padded with `FF` to 2 MB, has the SHA-256 of the owner's FPGA flash
  (`hardware/README.md`).
- Owon's CPU program is one for all models of a release and tells them apart by the record's model string (+0x3C). Run in
  the emulator as HDS25S, 242S and 272S with a made-up calibration record (boot and 65 steps: timebases, V/div,
  coupling, trigger, depth, generator, meter), its FPGA writes differ in two places: the bandwidth limit (`2E`), which
  it never writes on the HDS25, and a 20 MHz sine, which it refuses there.
- Stock's limits by model: counter 1.2 times the bandwidth (30, 48, 60, 84 MHz; halved with both channels on, but not on
  the HDS25), sine 10 MHz on the HDS25 and 25 on the others, square 2 and 5 MHz.
- Firmware V3.3.3 to V6.1.0 writes and reads the same registers at boot as V8.8.2, with one first value different (`29`:
  0, not 5), but has other FPGA images: FreeHDS never writes the FPGA flash, so these units are likely candidates too.
  V1.7.0 lacks 13 of the registers. **But V3.3.3 to V5.7.1 lock the MCU:** next section.

## Stock firmware that read-protects the MCU

Read from the packages' code, 2026-12-28, and seen the same day on an owner's HDS272S with V3.3.3 (issue #15: `FMC_OBSTAT` `03FFFFFE`). `main` calls the routine behind `:SECurity ON` once at every start, with no condition (V3.3.3: `08036E5A`, routine `080146F0`), and it
writes `0xFF` to the option byte SPC. From the next power-on the MCU is read-protected.

| Packages here | Protection on at every start |
|---|---|
| HDS242, 242S, 272, 272S: V3.3.3, V4.6.1, V4.6.2, V5.6.2, V5.6.3, V5.7.1; HDS2102 and 2102S `_1`: V1.4.1, V1.5.1 | **yes** |
| V1.7.0; V6.1.0; HDS272S V7.1.1; HDS2102 and 2102S `_LS`: V2.0.4; HDS2102S `_LS`: V4.7.1 | no, only by `:SECurity` |

- **Such a scope can't be backed up over SWD, so FreeHDS isn't installed on it.** Under protection a debugger's flash read ends in a bus error (User Manual Rev3.5, 2.3.11), and so does one of the flash size (`0x1FFFF7E0`; issue #15): look at `FMC_OBSTAT` before that.
- **Taking the protection off mass-erases the main flash**: Owon's bootloader and the calibration record go with it. Stock's `:SECurity OFF` does just that.
- **The calibration has a second copy, outside the lock:** stock keeps `SYSTEM/TABLE.BIN` on its USB drive (System > USB > `MSC`), in the data flash. In V3.3.3 it is `0x8EC` bytes: RAM `20001DC8` as it
  stands (saved by `0803F618`), with the settings, then at `0x1B8` the whole `0x72C`-byte record (RAM `20001F80`), a counter at `0x8E4` and a checksum at `0x8E8`. Compared with the RAM on that HDS272S, all bytes the same. Copy it off, write nothing
  to that drive. A factory reset or an Owon update formats the drive; stock then writes the file anew from the flash.
- An update to V6.1.0 or later *likely* leaves the protection on: that firmware doesn't set it, and clearing it would erase the MCU. The version on the About page is therefore no proof; the web flasher and
  the SWD tools read `FMC_OBSTAT` (`0x4002201C`, bit 1 set: protected).
- With a probe attached such a scope freezes (seen: the picture stays, the keys do nothing, and it goes off after about 23 s, then starts normally), or *likely* doesn't switch on: in debug mode the flash is closed to the core too, and it is stock's program that holds the power (PA1).
- These versions don't use the SWD pins: PA13 and PA14 are never configured, and nothing writes the pin remap (`AFIO_PCF0`) or looks for a debugger (V3.3.3's code).

The front end differs: the HDS25S is -3 dB at 30-34 MHz (the owner's bench notes, `hds25s/results/generator.md`), while an HDS242
owner measured a rise time of 5 ns or less (70 MHz). The parts are under the shield; firmware can't tell.

## What FreeHDS does with the model

`src/model.c` reads the model string; a string it doesn't know leaves everything as on the HDS25S.

- `*IDN?` and `INFO.TXT` name the model (`FreeHDS,HDS272S,...`). The loader's `*IDN?` still says HDS25S (the USB
  product string is `FreeHDS` on every model since 0.21.1), and `SYST:CAP?` keeps `MODEL=HDS25S`: there it names the panel's board profile. The panel fork takes
  any `FreeHDS,...` as an HDS25S board; on a model without the S its Generator view stays, and turning the output on fails.
- Without the S the generator's output never goes on: no Generator row in Settings, Mode held says "No generator",
  `OUTP ON` and `SOUR:UART` are -241, and Self calibration's image step, which needs the generator, is refused.
- The data flash may be GigaDevice (`C84017`) or Macronix (`C22017`, the ID stock's driver names). Command `35h` goes to
  GigaDevice only: it is another command on other makers' chips.
- Both SWD installers refuse a unit whose record names another board (`MODEL_RE`), and one with another MCU ([above](#the-1-mb-boards)), before
  anything is written.

## Checked on the HDS242S, and still open

Installed by probe on 2026-12-19: board type known, calibration record accepted, panel type 0, data flash `C84017`, ready
([gateware-bench.md](gateware-bench.md#log), where its bench sessions are). Stock's FPGA image is the HDS25S's file. It has no
BLE bridge.

Open on it:

- V/div and offset against a known voltage: a battery measured on the meter, then probed on each channel at several V/div, in
  both relay ranges (200 mV and 500 mV/div) and positions.
- The bandwidth limit on each channel with a 25 MHz sine and a 10X probe (about 5 dB down); bit 1 for CH2 is still assumed.
  70 MHz can't be measured with the generator.
- Stock in the emulator with this unit's record, its FPGA writes against ours (`scope_boot_check.py` on its dump): expected
  to differ in `2E` (bandwidth limit) and the 20 MHz sine only.
- USB updates without a bridge: the loaders leave PA10 floating (the main image pulls it up), so watch one for stalls.

On the next model (272, or one without the S), first:

0. The version on its About page: V11 and V12 are [1 MB boards](#the-1-mb-boards), which take `install-1mb.bin`. The tools check the MCU themselves.
1. Back up everything (`tools/re/backup.py`, or the browser flasher's **Back up**, [web-flasher.md](web-flasher.md)), and note the record's model and version strings. V1.7 lacks 13 of the
   FPGA's registers: stop there.
2. `:DEBug:DFLASH?`: the chip's ID and `state=ready`. `region not ours` means stock's files reach into our region: look in stock's FAT
   (the dump) for user files above `0x100000` before the first log (`0x200000` up). Storing an FPGA image looks by itself and refuses.
   For a Macronix chip, compare the timings and commands in its datasheet first.
3. The boot log: the panel type (record +0x7C, +0x7D), and whether the calibration record passed. A part that fails takes
   the values of the owner's HDS25S, which would be wrong on another unit.
4. V/div and offset against a known voltage, bandwidth, and the generator's level.

## Installing without a probe

Updates go over USB (or BLE) on every unit once FreeHDS is on it. Only the first install needs the probe, by the owner's
decision of 2026-11-29 (`install-recovery.md`), not because the bootloader prevents another way: it takes unsigned
packages. That path erases stock before our code runs, rewrites the unit's only copy of its calibration on every
install, and erases for about 10 s without feeding the watchdog; a failure there needs the probe.

The 242/272 differ from the HDS25S in one point of that decision: Owon's download page lists stock packages for them
(V3 to V8), so stock isn't lost for good. Going back over USB would still need FreeHDS to write the upgrade flag at
`0x0807D000` and a file into stock's FAT volume, and our rules forbid both.

## The 100 and 200 MHz models

One port for the LS08D1500 boards, with the 200 MHz model as a step on top: the same CPU program (V4.7.1 for the
HDS2102S_LS is byte-identical to V8.8.2) drives both. It would need:

- the ADC and clock setup over `FE`/`FF`, and gain set in the ADC instead of by `59`/`5A`/`D0`
- its own V/div codes in `2A`/`58` with the channels swapped, `2E` inverted, the ADC re-aligned when the scope screen opens
- window, trigger-delay and rate tables for 4 samples per FPGA clock, and for 8 on the 200 MHz model
- on the 200 MHz model, its clock chip and its faster front end (BUF802)

The early HMCAD1511 board is a third variant: the HDS25's V/div codes, but its own ADC setup. Each needs a unit to test on.
