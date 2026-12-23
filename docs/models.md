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
| FreeHDS | HDS25S, HDS242S; the others prepared, untested | no | no | no |

The S is the generator. Every package carries the same FPGA IDCODE (`00014C35`), so the chip type is one; the images are
not interchangeable, as the pins may be wired differently.

## The 1 MB boards

Owon sells a newer board under the same names, and FreeHDS can't run on it (from [OpenHDS](https://github.com/FromAtotheZ/OpenHDS),
2026-12-21, whose author read one owner's flash backup; none seen by us):

- Known with it: an HDS242S whose About page says V11.0.0, and the HDS320S on V6.1.0. Known with 512 KB: V2.5.1, V4.7.1 and V8.8.2. The
  version alone doesn't tell: the HDS242's V6.1.0 is for the 512 KB board, and OpenHDS's notes differ on the HDS272S with V7.
- The MCU has 1 MB of flash and 96 KB of RAM. Owon's app starts at `0x0800D000`, not `0x0800C800`, and the settings and the calibration are at
  `0x080FC000` and `0x080FD000`, not `0x0807D000`. So FreeHDS's stage 0 would land in the bootloader's room, and no record would be found.
- **The model string is the same**, `HDS242S_1`, so it can't tell them apart: the flash size (`0x1FFFF7E0`) and the device ID do. Both SWD
  installers refuse any MCU but device ID `0x414` with 512 KB before anything is halted or written: the browser flasher (`identify`) and every session of
  the command-line tools but `resume`'s (`swd_guard.tcl` `right_chip`), `restore-app`, the SPI flashes and the backup included, which would have
  read half of such an MCU.
- Its FPGA image and the wiring behind it are unknown: a port would start with a unit and its backup.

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
  V1.7.0 lacks 13 of the registers.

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

0. The version on its About page: V11 is a [1 MB board](#the-1-mb-boards), stop there. The tools check the MCU themselves.
1. Back up everything (`tools/re/backup.py`, or the browser flasher's **Back up everything**, [web-flasher.md](web-flasher.md)), and note the record's model and version strings. V1.7 lacks 13 of the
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
