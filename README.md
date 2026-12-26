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

Open-source replacement firmware for Owon's HDS25, HDS242 and HDS272 (with or without the generator, S): handheld
oscilloscopes with a multimeter (GD32F303VET6 MCU, Anlogic EG4X20 FPGA). It replaces Owon's application and leaves Owon's bootloader and the unit's
calibration untouched. It also has its own FPGA design, [custom gateware](#custom-fpga-gateware) in place of Owon's (in development, released since 0.21.0). Its UI and SCPI commands follow [OpenOSC](https://github.com/bve/OpenOSC) (ZOYI ZT703S/ZT706S);
the hardware is too different to fork it.

**Status:** the firmware is developed and tested on an HDS25S (board HDS200-MAIN-V3.3.2, stock V8.8.0) and runs on an HDS242S;
the gateware is tested on the HDS242S only. The HDS272 and the models without the S share the firmware and
the FPGA image and are prepared, untested. The 100 and 200 MHz models (HDS2102, HDS2202) have another ADC: FreeHDS
refuses to install on them ([docs/models.md](docs/models.md)). Open checks: [docs/todo.md](docs/todo.md).

> [!WARNING]
> **FreeHDS is in active development.** Use the stock firmware if you need its established operation.
>
> **I take no responsibility for bricked or damaged devices.** You install this firmware entirely
> at your own risk.

> [!IMPORTANT]
> **Going back to stock needs your own backup.** Owon publishes no firmware file for the HDS25S, and FreeHDS can't hand
> Owon's packages for the other models to their updater ([docs/models.md](docs/models.md)), so the only way back
> is the full flash backup you take over SWD before the first install (a debug probe and the case open; see
> [Install, update, restore](#install-update-restore)). FreeHDS never writes Owon's bootloader or the unit's
> per-unit record (serial, calibration).

| | |
|---|---|
| ![Scope with UART decode](docs/images/scope-decode.png) | ![Meter](docs/images/meter.png) |
| ![Generator](docs/images/gen.png) | ![Settings menu](docs/images/menu-root.png) |

*(Screenshots of an HDS242S with FreeHDS 0.26.0; the scope screen with Thin trace on.)*

## Custom FPGA gateware

Releases up to 0.20 ran on Owon's closed FPGA design. FreeHDS now has its own for the same chip, written from scratch in Verilog
([`gateware/`](gateware/)). **Status: in development, released since 0.21.0; tested on an HDS242S, untested on the
HDS25S.** Run on an HDS242S on 2026-12-20:

- **Records:** up to 65,536 samples with one channel and 32,768 each with two, against 8,000 each
- **Triggers:** pulse width, runt, window, slope, timeout and Nth edge beside the edge (rising, falling or either), holdoff up to 1 s, noise reject and low-frequency reject
- **High resolution:** averages neighbouring samples for less noise, and since 0.26.0 filters out most of the false signals that sampling makes of faster ones
- **Captures:** up to 7,500 a second, all of them on the screen; persistence keeps what the trace has reached until you clear it
- **Install:** by the scope itself, without opening the case again. Owon's design stays in the FPGA's flash as a fallback, and
  Settings > System > FPGA image > Restore Stock brings it back

- **Averaging** (2x to 32x) and **segmented memory** (2 to 200 records of one trigger each)
- **UART trigger** (from 0.24.0): on a byte, the Nth after a pause, a start or stop bit, a parity or framing error
- **I2C trigger** (from 0.26.0): on a START or STOP, an address, a data byte or a missing acknowledge
- **Thin trace** (from 0.25.0): one pixel instead of three, the default since 0.26.0

![Owon's FPGA design and FreeHDS's compared](docs/images/gateware-vs-stock.svg)

Details: [docs/gateware.md](docs/gateware.md) (overview, install), [docs/gateware-design.md](docs/gateware-design.md) (structure),
[docs/gateware-bench.md](docs/gateware-bench.md) (tests on the scope), [docs/gateware-plan.md](docs/gateware-plan.md) (what is next).

## Features

With Owon's FPGA design, as released:

- **Scope:** 5 ns-10 s/div, two channels at 10 mV-10 V/div, DC/AC/GND coupling, 20 MHz limit, edge trigger, peak detect,
  roll, cursors, measurements (a 7-digit hardware counter among them), Auto Setup, self calibration; UART, RS-232, RS-485, LIN, CAN and CAN FD, Modbus RTU, 1-Wire, I2C, SPI, MDIO, IR remotes (NEC, RC-5, RC-6) and WS2812 LEDs
  decode. OpenOSC's key scheme.
- **Meter:** voltage, current, resistance, continuity, diode, capacitance, frequency; hold, auto hold, relative,
  min/max/average, a trend from 10 s to 1 h, a 4-20 mA loop view, amperes from a current clamp, a limit alarm. Current is never selected unasked.
- **Generator** (the S models): every shape to 25 MHz (above a few MHz square, pulse, ramp and triangle lose their form); the output always starts off.
- **Connectivity:** OpenOSC's SCPI over USB (also a read-only drive with screenshots and a serial port, for zoyi_gui)
  and over BLE through an ESP32-C3 inside the case. Every setting has a command. Fyfar's
  [OpenOSC Panel](https://github.com/Fyfar/openosc-panel) works with it as built from the fork
  [jlpoltrack/openosc-panel](https://github.com/jlpoltrack/openosc-panel) ([docs/panel.md](docs/panel.md)).
- **Everyday:** settings kept over power-off, dim, auto off and wake on activity, 20 screenshots in flash (Save key).
- **Safe updates:** a resident loader in two slots; an update cut short leaves the loader in charge, and a rerun finishes it.

## How it works

The FPGA acquires, triggers and draws the trace, with Owon's bitstream or [our gateware](#custom-fpga-gateware); the firmware sees at boot which
one runs, drives its registers and draws everything else into the 320x240 frame. Flash ([details](docs/loader-and-updates.md)):

| Address | Contents |
|---|---|
| `0x08000000` | Owon's bootloader (never written) |
| `0x0800C800` | Stage 0 (1.3 KB) |
| `0x0800D000` | Main image (336 KB of 382 KB) |
| `0x0806C800` | Loader slots A and B (32 KB each, the loader 23 KB), then the commit record |
| `0x0807D000` | Owon's per-unit pages: serial, calibration (never written) |

(A newer HDS242S with a 1 MB MCU has [other addresses](docs/models.md#the-1-mb-boards); the same `app.bin` serves it.)

Settings and screenshots live in the SPI data flash, above stock's 7 MB volume.

## Install, update, restore

The first install needs a debug probe (an RP2040 with debugprobe, or a J-Link) on the SWD pads: back up, then write the
install image ([wiring and backups](docs/hardware/README.md)):

    cmake -S . -B build && cmake --build build         # CMake 3.25+, Arm GNU Toolchain 15.3.Rel2
    tools/re/mcuflash.py write-app build/install.bin   # install-1mb.bin on a 1 MB MCU

Or from Chrome or Edge without Python or downloads: the browser flasher (https://jlpoltrack.github.io/FreeHDS/;
`flasher/`, [docs/web-flasher.md](docs/web-flasher.md)) carries the latest release, installs it with a CMSIS-DAP probe
(backup first, restore from it) and updates over USB, the FPGA image too.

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
- Gateware: [docs/gateware.md](docs/gateware.md), its [design](docs/gateware-design.md), [registers](docs/gateware-registers.md),
  [firmware side](docs/gateware-firmware.md) and [bench log](docs/gateware-bench.md)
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
