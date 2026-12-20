# FreeHDS on the HDS242S V12 board

This fork adds the newer HDS242S board (GD32F303VGT6, 1 MB flash, stock firmware V11/V12) to FreeHDS.
Everything else in the repository is FreeHDS (jlpoltrack/FreeHDS, GPL-3.0), kept as the `upstream` remote.

## Build

    cmake -S . -B build-v12 -DFREEHDS_BOARD=HDS242S_V12 && cmake --build build-v12
    cmake -S tests -B build-host-v12 -DFREEHDS_BOARD=HDS242S_V12 && cmake --build build-host-v12 && ctest --test-dir build-host-v12 -LE full

`-DFREEHDS_BOARD=HDS25S` (the default) builds FreeHDS as upstream does; its stage 0 and loaders stay byte-identical.
The tools read the same choice from the environment: `FREEHDS_BOARD=HDS242S_V12 tools/re/mcuflash.py ...`.

## What is here

| Path | What |
|---|---|
| `docs/port-v12-differences.md` | V12 board against the HDS25S: what FreeHDS keeps, what changes |
| `docs/v12.1-flash-map.md` | the stock V12.1 flash map, bootloader package check, FPGA flash |
| `docs/usb-hardware.md` | the USB circuit, and how a dead USB port was traced to its ESD chip |
| `docs/update-package.md` | Owon's `Scope.upp` format |
| `tools/upp.py` | `Scope.upp` reader and packer (byte-exact on Owon's V4.7.1 package) |
| `tools/spiread/` | read the FPGA configuration flash over SWD through the MCU (no clip) |
| `tools/v12emu.py` | FreeHDS's stock-firmware emulator with the V12 addresses; `HDS_IMAGE=` runs our own build |
| `tools/usb_check.py` | counts good `*IDN?` replies over USB (Linux) |
| `tools/host/` | PC tool setup script and the J-Link backup command file |

## V12 layout (`src/layout.h`, `BOARD_HDS242S_V12`)

| Address | Contents |
|---|---|
| `0x08000000`-`0x0800CFFF` | Owon's bootloader (never written) |
| `0x0800D000` | stage 0 (the V12 bootloader jumps here) |
| `0x0800D800`-`0x0806F7FF` | main image (392 KB) |
| `0x0806F800`, `0x08077800` | loader slots A and B (32 KB each) |
| `0x0807F800` | commit page, the last page of flash bank 0 |
| `0x08080000`-`0x080FBFFF` | bank 1: not used by FreeHDS (stock V12's application reaches into it) |
| `0x080FC000`-`0x080FFFFF` | Owon's flag page, unit record (`0x080FD000`) and calibration (never written) |

## Status

- Step 1 (differences) and step 2 (layout and build) done, 2026-12-19. The V12 build boots in the emulator
  from stage 0 through the loader to the main image's idle loop, sending the panel setup to register `0xFD`.
- Step 3 (first install over SWD) prepared, 2026-12-19: `tools/first_install/` (data-flash backup, `write-app`,
  and the way back, `mcuflash.py restore-app` with the full 1 MB dump: bank 0's app range only, after checking that
  bank 1 still matches the dump). Bundle for the owner: `tools/first_install/make_bundle.sh OUTDIR`. The V12.1
  bootloader jumps to `0x0800D000` after checking only that the stack word points into RAM (`0x08000D78`, called
  from `0x08004800` when no upgrade is flagged at `0x080FC008`). Both scripts ran against a simulated OpenOCD on
  the dump (install, then restore byte for byte).
- Installed on the owner's unit and corrected from its hardware tests, 2026-12-20: frame size, deep reads and decode
  (`docs/port-v12-differences.md`).
- USB works on that unit since 2026-12-20, after a hardware repair (`docs/usb-hardware.md`).
- BLE bridge (`bridge/`): flashed onto an ESP32-C3, boots and advertises. Not connected to the scope yet: the MCU
  pins are known ([photo](docs/img/v12-usart0-mcu-pins.jpg)), the board's solder pads are not.
- Not ported: the browser flasher (`flasher/`, it refuses a V12 unit).
