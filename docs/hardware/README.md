# HDS25S hardware

Photos and notes from the owner's teardown (2026-11-29), taken while wiring a J-Link EDU to the debug headers.
Part markings below are read from the photos; anything identified only by its marking is marked *likely*
until checked with a datasheet or on the scope.

## Main board: HDS200-MAIN-V3.3.2

[`photos/main-board-digital.png`](photos/main-board-digital.png): digital section.

| Ref | Marking | Part |
|---|---|---|
| U1 | GD32F303VET6, GigaDevice, ARM | MCU: Cortex-M4, LQFP-100, 512 KB flash. 12.000 MHz crystal X2 beside it |
| U3 | EG4X20BG256 | Anlogic EAGLE FPGA, BGA-256; 10.000 MHz oscillator nearby |
| (beside U3) | GD P2235… (8-pin SOIC) | *likely* GigaDevice SPI flash, e.g. for the FPGA's configuration |
| U53 (below U3, [photo](photos/generator-dac.png)) | Ruimeng logo, MS9714 JCGCG6, 28-pin | Generator DAC: silkscreen labels D0, D5, D10 and CLK, length-matched traces to the FPGA, so a parallel DAC clocked by the FPGA. Datasheet (`vendor/MS9708-MS9714_Datasheet_V1.4.pdf`): 14-bit, 125 MS/s, AD9764 pinout (DB13-DB0 on pins 1-14, CLOCK pin 28) |
| U15 | blank top, pin-1 dot ([photo](photos/meter-section.png)); about 16 pins per side, so *likely* LQFP-64 | The multimeter chip (owner: a 20,000-count chipset). Talks to the MCU on USART1 at 9600 baud |
| U13 | `385-1.2`, TI, SOIC-8 | LM385-1.2, 1.235 V reference: *likely* the meter's ADC reference |
| U12 | SOIC-8, marking unreadable | unknown |
| U19 | SOT-23-6 | unknown |
| U36, U9, U43, U44, U46, U56 | UMW 1018 / 402, 4-pin SOP | *Likely* UMW's CPC1018-type solid-state relays: meter range/function switching, driven by the MCU's unexplained outputs (PB5-PB9, PD3, PD6). Not checked |

### Headers on the main board

| Header | Pads (as printed) | Belongs to |
|---|---|---|
| CO6, 6-pad, beside U3 ([photo](photos/fpga-jtag-header.png)) | GND, TMS, TCK, TDO, TDI, 3V (square pad, triangle marker) | *likely* the FPGA's JTAG (next to U3; no TRST or NRST). R62–R65 below it, *likely* series resistors. J-Link: TMS 7, TCK 9, TDI 5, TDO 13, GND 4; 3V open |
| CO2, 3-pad | RX, GND, TX | Internal UART (USART0, 115200). The ESP32-C3 BLE bridge is wired here; see the owner's bench notes, `hds25s/docs/protocol.md`, Internal UART |
| 8-pad (other photo) | 3V3, TRST, TDI, TMS, CLK, TDO, NRST, unlabelled | The GD32F303 (confirmed): SWD works on TMS/CLK, JTAG does not answer. See below |

[`photos/mcu-jtag-header.png`](photos/mcu-jtag-header.png): the 8-pad header, near the battery connector
(D5, U18, "Bat").

### USB-C power: charge only from USB-A (2026-11-30)

With a USB-C to USB-C cable from the Mac's hub the scope enumerated and worked, but the battery ran down
(83% to 67% in about 1.5 h on our firmware); on a USB-A to USB-C cable it charges at once (reading jumped to 88%,
the charger's ~0.1 V offset). *Likely* the USB-C socket lacks the 5.1 kΩ CC pull-downs, so a USB-C source never
switches on VBUS, and data still works because our firmware attaches without checking VBUS. Owner: use USB-A to
USB-C. Not yet confirmed with a USB meter (no current on C-to-C) or by finding the CC pads.

## Analog section

[`photos/analog-front-end.png`](photos/analog-front-end.png): beside the shield can.

| Ref | Marking | Part |
|---|---|---|
| U17 | 7905 | −5 V linear regulator (negative rail for the front end) |
| U31 and one lower down | RS8414 | Runic, *likely* a quad op-amp in the input path |
| U10 | MXT2088 | *likely* a dual 8-bit ADC, an AD9288-style part, one channel per scope input |
| U11, U39, Q22 | small SOT parts | not identified |

Test points labelled 4.27V, 3V3 and −0.5V are printed near these parts.

The probe compensation terminal gives a 3.3 V, 1 kHz square (3.36 Vpp measured) from power-on, whatever the generator
does: no MCU timer or GPIO makes it in stock, so *likely* an FPGA pin; firmware needs nothing for it (2026-12-02). It is ball E4, inverted on the
way (bench, 2026-12-20, HDS242S, 1X probe): E4 low gives 3.3 V, E4 high 0 V. The terminal falls within some 30 ns but rises only about 1.35 us after
E4 falls, then with a 1.5 us time constant: *likely* a saturating transistor with a pull-up.

## Connecting to the MCU (SWD)

The GD32F303 answers on **SWD only**; JTAG on the same header reads all zeroes. Three wires: SWDIO, SWCLK, GND.

![SWD wiring on the 8-pad header](photos/swd-wiring.jpg)

[`photos/swd-wiring.jpg`](photos/swd-wiring.jpg), drawn on the teardown photo by `tools/swd_wiring_image.py` (the browser
flasher's first install shows the same picture, `flasher/`). The board prints TMS as `JMS`.

| Header pad (top to bottom) | Raspberry Pi Debug Probe (D port) | RP2040-Zero, yapicoprobe (older debugprobe build) | J-Link 20-pin | Needed |
|---|---|---|---|---|
| 3V3 (square) | | | 1 (VTref) | do not connect (the probe has its own supply; J-Link: VTref, fixed 3.3 V mod) |
| TRST, TDI | | | 3, 5 | do not connect (JTAG only) |
| JMS (TMS) | SD (yellow) | GP13 (GP12) | 7 (SWDIO) | yes |
| CLK | SC (orange) | GP12 (GP11) | 9 (SWCLK) | yes |
| TDO | | | 13 | do not connect (JTAG only) |
| NRST | | | 15 | **do not connect**: low switches the scope off |
| unlabeled (bottom) | GND (black) | a GND pin (not GP10/GP14: see below; yapicoprobe's GP11 and GP14 stay unconnected) | 4–20 even | yes; GND (continuity checked by the owner, 2026-12-07) |

The J-Link table of the teardown, for reference:

| Header pad | J-Link pin | Needed |
|---|---|---|
| TMS | 7 (SWDIO) | yes |
| CLK | 9 (SWCLK) | yes |
| unlabelled (bottom) | 4–20 even (GND) | yes; GND (continuity checked 2026-12-07) |
| NRST | 15 (RESET) | optional: reset, or connect under reset if the firmware ever blocks SWD |
| 3V3 | 1 (VTref) | optional: this J-Link is modified to a fixed 3.3 V VTref |
| TRST, TDI, TDO | 3, 5, 13 | no (JTAG only) |

Diagram of the full wiring: <https://claude.ai/artifact/PuBsoz5ym6ds6SSbxFFy7G> (private link).

- The scope must be switched on. The VTarget reading comes from the J-Link's own 3.3 V, so it proves nothing.
- **Use 500 kHz for long reads.** At 2 MHz the flash dump failed at `0x08000080`; 1 MHz was fine for single
  reads; 500 kHz dumped all 512 KB in 15 s (34 KiB/s). With the RP2040-Zero on a real GND pin (2026-12-07), the
  browser flasher's backup (then in the panel; 512 KB read twice, from Node) passed twice each at 1, 2, 4 and 8 MHz, matching OpenOCD's dump:
  18.5 s, 11.0 s, 7.3 s, 7.1 s. With its ground on GP10 (an I/O pin driven low), every long read broke, at any clock.
- Memory reads go through the debug port and need no halt, and the scope kept running through them on the HDS25S. Don't
  count on it: see the next point.
- **The watchdog switches the scope off about 19 s after the core stops** (2026-12-19, HDS242S on stock V8.6.4, probe held
  by hand). Owon's bootloader starts FWDGT and only the firmware's main loop feeds it; its reset releases PA1, the power
  hold. OpenOCD sessions that never sent `halt` found the core halted (DHCSR `0xE000EDF0` = `0x00030003`), and the scope had gone off about 19 s after contact. With the watchdog fed it stayed on. So in any session, read-only
  ones too: set FWDGT_HOLD (`DBG_CTL0` `0xE0042004` bit 8; it holds the watchdog only while the core is halted) before any
  halt, write `0xAAAA` to `0x40003000` between long reads, and resume or core-reset the MCU at the end. All our tools do
  (`tools/re/swd_guard.tcl` for OpenOCD, `contact` in `flasher/src/swd/gd32.ts`; since 2026-12-19, *not yet run on the
  scope*), and so do the commands below. They leave a core halted only in an unfinished write, where running it would
  switch the scope off. `tools/re/mcuflash.py resume` starts a core some other session left halted. A scope that switches off
  while probed is therefore not always a wire on NRST. *Likely* cause (read in the source, not yet tested): yapicoprobe's
  RTT task, on by default, halts each newly detected target, then "runs" it only by pulsing nRESET, which we leave
  unconnected, so every fresh contact stops the core; its setting `rtt` = 0 turns that off.
- **Holding NRST low switches the scope off** (2026-11-29, connect-under-reset through the debugprobe). *Likely*
  the MCU holds its own power on through a GPIO latch, released in reset. Afterwards NRST reads 0 and SWD gets no
  reply until the power button is pressed. To reset while debugging, hold the power button through the reset, or
  find the latch pin (firmware analysis) and power the board another way. A replacement firmware must set that
  pin first thing at boot.

- **USB power does not keep the board on** (2026-11-29): with the app range erased, a watchdog reset left PA1
  low and the scope switched off on USB too. Recovery: hold the power key, run `tools/re/mcuflash.py hold-power`
  (halts the MCU, drives PA1 high), release the key.
- **Writing the MCU flash** (`tools/re/mcuflash.py`): `selftest` programs and erases one blank page through the FMC
  registers with the firmware merely halted, then resumes it. `restore-app IMAGE` rewrote and verified the whole
  app range from `gd32f303-flash-a.bin` (2026-11-29). It uses OpenOCD's `stm32f1x` flash driver, which works on
  this GD32 (device ID `0x414`; ignore "flash size failed", it assumes 512 KB correctly). Before running the
  flash algorithm it does a core-only reset (`vectreset`, GPIO untouched) and drives PA1 high: the first try
  merely halted the stock firmware, an interrupt then ran into the just-erased app, the algorithm timed out and
  the watchdog reset switched the scope off.

Debug probes that work on this header (both SWD, 500 kHz):

| Probe | OpenOCD interface | Reset |
|---|---|---|
| J-Link EDU V11 (fixed 3.3 V VTref mod) | `-f interface/jlink.cfg` | pin 15 |
| RP2040-Zero, yapicoprobe (owner's probes since 2026-12-09) | `-f interface/cmsis-dap.cfg` | GP14, not connected; SWCLK GP12, SWDIO GP13 |
| RP2040-Zero, owner's older debugprobe build `27b4d0e` (`waveshare_rp2040_zero`) | `-f interface/cmsis-dap.cfg` | GP13; SWCLK GP11, SWDIO GP12, GND a real GND pin: GP10/GP14 driven low garbled long reads (2026-12-07) |

OpenOCD 0.12.0 (Homebrew `open-ocd`), run from the repo root:

    openocd -f interface/jlink.cfg -c "transport select swd" -c "adapter speed 500" \
      -c "swd newdap chip cpu -enable" -c "dap create chip.dap -chain-position chip.cpu" \
      -c "target create chip.cpu cortex_m -dap chip.dap" -c "gdb_port disabled" \
      -c "tcl_port disabled" -c "telnet_port disabled" -f tools/re/swd_guard.tcl -c init -c contact \
      -c "reading {dump_image out/firmware/gd32f303-flash.bin 0x08000000 0x80000}" -c let_go -c shutdown

`contact` holds the watchdog, `reading` lets the core run on if the read fails, `let_go` does so at the end. Swap the
`dump_image` for `mdw <addr> [count]` to read single words. The guard works by itself, without a tool of ours to set anything for it
(`test_swd_guard.py` `GuardAlone`), on either board; a 1 MB MCU's flash is `0x100000` long.

## FPGA JTAG (CO6), 2026-11-29

J-Link wired as in the diagram (TMS 7, TCK 9, TDI 5, TDO 13, GND 4; 3V open), scope on. OpenOCD autoprobe
finds one device, the same at 1 MHz and 200 kHz:

    openocd -f interface/jlink.cfg -c "transport select jtag" -c "adapter speed 1000" -c init -c scan_chain -c shutdown

| Field | Value | Meaning |
|---|---|---|
| IDCODE | `0x00014C35` | manufacturer `0x61A` = Anlogic (OpenOCD's table says "YIREN") |
| Part | `0x0014` | Eagle 20 family: openFPGALoader lists EG4S20 as `0x0A014C35`, EG4D20 as `0x04014C35`; `0x00` in the top byte is *likely* the EG4X20 (matches the marking), not in its table |
| IR length | 8 (openFPGALoader, for EG4) | OpenOCD's autoprobe guessed 2. With `-irlen 8` IR capture reads `0xFF`, not the usual `…01`: *likely* Anlogic's own capture value |

The MCU is unaffected by this header: the debugprobe stayed on the MCU's SWD at the same time.

## Firmware backup, 2026-11-29

In `out/firmware/` (git-ignored: Owon's firmware stays out of git). Firmware reports `V8.8.0`, model
`HDS2-25-2S_1`, matching `*IDN?` over USB.

| File | Range | SHA-256 |
|---|---|---|
| `gd32f303-flash-a.bin`, `-b.bin` (two reads, identical) | `0x08000000`, 512 KB | `5e1537454bf28a8221577919a8d6d9a8f3f253eca86f72392e0420f04867997d` |
| `gd32f303-optbytes.bin` | `0x1FFFF800`, 16 B | `639f516bcf4cef4efe1ac4c1353b0c79d332c378f1d2cf6ba7f3f2c65e857f91` |

| `dataflash.bin` (two passes, identical) | SPI0 data flash, drive `1:`, 8 MB | `5f8529c8be816fe305589ee970d45acb1bc2bdafe81a9243ed3fba3cc61cf738` |

| `fpgaflash.bin` (two passes, identical) | SPI1 FPGA configuration flash, 2 MB | `1dc9e1ecdb9c3d46814ec2c7bfb5fd6d077f6924db2ef7db631b8184500695b6` |

- A new unit: `tools/re/backup.py` makes all of these files in one go, into `out/backup/<unique ID>/`; the browser flasher's
  **Back up** saves the same files as a `.zip` ([web-flasher.md](../web-flasher.md)).
- Both SPI flashes are read by `tools/re/spiflash.py dump spi0|spi1` (debugprobe, 500 kHz SWD). It freezes the
  watchdog (`FWDGT_HOLD`), halts the MCU, drives PA1 (power hold) high, runs `tools/re/spi_xfer.S` from RAM in 32 KB
  chunks, reads the chip twice (size from the JEDEC ID), then (after a failure too) resets the core: the scope reboots. About 26 KB/s.
  (The backups above were made by its read-only predecessor, `spiflash_dump.py`.)
- **Data-flash write-back proven** (2026-11-29): `tools/re/spiflash.py selftest` checked sector `0x7FF000` blank in
  the backup and on the chip, programmed a 256-byte page, read it back, erased the sector and checked it blank.
  Commands used: WREN `06`, page program `02`, sector erase `20`, status `05`. That tool only reads the FPGA flash; the main image writes it ([gateware.md](../gateware.md)).
- Data flash (SPI0, CS PA4): JEDEC `C8 40 17`, GigaDevice 64 Mbit (the firmware analysis expected Macronix
  `C2 20 17`). 1743 of 2048 4 KB blocks blank; FAT entries include `TABLE.BIN` (*likely* calibration) and
  `WPSETT~1.DAT`.
- **Our region** (C1, 2026-11-30): `0x700000`-`0x7FFFFF` of this chip is ours (superblock `0x700000`, settings ring
  `0x701000`-`0x710FFF`, screenshots, references; [internals.md](../internals.md#settings-storage)). Stock's FAT volume
  nominally spans the chip but holds 8 KB below `0x48000` (old bytes in free clusters up to `0x16EFFF`); the owner gave
  `0x100000`-`0x6FFFFF` to logs on 2026-12-03 (used: `0x200000`-`0x6FFFFF`), and below `0x100000` is never written.
  `:DEBug:DFLASH?` shows the chip's state. SPI0 runs at PCLK2/4 (30 MHz with 120 MHz; 15 MHz at /8 until 2026-11-30, `-DDATAFLASH_SCK_DIV=8`).
- FPGA flash (SPI1, CS PB12, the "GD" part beside U3): JEDEC `C8 40 15`, GigaDevice 16 Mbit. Read with the FPGA
  running, as the stock app does: the tool sets PB12-15 up and restores them. Bitstream at offset `0x20` after
  `FF` padding: sync `CC 55 AA 33`, then `F0 00 00 06 00 01 4C 35` (the FPGA's IDCODE), ending at `0xB5425`
  (about 726 KB); the rest is blank.
- Option bytes: `A5 5A FF FF …`: SPC `0xA5` (no read protection), no write protection.
- The image runs to the end of flash; 24 of its 1 KB blocks are all `0xFF`.
- Strings in it include `HDS200`, `1:/HDS2XX.bmp`, `1:/HDS200.upp` (the `1:` drive is *likely* the external flash).

### Results, 2026-11-29 (scope on, 8-pad header wired)

- **JTAG: no reply** ("all zeroes"), at 1 MHz and 100 kHz. *Likely* cause: the firmware turns JTAG off and keeps
  SWD, freeing TDI/TDO/TRST as GPIO (common on GD32/STM32F1); not yet checked by reading the remap register.
- **SWD works** (TMS = SWDIO, CLK = SWCLK, GND), 1 MHz, without halting the firmware:

| Read | Value | Meaning |
|---|---|---|
| SW-DP DPIDR | `0x2BA01477` | Arm Cortex-M3/M4 debug port |
| Core | Cortex-M4 r0p1, 6 breakpoints, 4 watchpoints | |
| ROM table designer | `0x3D1` | GigaDevice: confirms U1 is the GD32F303 |
| DBGMCU_IDCODE `0xE0042000` | `0x21040414` | device ID `0x414` (high density) |
| Flash size `0x1FFFF7E0` | `0x0200` | 512 KB, as for a VET6 |
| Unique ID `0x1FFFF7E8` | three words | per unit; the USB serial, not recorded here |
| FMC_OBSTAT `0x4002201C` | `0x03FFFFFC` | SPC bit clear: **no read protection** |
| Flash `0x08000000` | `2000FA68 08000145 …` | vector table readable: initial SP, reset handler |

Read-only command used (the guard, `contact` and `let_go` added since, for the watchdog):

    openocd -f interface/jlink.cfg -c "transport select swd" -c "adapter speed 1000" \
      -c "swd newdap chip cpu -enable" -c "dap create chip.dap -chain-position chip.cpu" \
      -c "target create chip.cpu cortex_m -dap chip.dap" -f tools/re/swd_guard.tcl -c init -c contact \
      -c "reading {dap info}" -c "reading {mdw 0xE0042000}" -c let_go -c shutdown
