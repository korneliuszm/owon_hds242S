# FreeHDS for the Owon HDS242S

[Polska wersja README](README.pl.md)

> [!NOTE]
> **This repository is a fork of [jlpoltrack/FreeHDS](https://github.com/jlpoltrack/FreeHDS)** (GPL-3.0), which adds the
> **Owon HDS242S V12 board** (GD32F303VGT6, 1 MB flash, stock firmware V11/V12). It is kept in step with upstream
> (`upstream` remote); the HDS25S build stays byte-identical to upstream's. FreeHDS in turn follows
> [OpenOSC](https://github.com/bve/OpenOSC) (UI and SCPI), without copying its firmware code. See [NOTICE.md](NOTICE.md) for
> provenance and licences.

**What this fork adds** (all under [`hds242s/`](hds242s/README.md) and `-DFREEHDS_BOARD=HDS242S_V12`):

- A V12 flash layout (stage 0 at `0x0800D000`, main image `0x0800D800`, loader slots in flash bank 0; Owon's bootloader,
  flag page, unit record and calibration are never written) and a V12 build of the emulator and tools.
- A fix for the V12 FPGA's frame format (at most 8192 run-length entries per frame) and for its deep read (register `4E`
  raised only after `11=1` repeated every ms), with the UART decode verified on hardware.
- A first-install bundle (data-flash backup, install over SWD, way back to stock) and notes on the V12.1 flash map and
  Owon's `Scope.upp` format.
- Status: runs on one HDS242S unit; USB works after removing U25 on that unit. Not ported: the browser flasher.

Build and details: [hds242s/README.md](hds242s/README.md). Everything below is upstream FreeHDS's README, still true
for the common code.

---

# FreeHDS (upstream README)

Open-source replacement firmware for the Owon HDS25S handheld oscilloscope, multimeter and signal generator
(GD32F303VET6 MCU, Anlogic EG4X20 FPGA). It replaces Owon's application and leaves Owon's bootloader and the unit's
calibration untouched. Its UI and SCPI commands follow [OpenOSC](https://github.com/bve/OpenOSC) (ZOYI ZT703S/ZT706S);
the hardware is too different to fork it.

**Status:** developed and tested on one unit (board HDS200-MAIN-V3.3.2, stock V8.8.0). Open checks:
[docs/todo.md](docs/todo.md).

> [!WARNING]
> **FreeHDS is in active development.** Use the stock firmware if you need its established operation.
>
> **I take no responsibility for bricked or damaged devices.** You install this firmware entirely
> at your own risk.

> [!IMPORTANT]
> **Going back to stock needs your own backup.** Owon publishes no firmware file for the HDS25S, so the only way back
> is the full flash backup you take over SWD before the first install (a debug probe and the case open; see
> [Install, update, restore](#install-update-restore)). FreeHDS never writes Owon's bootloader or the unit's
> per-unit record (serial, calibration).

| | |
|---|---|
| ![Scope with UART decode](docs/images/scope-decode.png) | ![Meter](docs/images/meter.png) |
| ![Generator](docs/images/gen.png) | ![Settings menu](docs/images/menu-root.png) |

*(Rendered by the host build from mock data.)*

## Features

- **Scope:** 5 ns-10 s/div, two channels at 10 mV-10 V/div, DC/AC/GND coupling, 20 MHz limit, edge trigger, peak detect,
  roll, cursors, measurements (a 7-digit hardware counter among them), Auto Setup, self calibration; UART, RS-232, RS-485, LIN, CAN and CAN FD, Modbus RTU, 1-Wire, I2C, SPI, MDIO, IR remotes (NEC, RC-5, RC-6) and WS2812 LEDs
  decode. OpenOSC's key scheme.
- **Meter:** voltage, current, resistance, continuity, diode, capacitance, frequency; hold, auto hold, relative,
  min/max/average, a trend from 10 s to 1 h. Current is never selected unasked.
- **Generator:** every shape to 25 MHz (above a few MHz square, pulse and ramp lose their form); the output always starts off.
- **Connectivity:** OpenOSC's SCPI over USB (also a read-only drive with screenshots and a serial port, for zoyi_gui)
  and over BLE through an ESP32-C3 inside the case. Every setting has a command. Fyfar's
  [OpenOSC Panel](https://github.com/Fyfar/openosc-panel) works with it as built from the fork
  [jlpoltrack/openosc-panel](https://github.com/jlpoltrack/openosc-panel) ([docs/panel.md](docs/panel.md)).
- **Everyday:** settings kept over power-off, dim, auto off and wake on activity, 20 screenshots in flash (Save key).
- **Safe updates:** a resident loader in two slots; an update cut short leaves the loader in charge, and a rerun finishes it.

## How it works

Owon's FPGA bitstream stays and acquires, triggers and draws the trace; the firmware drives its registers and draws
everything else into the 320x240 frame. Flash ([details](docs/loader-and-updates.md)):

| Address | Contents |
|---|---|
| `0x08000000` | Owon's bootloader (never written) |
| `0x0800C800` | Stage 0 (1.3 KB) |
| `0x0800D000` | Main image (241 KB of 382 KB) |
| `0x0806C800` | Loader slots A and B (32 KB each, the loader 23 KB), then the commit record |
| `0x0807D000` | Owon's per-unit pages: serial, calibration (never written) |

Settings and screenshots live in the SPI data flash, above stock's 7 MB volume.

## Install, update, restore

The first install needs a debug probe (an RP2040 with debugprobe, or a J-Link) on the SWD pads: back up, then write the
install image ([wiring and backups](docs/hardware/README.md)):

    cmake -S . -B build && cmake --build build         # CMake 3.25+, Arm GNU Toolchain 15.3.Rel2
    tools/re/mcuflash.py write-app build/install.bin

Or from Chrome or Edge without Python: the browser flasher (`flasher/`, [docs/web-flasher.md](docs/web-flasher.md))
installs with a CMSIS-DAP probe (backup first, restore from it) and updates over USB.

Later updates go over USB (about 4 s) or BLE (about 15 s), with Python
(`uv venv && uv pip install -r tools/requirements.txt`, and libusb from Homebrew or your distribution):

    .venv/bin/python tools/oscupdate.py [--ble] build/app.bin

The same environment runs the everyday tools in `tools/host/`: `hds.py` (status, captures, meter, generator, any SCPI
command) and `oscm.py` (screenshots, keys, log).

Hold F1 at power-on to stay in the loader. Back to stock from your own backup (Owon's code is never in this repository):
`tools/re/mcuflash.py restore-app out/firmware/gd32f303-flash-a.bin --force`.

## Documentation

- [CHANGELOG.md](CHANGELOG.md), [docs/user-guide.md](docs/user-guide.md) (screens, keys, menus), [docs/scpi.md](docs/scpi.md)
  (commands over USB and BLE), [docs/loader-and-updates.md](docs/loader-and-updates.md), [docs/bridge-ota.md](docs/bridge-ota.md)
  (the BLE bridge: its firmware in `bridge/`, updates, link rate and flow control), [docs/web-flasher.md](docs/web-flasher.md)
  (the browser flasher), [docs/panel.md](docs/panel.md) (Fyfar's OpenOSC Panel with FreeHDS)
- [docs/development.md](docs/development.md) (build, tests, tools, source layout), [docs/internals.md](docs/internals.md),
  [AGENTS.md](AGENTS.md) (rules), [docs/todo.md](docs/todo.md)
- Research: [docs/re/](docs/re/) (stock firmware, FPGA registers), [docs/hardware/](docs/hardware/) (teardown, SWD),
  [docs/openosc-compare.md](docs/openosc-compare.md)

## License

GPL-3.0 ([LICENSE](LICENSE)), except `bridge/` (the BLE bridge's ESP32-C3 firmware), which keeps its
MIT licence ([bridge/LICENSE](bridge/LICENSE)), and the few files of `flasher/` taken from Fyfar's OpenOSC Panel, MIT
under its author's notice (marked in their first line; [flasher/LICENSE](flasher/LICENSE)). Third-party: ARM's CMSIS Core headers (Apache-2.0, fetched at build
time) and the X11 misc-fixed fonts (public domain) behind the loader's fonts. The UI text is Adobe's Helvetica and Symbol
bitmaps from X11 (Copyright Adobe Systems and Digital Equipment Corporation, permissive licence in
`src/ui/COPYING-AdobeHelvetica.txt`); the meter's unit is IBM Plex Sans (SIL Open Font License 1.1,
`src/ui/OFL-IBMPlexSans.txt`); both are turned into C bitmaps by `tools/ui_fonts.py`. No OpenOSC firmware code is copied.
