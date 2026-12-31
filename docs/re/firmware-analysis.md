# HDS25S MCU firmware analysis (V8.8.0)

Static analysis of the GD32F303VET6 flash dump `out/firmware/gd32f303-flash-a.bin` (512 KB, read over SWD on
2026-11-29; see [`hardware/README.md`](../hardware/README.md)). Groundwork for an open replacement firmware. No
hardware was touched and no command below was sent to the scope. Addresses are absolute (flash base
`0x08000000`). Anything marked *likely* is inferred, and the note beside it says what would confirm it.

Owon's firmware stays out of git: this file cites addresses, constants and names only.

## Tools

Scripts in `tools/re/`; bulk output goes to `out/firmware/` (git-ignored).

| Script | Does |
|---|---|
| `fwscan.py strings \| vectors \| periph \| xref \| rwinit` | Strings with addresses, vector tables, peripheral-looking words, who loads a constant, unpack Keil-compressed RW data |
| `fwdis.py` (`uv run --with capstone python tools/re/fwdis.py -o out/firmware/flash-a.dis.txt`) | Linear Thumb-2 disassembly; literal loads show the value, string or peripheral register |
| `fwfuncs.py LISTING [--grep RE] [--callers ADDR]` | Per-function summary (peripherals, strings, callees); call sites with their r0-r3 constants |
| `fwscpi.py LISTING --bin DUMP` | Rebuilds the SCPI command tree from the registration calls |

## Image layout

| Range | Contents |
|---|---|
| `08000000`-`08008003` | **Bootloader** ("IAP"), 32 KB. Vector table at `08000000`; code/RO to `08007BAC`, then compressed RW init data |
| `08008004`-`0800C7FF` | Erased (`FF`) |
| `0800C800`-`0807B75F` | **Application** ("OS"), about 452 KB. Vector table at `0800C800` (SP `2000FD58`, reset `0800C945`); RO to `0807B484`, then compressed RW init data |
| `0807B760`-`0807CFFF` | Erased |
| `0807D000`-`0807D7FF` | 2 KB page: upgrade parameters (12 bytes used: `135FC55C 00000000 00000000`) |
| `0807D800`-`0807DE73` | 2 KB pages: the "TXT" record, 0x674 bytes in V8 (0x72C in V3.3.3, V6.1.0 and V7.1.1) (model, serial, vendor, then tables, *likely* calibration; see Storage) |
| `0807DE74`-`0807FFFF` | RAM spill (review, 2026-11-29): the calibration save `0803F868` programs 10 KB from RAM up to `0x08080000`. From `0807E55A` it holds the top 42 rows of the stock frame buffer (`20002B8A`, 320 px wide, 4 bpp, 160 bytes per row). Keep it: it is rewritten with the record |

Boot flow:

1. The bootloader sets VTOR to `08000000`, makes PA1 (power hold) an output (`08004210`; it drives it high only
   in upgrade mode, `08004318`; the app sets it at `0803E57C`, per the review), and reads the upgrade parameters
   at `0807D000`.
   **It starts the watchdog** before every jump to the app (`08003DD4`, called at `080042DE`): IRC40K, prescaler
   /256, reload 3000 (about 19 s), then `0xCCCC` at `08003DC4` (checked 2026-11-29). The app only reloads it.
2. If `updata_flag` (word +8) is 1, it enters "usb downloader mode": it mounts FAT drive `1:`, opens
   `1:/Scope.upp`, upgrades, clears the flag and goes on.
3. Otherwise it jumps to the application (`bsp_iap.c`, "Jump to os"). PA0 (power key) only powers off; no key
   enters upgrade mode (review). Install details: [`install-recovery.md`](../install-recovery.md).
4. The jump checks only that the app's first word looks like a stack pointer in SRAM (ST IAP pattern). There is no
   CRC check at boot.
5. The application's `main` (`0803C5E8`) sets VTOR to `0800C800`.

Word +12 of the upgrade parameters is *likely* a legacy serial number. In the range 1e7 to 3.5e8, the bootloader
copies it as decimal text into the `0807D800` record and sets the word to `FFFFFFFF`. This unit has
`FFFFFFFF`, so it was already moved.

## Toolchain and structure

- **Keil MDK, ARM Compiler 5** (*likely* v5, not armclang):
  - `__main` and `__scatterload` sit right after the vector table, with a 16-byte region table at `0807B464`
    (app) and `08007B8C` (bootloader).
  - RW data is compressed with ARM's `__decompress` (app `0800DCEA`).
  - There are no `movw`/`movt` pairs at all; armclang normally uses them for 32-bit constants.
  - Source paths look like `..\User\multimeter.c` and `..\User\src\osc\src\Acquisition.c`.
  - The code looks unoptimised (-O0-like: every global is reloaded from its literal), which makes it easy to read.
- **GigaDevice GD32F30x standard peripheral library.** Peripheral bases are passed as arguments (`gpio_init` at
  `0803B0DC`, `gpio_bit_set` `0803B0D8`, `gpio_bit_reset` `0803B0D4`, `nvic_vector_table_set` `0803D488`,
  `exmc_norsram_init` `080368CC`, FMC routines around `08037F42`-`08038230`). The bootloader links its own copies.
- **No RTOS.** PendSV and SVC are empty, and SysTick (`0801FE02` → `0802FA64`) only counts software timers down.
  The app is a superloop in `main`.
- **FPU in use**: hard-float code (several thousand VFP instructions).
- **FatFs** with FAT12/16/32 and `f_mkfs` (`MSDOS5.0`, `NO NAME    FAT32`); `diskio.c` and `file.c` are Owon's.
- **USB: GD32 USBD firmware library** (FS device on `0x40005C00`, IRQ 20 `USBD_LP_CAN0_RX0`). These configurations
  are in the RW data:

  | Image | VID:PID | Interface | Use |
  |---|---|---|---|
  | App | `5345:1234` | Class 5, bulk EP `0x81`/`0x01`, 64 B | The SCPI link. A leftover HID class descriptor shows it was adapted from GD's custom-HID example |
  | App | `28E9:0285` (GigaDevice) | Mass storage (BOT/SCSI, EP `0x81`/`0x02`), inquiry "GD32 / Nand Flash / 1.00" | *Likely* exposes drive `1:` to a PC, for copying the `.upp` package and saved images. Device descriptor `08063CC8`; the mode switch is in "USB mode" below |
  | Bootloader | `5345:1234` | HID (class 3, report descriptor 0x5F bytes) | *Likely* a PC-tool downloader. Not traced |

- **SCPI parser: Owon's own** (`SCPI.c`), not j123b567/scpi-parser:
  - `SCPI_AddHook(parent, name, set_fn, query_fn)` at `08028090` returns a node from a pool of 124 nodes
    (`20000DAC`).
  - All 122 registrations are in one function at `0801D634`.
  - Arguments are matched against keyword lists that end in `"end"` (`080464A4`-`080465E0`).
  - Star commands are checked separately (`0801E380`).
- **Debug output:** the `printf`-style `"%s(%d): ..."` log calls go to an empty function in both images (`08001148`
  and `08021D50` are `bx lr`), so release builds print nothing. A working printf (`08021D52`, `0804211C`) sends to
  **USART0**.
  - USART0's putchar (`08021CDC`) sends `\r` before every `\n`, and its string routine stops at a NUL. That
    explains the `\r\n` and the cut binary replies on the UART in the owner's bench notes, `hds25s/docs/protocol.md`.
  - ITM/SWO is not used.

## Peripherals and pins

Used: GPIOA-E, EXMC (NOR/SRAM bank 0, region 0), SPI0, SPI1, USART0, USART1, USBD, ADC0, FMC, FWDGT, PMU, RCU.
**Not used anywhere: any TIMER, DMA, DAC, AFIO, I2C, SDIO.** All timing, acquisition and the signal generator
are therefore in the FPGA.

GD32 `gpio_init` modes: `0x18` AF push-pull, `0x04` floating input, `0x10` push-pull out, `0x14` open-drain
out, `0x48` pull-up in, `0x28` pull-down in, `0x00` analog.

| Pins | Set up as | Function |
|---|---|---|
| PD0, PD1, PD8-10, PD14, PD15, PE7-15 | AF | EXMC D0-D15 |
| PD11-13, PE3-6, PE2 | AF | EXMC A16-A23 (8 address lines) |
| PD4, PD5, PD7 | AF | EXMC NOE, NWE, NE0 |
| PA4 (CS, out), PA5 SCK, PA6 MISO, PA7 MOSI | SPI0 | Data flash (FatFs drive `1:`), JEDEC ID checked against `C22017` |
| PB12 (CS), PB13 SCK, PB14 MISO, PB15 MOSI | SPI1, but **set to floating inputs at boot** | *Likely* the FPGA's configuration flash, shared with the FPGA (Storage) |
| PA9 TX, PA10 RX | USART0, 115200 8N1, IRQ 37 | 3-pad header: SCPI + debug |
| PA2 TX, PA3 RX | USART1, 9600 8N1, IRQ 38 | The multimeter chip U15: binary protocol (command bytes, `0xBB`/`0xEE` replies, `f ` + 8-byte reading frames), candidates: `docs/re/meter-chip-candidates.md` at tag `v0.9`. `MEAS?` (`08010BC4`) is a factory calibration loop over USB, not this link |
| PA11, PA12 | (USBD, not configured as GPIO) | USB FS |
| PB1 | out | High before USB init, low after it (`08021C6C`/`08021CC0`, `08021BD4`/`08021C28`): *likely* the D+ pull-up switch, high = detached. Also driven low at `0803EA4C` in the USB class code (flag `20000798`), unexplained |
| PA0 | in, pull-down | *Likely* the power key (both images poll it) |
| PA1 | out | Power hold: set by the app (`0803E57C`); the bootloader drives it high only in upgrade mode |
| PC0, PC1, PC2, PC15 / PC13, PC14, PE0, PE1 | Alternating open-drain out and pull-up in (`0803BBBC`) | *Likely* a 4×4 key matrix |
| PC3, PC5 | analog | ADC0 channels 13 and 15: PC3 the board temperature stock calls "tempertur" (bringup-notes.md section 9), PC5 the battery ("power %d") |
| PB0 | in, pull-up | **Charger input, low = charging** (static, 2026-11-30): the one read is `08041AFC`; see `bringup-notes.md` section 9 |
| PB5-8, PB9, PD3, PD6 | out, 2 MHz | unknown control lines (front-end relays, buzzer?) |
| PA13, PA14 (SWD), **PA15, PB3, PB4 (JTDI, JTDO/SWO, NJTRST)** | never configured | Debug |

**JTAG is not disabled by the firmware.**

- No code writes AFIO: `0x40010000`/`0x40010004` appear nowhere, and nor do `gpio_pin_remap_config` or any SWJ
  remap constant (`0x00300100/200/400`).
- PA15, PB3 and PB4 are never passed to `gpio_init`.

So the all-zero JTAG reads are *likely* a wiring or probe-setup problem, not firmware. To confirm, check
continuity from the 8-pad header to the LQFP-100 pins: TDI to pin 77 (PA15), TDO to 89 (PB3), TRST to 90 (PB4),
TMS to 72, TCK to 76. Then read `AFIO_PCF0` (`0x40010004`, SWJ_CFG bits 26:24) over SWD.

## FPGA link

- **Parallel bus on EXMC bank 0, region 0** (`0x60000000`), 16-bit, asynchronous. The 8 address lines A16-A23
  select one of 256 16-bit FPGA registers: address = `0x60000000 + (index << 17)`.
- Accessors (app):

  | Address | Access |
  |---|---|
  | `080153E2` | read 16 |
  | `080153BE` | read 16 signed |
  | `080153CA` | read 32, as two consecutive indexes |
  | `080153EE`, `08015440` | write 16 |
  | `080153FA` | write 32 |
  | `08015418` | write 48 |

  The bootloader has `08000968` and `08000974`.
- Register indexes are not hard-coded: the app reads them from a byte table at **`08046F50`** (the review found
  it runs to about `0xF4`, longer than the first estimate of about 110 entries); the bootloader builds a smaller one in RAM (`2000F59C`). This table is the
  starting point for the FPGA register map.
- **The LCD is fed through the FPGA.** A full frame is written by setting the register at table entry 1 (index
  2) to 1, streaming 0x4B00 (19200) half-words into index 1 (`0x60020000`), then setting index 2 back to 0
  (app `0803BDAC`, bootloader `080041A0`). *Likely* the FPGA drives the LCD; an LCD controller on the same bus is
  the alternative. The LCD's resolution would tell which.
- LCD palette ("COLOR"): 13 entries written to indexes `table[0x8F]+0..12` (`0801E322`).
- **The FPGA boots from its own SPI flash; the MCU does not load it at power-up.** No bitstream-sized blob is in
  MCU flash, and the bootloader already draws on the LCD through FPGA registers before anything else runs.
  - The MCU reaches that flash over SPI1. The app's early init (`080386C4`) sets PB12-15 to floating inputs,
    *likely* to leave the bus to the FPGA. The app only reads it (command `0x03`, `08040AD4`, CRC log nearby
    at `0802F314`).
  - The bootloader's "upgrade fpga" (`0800548C`) chip-erases it (`0xC7`) and page-programs it (`0x02`) from the
    `.upp` package.
  - No FPGA reset or PROGRAMN GPIO was found in that path, so the new bitstream *likely* loads at the next power
    cycle.
  - To confirm: probe PB12-15 against the 8-pin flash beside U3, and look for an FPGA `PROGRAMN`/`INITN` net.
- The 10 MHz oscillator and the MXT2088 ADC are FPGA-side; nothing on the MCU touches them directly.

## Storage

| Where | What | Notes |
|---|---|---|
| Internal `0807D000` | Upgrade parameters | `updata_flag`, legacy serial. Written by the app before an upgrade restart |
| Internal `0807D800`, 0x674 bytes | **"TXT" record**: `HDS200`, `F3A41-V8.8.0`, the serial, `HDS2-25-2S_1`, `HDS25S`, `OWON`, flags, then 16-bit tables (pairs near `0x3B00`, rows near `0x03B0`, a 1-2-5 step list 5…4000, small signed offsets) | **Treat as calibration and identity.** Written by `0803F7D4` (FMC erase + program) |
| `1:/txt.bin` | Copy of the TXT record. **Not present on the owner's unit** (no `TXT.BIN` entry in `dataflash.bin`), so the internal record is the only copy | `0801BF04` reads it into RAM `20001E30` and writes it to `0807D800`. Also `DOWNload:TXT`, the bootloader's "upgrade TXT". `PRACTISE:TXT?` sends the record through `1:/<serial>.bin`, after rewriting it in flash ([install-recovery.md](../install-recovery.md), section 2) |
| `1:/system/table.bin` (0x83C bytes: 0x838 of content, then its checksum) | The settings, then at `0x1C0` a copy of the TXT record (*likely* calibration included) | `0803F270`, `080463E4`; "save table" string in the factory menu |
| `1:/system/R%d.bin`, `1:/system/%s.bin` | Saved setups and reference waveforms (R1-R4, S1-S8, wave1-8) | User data |
| `1:/image%d.bmp`, `1:/HDS2XX.bmp`, `1:/%s.csv` | Screenshots, CSV export | |
| `1:/HDS200.upp` (app), `1:/Scope.upp` (bootloader) | Upgrade package | Two different names; which one a user copies is not settled |

- The data flash is SPI0. The firmware checks for JEDEC ID `C2 20 17` (Macronix 64 Mbit), but the owner's
  scope reads `C8 40 17` (GigaDevice 64 Mbit, 8 MB; 2026-11-29), so that check is not the only accepted ID. The board's "GD P2235…" marking
  is the part beside the FPGA, on SPI1, which fits it being the FPGA's flash.
- **`file.c` (`080152B0`) runs `f_mkfs("1:")` if mounting fails.** A corrupted or blank data flash is silently
  reformatted, which would destroy `table.bin` and `txt.bin`. The internal copy at `0807D800` survives that.
- `.upp` format (bootloader `08005760`):
  - The header has the magic `"UpgradePack"`, several CRC fields and version strings.
  - Sections: FPGA, OS (the app at `0800C800`) and TXT.
  - Modes: "Forced upgrade" and "Manufacturer upgrade".
  - It is read in 10 KB chunks, and each section is CRC-checked before it is written.
- **Before any replacement firmware:** keep the SWD dump (done), copy `1:/system/` and `1:/txt.bin` off the data
  flash (SPI0, or over the mass-storage mode), and never erase `0807D000`-`0807FFFF`. A replacement can load at
  `0800C800` and keep Owon's bootloader as a fallback.

## SCPI command tree

`tools/re/fwscpi.py` output, 122 nodes. "S/Q" says whether a set and/or query handler is registered. The keyword
lists give the arguments. Bold rows are **not documented** in the owner's bench notes, `hds25s/docs/protocol.md`. Nothing here was sent.

| Command | S/Q | Notes |
|---|---|---|
| `:CH1\|CH2:DISPlay`, `COUPling`, `PROBe`, `SCALe`, `OFFSet` | S Q | documented |
| **`:CH1\|CH2:BANDwidth`** | S Q | bandwidth limit, *likely* `ON\|OFF` |
| `:HORizontal:SCALe`, `OFFSet` | S Q | documented |
| **`:HORizontal:COUNter`, `REFResh`, `XY`** | S Q | frequency counter?, refresh mode?, XY mode |
| `:ACQuire:MODe`, `DEPMem` | S Q | documented |
| `:DATa:WAVe:SCReen:CH1?`, `CH2?`, `HEAD?`; **`:DATa:WAVe:SCReen?`** | Q | the bare form is CH1 |
| `:TRIGger:STATus?` | Q | documented |
| `:TRIGger:SINGle:EDGe`, `:TRIGger:SINGle:EDGe:LEVel` | S Q | documented |
| **`:TRIGger:EDGe`, `:TRIGger:EDGe:LEVel`** | S Q | same handlers as the `SINGle` forms |
| **`:TRIGger:SINGle:EDGe:SOURce`, `:TRIGger:EDGe:SOURce`, `:TRIGger:SOURce`** | S Q | One handler for all three |
| **`:TRIGger:SWEep`, `:TRIGger:COUPling`** | S Q | Directly under `TRIGger` |
| `:MEASurement:CH1\|CH2:MAX\|MIN\|PKPK\|VAMP\|AVERage\|PERiod\|FREQuency?` | Q | documented |
| **`:MEASurement:CH1\|CH2:RTime\|FTime\|PWIDth\|NWIDth\|RMS?`**, **`:MEASurement:DISPlay`** | Q / S Q | rise, fall, pulse widths, RMS; on-screen measurement display |
| `:FUNCtion`, `:FUNCtion:FREQuency\|PERiod\|AMPLitude\|OFFSet\|HIGHt\|LOW\|SYMMetry\|WIDTh\|DTYCycle\|RISing\|FALing\|LOAD`, `:CHANnel` | S Q | documented |
| **`:FUNCtion:BUZZer`** | S Q | buzzer setting (registered under FUNCtion) |
| **`:MODe OSC\|DMM\|AG`, `:MODe?`** | S Q | **Screen switch** (query replies `OSC`, `DMM` or `AG`). protocol.md says none exists; this one is untested |
| **`:MODel?`** | Q | |
| **`:SERial <text>`** | S | **Rewrites the serial in the TXT record and saves it to flash** |
| **`:AUToseton`** | S | autoset |
| **`:Selfcorrec`**, **`:AUTocalibration`** | S | self-calibration: **rewrites calibration data** |
| **`:SHUTdown:TIMe`** | S Q | auto power-off time |
| **`:SECurity OFF\|ON`** | S | **Writes the option bytes. ON sets SPC to 0xFF (read protection: SWD loses flash access); clearing it later mass-erases the flash.** Never send. V3.3.3 to V5.7.1 do ON by themselves at every start ([models.md](../models.md#stock-firmware-that-read-protects-the-mcu)) |
| **`:DISPlay:BRIGhtness\|BACKlighttime\|MENutime`** | S Q | |
| `:DMM`, `:DMM:CONFigure`, `:CONFigure:VOLTage\|CURRent`, `:REL`, `:RANGe`, `:AUTo`, `:MEAS?` | S Q | documented |
| **`:DMM:HOLD`** | S Q | reading hold |
| **`:VIDEO`, `:VOLFULL`** | S | purpose unknown (handlers `0803FD25`, `0803FDE9`) |
| **`:PRACTISE` (+ `KEY?`, `CRC?`, `BNESS`, `BEEP`, `KEYSET`, `LANGE`, `DMMCAL`, `TXT?`, `ADCTest`)** | mixed | factory test group ("practise.c"): key injection (`KEYSET`), language, DMM calibration, ADC test. **Risky** |
| **`:DOWNload:TXT`, `:DOWNload:STARt?`** | S / Q | **Receives a new TXT record (0x674 bytes) and writes it to flash** |
| **`:RUNNing`** | S Q | run/stop |
| `*IDN?`; **`*RST`, `*ODN`, `*STARTDEBUGTXT`** | | star list at `0804650C`; `*RST` *likely* resets settings |
| **`:INTernal <word>`** | S | *Likely*: one of `UARTcontrol JPG BMP TXT WTXT RESTart SHOW PWM PROduce CHANnum UARTTEXT DOWNLOAD SOFTWARERESET VERSION MODEL CHECKSUM ANSWER NOANSWER START COLOR`. Only `WTXT`, `SOFTWARERESET` (AIRCR reset) and `COLOR` (palette into the FPGA) do anything |

This explains the trigger rows in protocol.md:

- `:TRIGger:SINGle:SWEep`, `...:COUPling` and `...:SOURce` (and their queries) are not nodes in the tree, so the
  scope ignores them.
- The registered paths are `:TRIGger:SWEep`, `:TRIGger:COUPling` and `:TRIGger:SINGle:EDGe:SOURce` (or
  `:TRIGger:SOURce`).
- Whether those take effect still needs a loopback test.

## USB mode: SCPI or mass storage (static, 2026-11-30)

How the app picks the USB personality, traced from the dump after dbscrN's notes mentioned an "MSC" setting
(dbscrN/OWON-HDS2102S-Custom-Firmware; notes at tag `v0.9`); nothing was run on the scope.

- **One setting byte, `20001C70+0x135`** (settings copy of the table file `1:/system/table.bin`): `1` = the SCPI
  link, anything else = mass storage. Factory defaults write 1 (`08037ADE`).
- **USB init `08021C44`** reads it: `1` calls `08021BC8` (device context `20000690`, descriptors `5345:1234`, the
  SCPI link), otherwise `08021C60` (context `200005A8`, `28E9:0285`, mass storage). The two differ only in that
  context pointer. Each sets PB1 high, waits 10 ms, enables the clocks of GPIOB, PMU and USBD (`0x603`, `0x71C`, `0x717`, USB clock
  config `0x00800000`), makes PB1 a 50 MHz output, calls the library's device init (`08042284`) and the NVIC, then
  drives PB1 low and marks the context state 5. It is called at boot (`0803E388` path) and again, live, whenever the
  byte changes, so a switch re-enumerates without a reset.
- **Menu:** the system settings page "1/2" has a row **USB** (`08022746`-`080227B8`) that shows **`MSC`** when the
  byte is 0 and **`HID`** otherwise ("HID" is a label left from the GD custom-HID example the SCPI link grew
  from; the interface is class 5 bulk). Its key handler (`08022328`) flips the byte and calls `08021C44`.
- **Key 9 (System) held 3.5 s** (countdown `0xDAC` in `0803C020`) calls `0803677C`: byte = 0, `08021C44`, then
  word +8 of the upgrade parameters in RAM (`200019F8`) = 1 and the page write `0803F894`. That is the
  "updata_flag" the bootloader reads, so this arms the upgrade as well as switching to mass storage
  (`install-recovery.md`, "Install mode"). Other writers of the byte: 0 at `080115D2` and `0802E252`, 1 at `0802F9F4`.
- **Mass storage content:** the SCSI inquiry string "GD32 / Nand Flash / 1.00"; the medium is FatFs drive `1:`
  (the SPI data flash, JEDEC `C22017`), the one that holds `table.bin`. A PC mounting it can rewrite that file,
  which is why FreeHDS has no mass-storage mode (AGENTS.md: never drive `1:`). No implementation planned.

## Not determined

- System clock and PLL setup: not decoded; it is in `08041898` (review), not SystemInit `0801FE0C`; the EXMC timing values were not either.
- What the FPGA registers mean, beyond LCD data, LCD control and palette.
- The record length and layout of the TXT record (0x674 bytes), and which fields are calibration.
- What the unreferenced data at `0807DE74`-`0807FFFF` is.
- The PB5-9, PD3, PD6 functions (PB0 and the USB mode switch are settled below).
