# The BLE bridge on the HDS242S V12

Upstream's bridge (`bridge/`, [docs/bridge-ota.md](../../docs/bridge-ota.md)) runs unchanged on an ESP32-C3 for this board.
State on 2026-12-20: **flashed and booting, not yet wired to the scope**; no BLE connection has been made.

## What was done

- Board: ESP32-C3 rev 0.4, 4 MB embedded flash, Secure Boot and flash encryption off. Its old flash was read out and checked
  first; that copy stays out of git (it may hold Wi-Fi credentials).
- Built at `1b7ea61` with ESP-IDF v6.1.1 for esp32c3: `ble_bridge.bin`, 575,856 bytes, no compiler warnings. No setting
  differs from `bridge/sdkconfig.defaults`. The four host tests in `bridge/test/` pass.
- Whole flash erased, then bootloader, partition table, OTA data and app written; `verify-flash` matched all four.
- Boot log: app from `ota_0`, `scope TX 0; with pull-up 1, pull-down 0` (nothing connected), `advertising as HDS25S`.

## Build without zsh

`tools/idf.sh` is a zsh script. In bash, with ESP-IDF v6.1.1 installed (`./install.sh esp32c3`), from the repo root:

    . /path/to/esp-idf/export.sh
    idf.py -C bridge -B /path/to/build -D SDKCONFIG=/path/to/build/sdkconfig build
    idf.py -C bridge -B /path/to/build -D SDKCONFIG=/path/to/build/sdkconfig -p /dev/ttyACM0 flash

The J-Link and the scope can be `ttyACM` ports too: pick the C3 by its name in `/dev/serial/by-id/`.

**The C3 leaves USB about 1 s after it starts with no scope connected.** That is its deep sleep, not a fault: GPIO4 reads
low, so it takes the scope for switched off. To flash it again, hold BOOT while plugging it in.

## Wiring

| Scope | MCU pin (LQFP100) | C3 |
|---|---|---|
| USART0 TX | PA9, pin 68 | GPIO4 (its RX) |
| USART0 RX | PA10, pin 69 | GPIO3 (its TX) |
| GND | | GND |

1.5 Mbaud, 3.3 V levels. On the V12 board, with the GD32's marking upright, pins 68 and 69 are the 8th and 7th from the
left in the top row. The count fits the photo: pins 63-67 have no traces, and 68 and 69 leave side by side towards the
display connector `CO3` and go under it.

**Open: the solder pads.** The HDS25S has them on `CO2` (RX, GND, TX). No photo of the V12 board shows `CO2` yet; look beyond
`CO3`, on the side away from the FPGA, and check each pad for continuity to its MCU pin before soldering.

Power: from the PC's USB for bench tests. Inside the case feed the board's 5V pin, never 3V3 (`AGENTS.md`). The V12 board has a
test point marked `5V`; whether it is live on battery has not been measured.

## Next

1. Find the pads, wire TX, RX and GND, and check that the C3 stays awake with the scope on.
2. `tools/host/hds.py --ble status`, then `tools/c3update.py --version` and `--stats`.
3. A FreeHDS update over BLE (`FREEHDS_BOARD=HDS242S_V12 tools/oscupdate.py --ble`) only after both work.
