# An I2C bus for the bench, from an RP2040 debug probe

A program for a Waveshare RP2040-Zero that serves as a debug probe ([yapicoprobe](https://github.com/rgrr/yapicoprobe)). It plays a whole
I2C bus, the master's and the target's side, on the probe's own two leads, to test the scope's I2C trigger and decoder without an I2C device.
The test itself is `tools/host/i2cbench.py`; its `--target-off` says that the step below is done.

**It runs from RAM.** The probe's firmware in the flash is never touched, and is back after unplugging. The build fails if the image has
anything in the flash's address range (`check_ram.py`).

## Before connecting: take the debug target off

**The leads for SWCLK and SWDIO are driven push-pull at 3.3 V.** Unplug them from any debug target first.

| Board | Probe's name | Carries | Scope |
|---|---|---|---|
| GP13 | SWDIO | SDA | CH1's tip, probe at 10X |
| GP12 | SWCLK | SCL | CH2's tip, probe at 10X |
| GND | GND | ground | both ground clips |

The pins are inputs with the RP2040's weak pull-ups (50 to 80 kOhm) until `run` or `once`, and again after `stop`, after `once`'s one transaction, and
when the serial port is closed, the computer sleeps or USB is unplugged. Nothing else is driven but the board's LED: blue for inputs, green while
the lines are driven. The two pins are defined in `pins.h`.

## Build

It needs the [pico-sdk](https://github.com/raspberrypi/pico-sdk) 2.3.1 with its tinyusb submodule, outside this repo, and this repo's ARM compiler
([development.md](../../docs/development.md#build)). For the `.uf2` the SDK uses picotool: one installed (2.3.0 or later), or else it downloads and builds its own.

    git clone --depth 1 --branch 2.3.1 https://github.com/raspberrypi/pico-sdk ../../SDKs/pico-sdk
    git -C ../../SDKs/pico-sdk submodule update --init --depth 1 lib/tinyusb
    export PICO_SDK_PATH=$PWD/../../SDKs/pico-sdk
    cmake -S bench/i2c-source -B build/i2c-source -DCMAKE_BUILD_TYPE=MinSizeRel     # another compiler first on PATH: PICO_TOOLCHAIN_PATH=<its bin folder>
    cmake --build build/i2c-source

## Load, and the way back

    picotool reboot -u --vid 0x2e8a --pid 0x000c -f      # the probe (yapicoprobe 2.2.8 or later) into BOOTSEL; or plug it in with BOOT held
    picotool load -x build/i2c-source/i2c_source.uf2     # into RAM, and start

With two probes plugged in, unplug the other one first. The board then shows up as a serial port, USB product "FreeHDS I2C source" (2E8A:000A).

**Back to the probe:** the command `leave`, or unplug the board and plug it in again.

## Commands

Text lines over the serial port, at any baud rate but 1200: opening the port at that one reboots the board into BOOTSEL (the pico-sdk's way to load
another program). Every reply ends in a line that begins with `ok` or `error`. Settings are taken only while it is stopped.

| Command | Does |
|---|---|
| `id` | name, version, pins, clock |
| `status` | state, settings, both pins' levels as read (`scl` is GP12, `sda` GP13, also when swapped), `count` and `last` |
| `speed <Hz>` | 10000 to 3400000; `status` gives the speed as sent, `actual` |
| `mode pushpull\|opendrain` | open drain, on the internal pull-ups, makes slow edges; to 100 kHz only |
| `swap on\|off` | SDA on GP12 and SCL on GP13, so that no lead has to move |
| `pause <us>` | both lines high after each transaction, 0 to 100000 (1000 at first); at least that |
| `list`, `script <name> [n]` | the ready scripts; `write` and `read` take a number of bytes, 1 to 32 |
| `send <text>` | a script of your own, below |
| `run`, `once`, `stop` | over and over, one transaction, stop after the one under way |
| `leave` | back to the probe's firmware |
| `help` | this in short |

`count` is the number of transactions sent whole since the script was set, `last` the exact content of the last one.

**A script** is written as the scope's decoder shows it (`DEC:DATA?`): `send S50W+ 12+ S50R+ 34-P` is a START, address 50 to write, acknowledged,
the byte 12, a repeated START, address 50 to read, the byte 34, not acknowledged, and a STOP. Up to 64 bytes, all in hex, and besides:

| Text | Means |
|---|---|
| `#+` | a byte that counts up: `count`'s low byte before the transaction |
| `~20` | SCL held low 20 us longer before the next byte (a stretched clock), 1 to 10000; a space after it |
| `^D`, `^C` | a 29 ns spike in the next byte's third bit: on SDA while SCL is high, on SCL while it is low |
| `12/4` | only the first 4 bits of 12, no acknowledge; START or STOP must follow |
| `U41` | no I2C: a UART frame (8N1) on SDA at the speed set, outside a transaction |

`S7AW+ A5+ 5A+P` is a write to the 10-bit address 2A5 (its first byte is `11110`, the two high bits and the write bit).

## How it works

`pattern.c` turns a script into steps of both lines' levels and a time; DMA feeds them to a PIO program (`bus.pio`) that needs no processor, so the
times are exact to its clock. That is 102 MHz: a whole number of clocks a bit at 10, 100 and 400 kHz, 1 and 3.4 MHz, inside the RP2040's rating.
Between transactions the lines rest high, and only there the processor's work shows, as a slightly longer pause. `pattern.c` and `command.c` know no
hardware: `tests/test_i2c_source.c` reads every script back with the scope's own decoder (`src/decode/i2c.c`).
