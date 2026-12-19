# FreeHDS on the HDS242S V12 board: what differs from the HDS25S (V8)

Step 1 of the port, 2026-12-19. Sources: the owner's SWD dumps of an HDS242S (PCB V2.0, stock V12.1.0,
GD32F303VGT6), static analysis, and `hds242s/tools/v12emu.py` (FreeHDS's `tools/re/fpgaemu.py` with the V12
addresses) booting the stock V12.1 app to its first LCD frames. FreeHDS's V8 facts are from `docs/re/`.

## The same (FreeHDS's code applies as it is)

| Area | Evidence |
|---|---|
| FPGA bus | EXMC, register = `0x60000000 + (n << 17)`; the same seven accessors (r16s, r32, r16, w16, w32, w48) at `0x08016EEE`-`0x08016F80` |
| FPGA register index table | V12 `0x0804DC7C`, 201 entries: identical to V4.7.1 (and to every V8 entry FreeHDS documents) except entry `0xC6` (see below) |
| Boot sequence | reg `0x49` == 1, `0xB8` = 1, acquisition and trigger setup, generator table (`0x84` x 8192), palette `0xC0`-`0xCD`, frames through `0x01`/`0x02`; every register the V12 boot writes (103) is one FreeHDS documents |
| LCD panel setup | the same 48 `(register << 8) | value` pairs as FreeHDS's `panel_setup[]`, panel type from record `+0x7C` = 1 |
| MCU pins | every pin the V12 boot configures matches FreeHDS's map: EXMC (PD/PE), USART0 PA9/10, meter USART1 PA2/3 and lines PB5-8, PD3, PD6, SPI0 PA4-7 (data flash), SPI1 PB12-15 (FPGA flash), PA1 power hold, PA0 power key, PB0 charger, PB1 USB pull-up, PB9 key light, key matrix PC0-2, PC13-15, PE0-1 |
| Clock, watchdog | 12 MHz crystal, the bootloader starts FWDGT; never SYSRESETREQ (PA1 drops) |
| Model string | record `+0x3C` = `HDS242S_1`: already in `mcuflash.py`'s `MODEL_RE` |

## Different (the port must change these)

| Area | HDS25S V8 (FreeHDS today) | HDS242S V12 | Change |
|---|---|---|---|
| MCU | GD32F303VET6, 512 KB flash, 64 KB RAM | GD32F303VGT6, 1 MB, 96 KB | linker scripts, `layout.h` |
| Where the bootloader jumps | `0x0800C800` (stage 0) | `0x0800D000` (bootloader literals `0x08000D7A`-`0x08000DAA`) | stage 0 moves to `0x0800D000`, main image after it |
| Bootloader | Owon V8, `0x08000000`-`0x0800C7FF` | new code base, `0x08000000`-`0x080087FF` (rest of the first 52 KB erased) | protected range stays `0x08000000`-`0x0800CFFF` |
| Upgrade flag / CRC page | `0x0807D000` | `0x080FC000` | `flash_policy.c`, `mcuflash.py` guards |
| Unit record (`CAL_REC`) | `0x0807D800` | `0x080FD000` (calibration up to `0x080FFFFF`) | `cal.h` `REC_BASE`, `vfat.h`, `usb_files.h` |
| LCD panel bridge register | `0xFC` | `0xFD` (table entry `0xC6`) | `fpga_regs.h` `FPGA_PANEL` per board |
| ADC (marking) | MXT2088 | MXT2144 | check V/div codes and gain in the step 3 sweeps |
| FPGA image | V8 image | 742 437 bytes, its own content | FreeHDS never writes the FPGA flash: nothing to do |

## Suggested V12 layout (for step 2)

| Address | Contents |
|---|---|
| `0x08000000`-`0x0800CFFF` | Owon's bootloader (never written) |
| `0x0800D000` | stage 0 (one page) |
| `0x0800D800` | main image |
| ... `0x080FB800` | loader slots A and B, commit page just below `0x080FC000` |
| `0x080FC000`-`0x080FFFFF` | Owon's flag page, unit record and calibration (never written) |
