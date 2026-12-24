# HDS25S bring-up notes (stock V8.8.0, static analysis)

What a replacement firmware needs to boot the board, read from the stock flash dump
`out/firmware/gd32f303-flash-a.bin` (2026-11-29). No hardware was touched. Addresses are absolute; "boot" means
the Owon bootloader at `08000000`, "app" the stock application at `0800C800`. Register names follow the GD32F30x
User Manual Rev3.4 and firmware library V3.0.3, whose functions the stock code links unchanged (Keil, -O0). Owon's
code stays out of git: this file cites addresses, register values and descriptions only. *Likely* marks an
inference; the note beside it says what would confirm it.

Context: the historical plan (Phases 1 and 2, tag `v0.9`), [`firmware-analysis.md`](firmware-analysis.md),
[`hardware/README.md`](../hardware/README.md).

## 1. Clock tree

`08041898` is GD's `system_clock_72m_hxtal` template for HD parts with the multiplier changed to x20. It is
called from **SystemInit `0801FE0C`** (via `080419AC`), which first sets CPACR (FPU on), turns IRC8M on, sets
`RCU_CFG0 = 0` (back to IRC8M), clears HXTALEN/CKMEN/PLLEN and HXTALBPS, `RCU_INT = 0x009F0000`, `RCU_CFG1 = 0`.

| Step (`08041898`) | Register write | Meaning |
|---|---|---|
| 1 | `RCU_CTL` bit 16 | HXTALEN; poll HXTALSTB (bit 17) up to 0xFFFF times, **hang forever** if it never sets (watchdog then resets) |
| 2 | `RCU_APB1EN` bit 28, `PMU_CTL` bits 15:14 = 11 | PMU clock, LDO voltage scale |
| 3 | `RCU_CFG0` \|= `0x400` | AHB /1, APB2 /1, **APB1 /2** |
| 4 | `RCU_CFG0` bits 16, 17 set | PLL source HXTAL, **PREDV0 = /2** |
| 5 | `RCU_CFG0` &= `0xB7C3FFFF`, \|= `0x080C0000` | PLLMF = `RCU_PLL_MUL20` (bit 27 + 0b0011 at 21:18) |
| 6 | `RCU_CTL` bit 24, poll bit 25 | PLL on, wait stable |
| 7 | `PMU_CTL` bit 16, poll `PMU_CS` bit 16; then bit 17, poll bit 17 | High-drive enable and select (needed above 108 MHz) |
| 8 | `RCU_CFG0` SCS = 2, poll SCSS bit 3 | PLL is the system clock |

Result with the 12.000 MHz crystal (X2): **PLL = 12 / 2 x 20 = 120 MHz = SYSCLK = HCLK = PCLK2; PCLK1 = 60 MHz.**
`SystemCoreClock` in the RW data is 120000000. Final `RCU_CFG0` = `0x080F0402` before USB setup.

- **Flash wait states: none programmed** (no write to `FMC_WS` anywhere), as in GD's own system file.
- **USB clock:** `rcu_usb_clock_config(0x00800000)` (`0803EF98`, from `08021BF2`/`08021C8A`): USBDPSC = /2.5 → 48 MHz.
- **ADC clock:** `rcu_adc_clock_config(5)` (`0803ED6C`, from `08027D9C`): APB2 /12 = 10 MHz.
- **SysTick:** `08041A0C`, `LOAD = SystemCoreClock/1000 − 1` (1 ms), CTRL = 7; handler `0801FE02` → `0802FA64`
  counts about 20 software timers down (all in ms) and runs the key scan.
- **The bootloader sets the same clocks before jumping:** its SystemInit `08000F4C` calls an identical copy at
  `08005320`. So the app starts at 120 MHz; SystemInit drops to IRC8M and redoes it.

Helpers: `rcu_periph_clock_enable` = `0803EF38` (argument = register offset << 6 | bit; `0x5xx` AHBEN, `0x6xx`
APB2EN, `0x7xx` APB1EN), `gpio_init` = `0803B0DC` (port, mode, speed, pin mask), `gpio_bit_set`/`reset` =
`0803B0D8`/`0803B0D4`, `gpio_input_bit_get` = `0803B198`, busy delay ~1 ms per count = `08040A90`, SysTick delay =
`0802FA50`.

## 2. Handover from the bootloader

State the app (and our image) inherits; all of it from the normal path of the bootloader's main (`080041D8`):

| Item | State at the jump | Evidence |
|---|---|---|
| Clocks | 120 MHz as above | `08000F4C` → `08005320` |
| FWDGT | Running: IRC40K, /256, reload 3000 (about 19 s) | `08003DD4` at `080042DE` |
| **SysTick** | **Running, 1 ms, interrupt enabled**, never stopped; interrupts not masked | enabled in `0800543C` (called from board init `08003DFC`); jump `08000D78` only sets MSP and branches |
| VTOR | `0x08000000` (the bootloader's table) until the app's main sets `0800C800` | `0800468C`, app `0803C5EA` |
| EXMC | Bank 0 region 0 configured exactly as the app does (below) | `08002738` from `08003DFC` |
| PA1 | Output, low (driven high only in upgrade mode) | `08004210`, `08004318` |
| Other pins | EXMC pins AF; PA9 AF / PA10 in (USART0); PA2 AF / PA3 in; PB12-15 floating; **PB5, PB6, PE1 pull-down in; PE0, PB7, PB9 open-drain out (low)** | `08003DFC` (`08003EDE`-`08003F10`) |

**Consequence:** until the app writes VTOR, every SysTick tick runs the bootloader's handler (`08000F42` →
`08002008`), which increments or decrements nonzero words at `20000060`-`20000070`. In stock this window is
SystemInit plus scatter-load. Our reset handler must mask interrupts, stop SysTick and set VTOR before it
initialises RAM.

## 3. App init order, reset to first frame

Reset `0800C944` → SystemInit `0801FE0C` → `__main` (scatter-load) → main `0803C5E8`:

| # | Call | Does |
|---|---|---|
| 1 | `0803D488` | `nvic_vector_table_set(0x08000000, 0xC800)` |
| 2 | `080386C4` | Board init: GPIOB clock; PB12-15 floating; SysTick 1 ms (`08041A0C`); clocks GPIOD, E, A, C; EXMC pins; **EXMC** (`08036858`); USART0/USART1 pins; USART0 115200 + IRQ 37 + RX interrupt (`0802DFA4`); USART1 9600 + IRQ 38 + RX interrupt (`0802DFF0`); PB5-8, PD3, PD6 outputs; SPI0 + PA4 CS high (`0801C7C0`); **mounts FatFs `1:`** (`080152D4`, `f_mkfs` if the mount fails) |
| 3 | `0803E538` | PA1 out; PA0 pull-down in; PB0 pull-up in; ADC0 (PC3 ch13, PC5 ch15); **PA1 high** (`0803E57C(1)`); PB9 out |
| 4 | `0801E218` | SCPI tree (`0801D634`) |
| 5 | `0803E388` | **Wait for FPGA reg `0x49` == 1, no timeout** (`08043540`); reg `0xB8` = 1; settings and channel setup (`0802A984`, twice); reg `0xF8` = 1; loads `1:/system/table.bin` (`0803F270`); timers (`08043410`), USB (`08021C44`), more UI/acquisition setup; a register list into FPGA reg `0xFC` (`080410A0` or `0803B494`) |
| 6 | `08044E44` | UI drawing; **first frame** at `08045398` (`0803BDAC`, buffer 0 = `20002B8A`) |
| 7 | `08019448` | Generator/meter state (FPGA reg `0xAA`), **meter function 0** (`08014174(0)`) |
| 8 | `08019C08(1)` or `usart_interrupt_enable(USART1, RBNE)` | depends on the saved mode byte `20001C70` |
| 9 | `0802F1A8` | **Palette**: 14 entries (section 6) |
| 10 | loop `0803C62E` | FWDGT reload, power key `08041A5C`, key/UI `08020204`, … |

The power hold (PA1) goes high only in step 3, after the FatFs mount. Until then the board is *likely* kept
alive by the user holding the power key (confirm: scope PA1 and the 3V3 rail during a power-on).

**Boot-time traps in stock** (`0803E3BA`-`0803E402`): if the key code at that moment is `0x359` (two keys held:
PC1+PC15 rows with PC13+PE1 columns), or `table.bin` is missing or its checksum (word at +0x838) is wrong, or word
+4 of the upgrade parameters is nonzero, stock **rewrites the upgrade-parameter page `0807D000`** (`0803F894`) and
**runs `f_mkfs("1:")`** (`08037AA4` → `08015368`), destroying `table.bin`. Back up drive `1:` before any
return to stock, and don't hold two keys while powering on stock.

### GPIO configured by the app

Mode values as `gpio_init`: `0x18` AF push-pull, `0x10` push-pull out, `0x14` open-drain out, `0x04` floating
in, `0x48` pull-up in, `0x28` pull-down in, `0x00` analog. Speed 2 = 2 MHz, 3 = 50 MHz.

| Port, pins (mask) | Mode, speed | Where | Function |
|---|---|---|---|
| PB13+PB15 (`A000`), PB14, PB12 | `0x04` | `080386D8`-`080386F4` | SPI1 left to the FPGA's config flash |
| PD0,1,8,9,10,14,15 (`C703`) | `0x18`, 50 | `08038726` | EXMC D0-D15 (with PE7-15) |
| PE7-15 (`FF80`) | `0x18`, 50 | `08038734` | EXMC data |
| PE2-6 (`007C`), PD11-13 (`3800`) | `0x18`, 50 | `08038740`, `0803874E` | EXMC A16-A23 |
| PD4, PD5 (`0030`), PD7 (`0080`) | `0x18`, 50 | `0803875A`, `08038766` | EXMC NOE, NWE, NE0 |
| PA9 / PA10 | `0x18` / `0x04`, 50 | `08038778`, `08038786` | USART0 TX/RX, 115200 |
| PA2 / PA3 | `0x18` / `0x04`, 50 | `08038792`, `0803879E` | USART1 TX/RX, 9600 (meter chip) |
| PB5, PD6, PB6, PB7, PD3, PB8 | `0x10`, 2 | `080387B2`-`080387F0` | Meter function lines (section 9) |
| PA5+PA7 (`00A0`) / PA6 / PA4 | `0x18` / `0x04` / `0x10`, 50; PA4 set high | `0801C7DC`-`0801C7FC` | SPI0 data flash; master, mode 0, 8-bit, soft NSS, /8 = 15 MHz |
| PA1 | `0x10`, 2 | `0803E56A` | Power hold |
| PA0 | `0x28`, 2 | `0803E52E` | Power key, **active high** |
| PB0 | `0x48`, 2 | `0803F59A` | Charger input, low = charging (section 9) |
| PC3 (`0008`), PC5 (`0020`) | `0x00` | `08027DA8`, `08027DB4` | ADC0 ch13 (board temperature, "tempertur"), ch15 (battery, "power %d") |
| PB9 | `0x10`, 2 | `0803F7C8` | Play/Pause key light, lit while low (section 6) |
| PB1 | set high, then `0x10`, 50, then low | `08021BD4`-`08021C28` | *Likely* USB D+ pull-up switch: high before USB init, low after (low = attached, *likely*) |
| PC0-2, PC15 / PC13, PC14, PE0, PE1 | `0x14` / `0x48`, 50, swapped each scan | `0803BBBC` | Key matrix (section 7) |

## 4. EXMC (FPGA bus)

`08036858`: `rcu_periph_clock_enable(EXMC)` (AHBEN bit 8), then `exmc_norsram_init` (`080368CC`, identical to the
library) and `exmc_norsram_enable(0)` (`080368B6`). The bootloader's `08002738` fills the same struct.

| Field | Value |
|---|---|
| Region | 0 (`NE0`, `0x60000000`) |
| Memory type / data width | SRAM / 16 bit |
| Write mode / extended mode / address-data mux | async / off (same timing for read and write) / off |
| Burst, wrap, NWAIT, async wait | all off |
| Memory write | enabled |
| Access mode | A (no effect with extended mode off: the bus runs in mode 1, User Manual Rev 3.5 table 21-6) |
| Address setup / address hold | 5 / 2 HCLK (struct values; register holds value − 1) |
| Data setup | 10 HCLK |
| Bus turnaround (bus latency) | 2 HCLK |
| Clock division / data latency | 0 / 0 (async) |

Resulting registers: **`EXMC_SNCTL0` (`0xA0000000`) = `0x00001091`, `EXMC_SNTCFG0` (`0xA0000004`) = `0x00010914`,
`EXMC_SNWTCFG0` (`0xA0000104`) = `0x0FFFFFFF`** (SNCTL keeps reserved bit 7 and NRBKEN from the reset value
`0x30DB`; mask `0xFFF70081` at `080368DE`). At 120 MHz that is 41.7 ns address setup and 83.3 ns data setup;
the waveforms are in [../gateware-registers.md](../gateware-registers.md#bus-timing).

Accessors: index i is at `0x60000000 + (i << 17)`. 32-bit writes put the low half at i and the high half at i+1
(`080153FA`); 48-bit writes use i, i+1, i+2 (`08015418`).

## 5. FPGA writes before the first frame

The app's index table at `08046F50` (entries `0x00`-`0xC8`) and the bootloader's RAM table at `2000F59C` (built
by `08000980`, read by emulating that routine alone) give the same index for the same function.

| Register | Table entry (app / boot) | Written at boot | Meaning |
|---|---|---|---|
| `0x49` | `0x6F` / `0x67` | read, loop until == 1 | **FPGA ready** (*likely* configuration done). App `08043540`, boot `080075A8`: neither has a timeout or a watchdog feed |
| `0xB8` | `0x8C` | 1 (`0803E39A`, `0802AA1C`) | unknown |
| `0x90` | `0x8B` | 0 (`0802AA10`) | unknown |
| `0xF8` | `0xC8` | 1 (`0803E3B6`) | unknown |
| `0xFC` | `0xC6` | `(addr << 8) | data` pairs with 5 ms gaps (`080410A0`, about 40 pairs: `0x10`=9, `0x17`=`0x2B`, …) or text pairs ("0E_2CC0", `0803B494`) | A byte-wide serial bridge, *likely* to the LCD panel's driver (section 6, "Panel driver setup") |
| `0xAA` | `0x75` | shadowed bits (`080194A8`, `08014DBC`) | Generator/meter control bits |
| `0xAD` | `0x7A` / `0x72` | backlight (section 6) | Backlight PWM |
| `0x03` | `0x7B` / `0x73` | boot: 1 before drawing (`08004342`); app: 1 or 3 in several places | *Likely* a display or run mode; meaning open |
| `0xAB` | `0x77` / `0x6F` | pulsed | Buzzer |
| `0x02`, `0x01` | `0x01`, `0x02` | frame | LCD write (section 6) |

The full set reachable from steps 5-6 touches about 70 registers (acquisition, trigger, generator); they belong
to Phase 3. **The bootloader shows that a frame needs only: EXMC set up, reg `0x49` == 1, a 1 s delay,
reg `0xAD` = 100, reg `0x03` = 1, then the frame write** (upgrade path `08004318`-`08004356`). It writes no palette.

## 6. LCD, palette, backlight, buzzer

- **Frame write** (`0803BDAC`, r0 = buffer): reg `0x02` = 1; 19200 (`0x4B00`) half-word stores to `0x60020000`
  (reg `0x01`), each `buffer[k]` read as a little-endian half-word; reg `0x02` = 0. The bootloader's copy is
  `080041A0`. Buffers: `0802E0BC` returns `20002B8A` (main, `0x9600` bytes), `2000C18A`, `2000C3E6`.
- **Pixel format** (plot routine `08032CA8(row, col, colour, buffer)`): byte = `(row * 320 + col) / 2`; **even
  column in the high nibble**, odd column in the low nibble. So a half-word carries pixels 4k (bits 7:4),
  4k+1 (3:0), 4k+2 (15:12), 4k+3 (11:8). Row 0 is the top: rendering the stock buffer left in flash
  (`0807E55A`, the first 42 rows) with this order shows the status bar ("Auto", "M:1.0ms", battery) cleanly;
  the other nibble order garbles the text. Pixel values used there: 0-4, 7, 8, 13.
- **Palette** (`0802F1A8`, end of boot, after the first frame): regs `0xC0`-`0xCD` (table `0x8F`-`0x9C`), RGB565:

  | Reg | `C0` | `C1` | `C2` | `C3` | `C4` | `C5` | `C6` | `C7` | `C8` | `C9` | `CA` | `CB` | `CC` | `CD` |
  |---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
  | Value | `3A0C` | `10A3` | `FF20` | `6E3E` | `07E0` | `CE9B` | `F8E0` | `4A69` | `2187` | `7431` | `FBE4` | `17DE` | `B9F7` | `9CD3` |

  **Measured (2026-11-29, `tools/re/lcdtest.py`, 16 patches read back through `fpgashot`):** pixel value 0 =
  transparent (the FPGA's graticule and traces; black where they draw nothing), 1 = white `FFFF`, 2 = black
  `0000` (both fixed here), **3-15 = regs `C0`-`CC`**. `CD` can't be reached from a 4-bit pixel. The earlier
  guess "value n uses `0xC0 + n`" was wrong. Any non-zero pixel is opaque over the FPGA layer, inside the waveform
  area too: a box hid the graticule and the trace under it, so cursors, labels and overlays can be drawn there.
- **Backlight** = reg `0xAD`, a duty value: `08031F24(b)` writes `b * (b / 10) + 60` (+130 if setting byte
  `0x3A7` is `0x55`), clamped to 1000; `0802DC2C` passes `10 x` the brightness setting, and writes 0 when the
  backlight timer (`200003B4`) has run out. The bootloader uses 100.
- **PB9 is the Play/Pause key's light, lit while PB9 is low** (checked 2026-11-29: blinked over SWD, owner
  watched; released = off). Stock drives it low while running and high when stopped, so the light means running.
- **Buzzer**: `0802E084(ms)` = reg `0xAB` = 1, delay, reg `0xAB` = 0.
- **Panel driver setup** = reg `0xFC`, one 16-bit write `(register << 8) | value` per panel register, 5 ms after
  each (`080412F8`). **Only stock's app sends it** (boot, right before the first frame); the bootloader has no
  such list, so a power-up into firmware that skips it leaves the panel driver on its power-on defaults. Stock
  picks the list from the unit record (settings `+0x23C`/`+0x23D` = record `+0x7C`/`+0x7D`, `0803E434`):

  | Record | Stock path | Writes |
  |---|---|---|
  | `+0x7C` = 1 (**this unit**: `01`) | `080410A0(0)` | 48: `10`=`09`, `11`=`40`, `12`=`40`, `13`=`7F`, `14`=`41`, `15`=`40`, `16`=`40`, `17`=`2B`, `18`=`0C`, `19`=`E0`, `1B`=`0C`, `1C`=`38` (twice), `40`=`41`, `41`=`00`, `44`=`40`, `45`-`47`=`00`, `49`=`04`, `4A`=`00`, `20`-`29`=`00`, `30`-`39`=`00`, `01`-`03`=`00`, `04`=`78`, `05`=`64`, `60`=`44`, `65`=`00` |
  | else `+0x7D` = 1 | `080410A0(1)` | the same, except `11`=`60`, `15`=`20`, `16`=`30` (`08040FE4`) |
  | neither | `0803B494` | another driver chip: 32-bit writes `70 00 rr` (register) then `72 hh ll` (value), 10 ms apart: `0E`=`2CC0`, `0D`=`322D`, then `1E` = record `+0x1E8`; or one write `3A` = that byte if record `+0x1E7` is `55`; nothing if it is `5A`. Not run on this unit |

  The values at `11`-`16` (`40` = unity) read like contrast and brightness, `17`/`18` like blanking, and the third
  path's `0D`/`0E`/`1E` with a per-unit byte like the power and VCOM registers of an RGB panel driver, set per
  unit by the factory `:VIDEO` command. That is from memory of such chips (Sitronix ST7272A/ST7282 for the first
  two, HX8238/SSD2119-class for the third), *unverified*: no datasheet and no panel marking here. Our firmware
  sends the first two lists from `lcd_init()` since FreeHDS `d77e129` (288 ms; logged as
  "lcd: panel setup sent (type 0)").
- **Ghost image and low contrast (2026-11-29).** Owner: on image 3 the big digits of image 2's meter screen stayed
  faintly visible, also after a full power cycle; the contrast looked lower than under stock; "the drawing seems
  to have some sort of persistence". What was checked:
  - *The digital picture is clean.* `fpgashot` (the composed screen the FPGA sends on) held 10 colours, all exact
    palette values, no trace of digits; opening and closing a menu and switching the generator on and off left
    nothing behind. A uniform frame streamed over SWD read back as one colour in all 76800 pixels.
  - *Stock has no clear or persistence register we miss.* Its main loop writes only `AD`, the frame (`02` = 1,
    19200 words, `02` = 0), `AE` = 0 and `7F` = 0 (1654 passes in `swd-boot.log`); mode, acquisition and run/stop
    changes rewrite the acquisition registers and `03` only (`sweep-mode.txt`, `sweep-acquire.txt`). Our
    `lcd_flush()` is the same frame write.
  - *The one display write our images left out was the panel setup above*, together with a palette of our own.
    Nothing volatile survives a power cycle (FPGA frame memory, MCU RAM), and image 3 never draws those digits.
  - So the ghost is in the panel itself: image retention, *likely* made worse by the panel running without its
    setup (wrong drive levels leave a DC bias on the liquid crystal, the usual cause of fast image sticking and
    of washed-out contrast). **Not confirmed by eye yet**: the read-back can't show it.
  - A flash by probe resets only the MCU core, so the panel keeps the setup stock gave it until the next
    power-off. A picture judged right after flashing over stock is therefore not the picture after a power cycle.
  - To judge retention: stream a frame of one pixel value with the core halted (as `tools/re/lcdtest.py` does:
    `FWDGT_HOLD`, `02` = 1, 19200 words of e.g. `0x9999`, `02` = 0), hold it, resume. A ghost on a uniform grey
    that the read-back doesn't show is retention. It should fade with changing content or with the scope off,
    typically within minutes to hours once the panel is driven correctly; if it hasn't after a day, look again.

## 7. Keys

**Scan** (`0803BBBC(mode)`), driven from SysTick (`0802FB58`): each 20 ms, steps 0-3 run on ticks 0-3 (1 ms
apart, `0803C76C`), the result goes to `200000C8`.

| Step | Lines | Reads |
|---|---|---|
| 0 | PC13, PC14, PE0, PE1 pull-up in; PC0, PC1, PC2, PC15 open-drain, released (high) | - |
| 1 | same | PC14 → bit 8, PC13 → bit 9. If either is low, stop (bits 7:0 stay `0xFF`) |
| 2 | then PC0-2, PC15 open-drain **low**, PC13/14/PE0/PE1 pull-up | PC14 → bit 0, PC13 → 1, PE1 → 2, PE0 → 3 |
| 3 | then PC13/14/PE0/PE1 open-drain low, PC0-2/PC15 pull-up | PC0 → bit 4, PC1 → 5, PC2 → 6, PC15 → 7 |

Idle code `0x3FF`. Codes are matched against 21 half-words in RAM at `2000050C` (from the RW data); the index is
the key number:

| Key | Code | Lines low | Key | Code | Lines low |
|---|---|---|---|---|---|
| 1 | `37B` | PC15 × PE1 | 11 | `3BE` | PC2 × PC14 |
| 2 | `3BB` | PC2 × PE1 | 12 | `3BD` | PC2 × PC13 |
| 3 | `3DB` | PC1 × PE1 | 13 | `37E` | PC15 × PC14 |
| 4 | `3EB` | PC0 × PE1 | 14 | `3DE` | PC1 × PC14 |
| 5 | `377` | PC15 × PE0 | 15 | `3EE` | PC0 × PC14 |
| 6 | `3B7` | PC2 × PE0 | 16 | `3ED` | PC0 × PC13 |
| 7 | `3D7` | PC1 × PE0 | 17 | `37D` | PC15 × PC13 |
| 8 | `3E7` | PC0 × PE0 | 18 | `3DD` | PC1 × PC13 |
| 9 | `2FF` | PC14 alone (step 1) | 19 | `35E` | PC1+PC15 × PC14 (two keys) |
| 10 | `1FF` | PC13 alone (step 1) | 20 | `3BC` | PC2 × PC14+PC13 (two keys) |

So 16 matrix keys plus 2 keys that pull PC14 or PC13 straight to ground (*likely*), plus the power key: 19 in
all. **Physical names, mapped on the scope with bring-up image 1** (owner, 2026-11-29): 1 F1, 2 F2, 3 F3, 4 F4,
5 Mode, 6 CH1/2, 7 HOR, 8 Back, 9 System, 10 Save, 11 Up, 12 Down, 13 Left, 14 Right, 15 Measure, 16 Auto,
17 Trig, 18 Play/Pause. Every key gave its own code, matching the table; 19 and 20 are two-key combinations.

**Events** (`080397A0`): a key is reported **on release** (the decoder remembers the last index in `2000054E`
and returns it when the code goes back to idle); keys 11-14 also auto-repeat while held (`080396F4`, hold time
from the counter at `20000084`, in 100 ms units). Debounce is only the 20 ms sampling. A hidden key sequence
7,7,7,1,1,2,2,3,3,4 (*likely* the factory menu) is checked in `0803C6A0`.

**Power key PA0** (pull-down, high = pressed), polled once per main-loop pass in `08041A5C`:

0. Every new press first beeps 50 ms (`0802E084(0x32)`).
1. Pressed while the backlight timer (`200003B4`) is 0: wake the backlight only (`0803F5A4`), then ignore the key
   until released.
2. Pressed with the backlight on, first pass: start a **1650 ms** countdown (`20000400` = `0x672`, decremented by
   SysTick) and **save `1:/system/table.bin`** (`080463E4`).
3. Still pressed when the countdown reaches 0: flag `20000406` = 1, **PA1 low** (`0803E57C(0)`), power-off screen
   (`0801AE54(0x12, 0)`). The loop keeps running; the board drops when the key is released.

Other power-off paths, both ending in PA1 low: auto power-off (`0803E59C`, when timer `200003BC` from the
SHUTdown setting runs out: beep 500 ms, save `table.bin`, 1.5 s delay, PA1 low) and low battery (`080367DC`:
message `0x1B`, 400 ms, save, 1.5 s, PA1 low).

## 8. Watchdog

The app never configures FWDGT; it only reloads it (`080386B4`, `0xAAAA` → `FWDGT_CTL` `0x40003000`): once per
main-loop pass (`0803C62E`) and inside about ten long loops (`0800E45A`, `08010944`, `08010BFA`, `08010FB6`,
`0802007A`, `08027F04`, `0802D80C`, `0802EC5A`-`0802ED60`, `0803B56C`). Interrupts don't feed it. The 19.2 s period
assumes IRC40K at 40 kHz; GD's tolerance on IRC40K is wide, so feed at least every second.

## 9. Analog and meter side at boot

- **Meter function lines PB5-PB8, PD3, PD6** (set/clear wrappers `080142B4` PD3, `080142D4` PB5, `080142F4` PD6,
  `08014314` PB6, `08014334` PB7, `08014354` PB8). **Argument 1 drives PB5, PB6, PB7 and PD6 low** (bit clear,
  `0803B0D4`) and PB8, PD3 high (corrected 2026-11-29; the earlier "1 = high" was wrong). `08014174(n)` selects
  meter function n through eight fixed patterns (`08014070`-`08014280`) plus bit 1 of FPGA reg `0xAA`. At boot
  stock selects function 0, volts (`08019484`): PB5 = 0, PB6 = 1, PB7 = 1, PB8 = 1, PD6 = 0, PD3 = 0, matching the
  levels read over SWD (the owner's bench notes, `hds25s/docs/protocol.md`, meter chip link). Patterns per function: `protocol.md`.
- **USART1** 9600 8N1 to the meter chip, RX interrupt on; the DMM code polls it (`08010BC4`).
- **Generator**: no explicit "output off" was found in the boot path; its state comes from saved settings through
  FPGA registers. With no FPGA writes at all, it is whatever the bitstream resets to: *likely* off, unverified
  (check Gen Out on the 4000X during our first image).
- **ADC0** on PC3/PC5 (channels 13 and 15), APB2 /12. Inserted group, software trigger: rank 0 = ch15 (PC5),
  rank 1 = ch13 (PC3), so results in `IDATA0` (`0x4001243C`) and `IDATA1` (`0x40012440`).
  Since 2026-12-19 ours adds a third, ch16 (the MCU's temperature sensor, TSVREN, 239.5 cycles), for `:DEBug:TEMPerature?`.
  - **The bootloader leaves this set up** (checked 2026-11-29 under our image: CTL1 `0xF001`, ISQ `0x16BC00`,
    SAMPT0 `0x30C00`), but with the ADC clock at APB2/2 = 60 MHz, above the 40 MHz limit; stock's app sets /12.
  - The inserted group follows the STM32F1 layout (SWICST = CTL1 bit 21; STAT EOIC bit 2, STIC bit 3), checked
    by triggering a conversion over SWD; the User Manual Rev 3.4's ADC register pages leave the group out.
  - Our firmware (`battery.c`) reads 3610-3614 counts on USB with the charge finished, i.e. 4.31-4.32 V at
    1.194 mV/count: the ~0.1 V rise while on USB seen before.
- **Battery = PC5** (measured 2026-11-29: 18650 at 4.203 V on the owner's meter, USB connected, charge
  finished). Stock reads ch15 (`0803F2E0`), averages 200 readings into `0x2000040C` (read 3601) and maps the average
  to a level 0-5 (`0802F5A0`, "power %d", stored at `0x20000420`; forced to 0 while PB0 is low, i.e. charging, `0803F41E`).
  - **Two points, inconsistent:** 3601 at 4.203 V while charging, 3488 at 4.166 V after (level 5, so stock saw no charge; USB still plugged in).
    0.037 V for 113 counts is far from either point's ratio, so the charging reading is *likely* raised by the charger
    or power path (PC5 may not sit on the bare cell). **Scale when not charging: 1.194 mV per count** (4.166 V / 3488,
    assuming the divider goes through zero; ×1.48 at 3.3 V). A second point, 3481 at 4.158 V, matches it
    (1.1945); both sit near full charge, so a point near 3.7 V would still test linearity.
  - **Thresholds** (`0x08047640`, three 7-entry tables of counts; the 7th repeats the 6th): 2963, 3041, 3141, 3231,
    3321, 3401 (table 0), 2880, 2960, 3040, 3140, 3220, 3300 (table 1) and 2820, 2850, 2900, 2957, 3051, 3146
    (table 2). **Which table: the model string** (settings `+0x1FC` = `20001E6C`, record `+0x3C`): `08016BC0` is
    "contains `_LS` after index 3", `08016A64` is "characters 4 and 5 are `1`,`0`" (`HDS2102S_LS` has both).
    `_LS` with `10` gives table 1, `_LS` without gives table 2, no `_LS` table 0 (`0802F5D4`-`0802F5E8`; confirmed
    2026-11-30, as dbscrN's HDS2102S notes say for their firmware). **This unit, `HDS2-25-2S_1`, uses table 0.**
  - **What stock does with them** (`0803F310`, the battery routine, called from the icon draw `08043990`): the
    200-reading average gives the level: below table[0] it is -1; a falling or equal average gives the highest L
    (0-5) with table[L] at or below it; a rising one changes the level only once it reaches the next threshold + 20,
    and then jumps straight to 5 (a stock quirk, as dbscrN notes). Level below 2 (count below
    table[2]) keeps the backlight on and shows message `0x1B` (low battery) every 60 s (`080367A0`, timer
    `20000408`, 60000, *likely* counted down by SysTick); level -1 shows it, then after 400 passes saves, waits 1.5 s and drops PA1 (`080367DC`). The icon
    fill is 0, 1, 6, 9, 12 and 14 pixels of 14 for the levels 0-5 (0 for -1). **For this unit, counts 3141 and 2963**:
    - on our fitted scale (1.2329 mV/count - 139.4 mV, a run-down with the meter on the cell): warning at 3.73 V, off
      at 3.51 V;
    - with no offset (1.2329 mV/count through zero): 3.87 V and 3.65 V, which is what stock did on the PPK2 supply
      (warning at the 3.9 V setting, off about 6 s after the 3.7 V one, the owner's bench notes, `hds25s/results/scope_battery.md`).
    The two scales disagree by 0.14 V at the same counts and the reason is open (the PPK2 feeds the holder's
    contacts, not through the cell's path?). On the cell the board cuts out near 3.65 V, so stock would *likely* warn but
    never reach its own off point (3.51 V by the cell scale). Ours (`powermgr.h`: warning 3.80 V, off 3.66 V,
    i.e. counts 3195 and 3082) is above both stock levels by the cell scale: it warns 54 counts earlier and powers
    off 119 counts (0.15 V) before stock's would. No change proposed: ours leave the cell above the board's cut-out.
  - **PB0 = charger input, low = charging** (static, 2026-11-30): PB0 is a pull-up input (`0803F59A`); its only read
    is `08041AFC` (`gpio_input_bit_get(GPIOB, 1)`: returns 1 when the pin is low), called by `0803F310` and by the
    icon draw `08043990`. Low: the level is forced to 0 (no "power %d" level, no low-battery handling), the icon
    gets an 8x14 bolt overlay (`08031D70`, colour 7), and a change either way wakes the backlight (`0803F5A4`).
    Stock sampled "level 5, so no charge" at 3488 counts with USB still plugged in once the charge had finished,
    so PB0 is *likely* the charger's status output (low only while charging, open when done), not VBUS. That also
    fits the reading sitting about 0.1 V high only while charging. **Checked 2026-11-30** (USB unplugged 30 s,
    plugged back): PB0 low at boot on USB charging, high 500 ms-1 s after the unplug, low again after the replug, so
    low = charging confirmed. Counts: 3389 charging (cell 3.95 V on the scope's meter, so the reading was 82 mV above
    the cell; the 2026-11-29 point gives 97 mV), 3254-3261 unplugged under load (3.87 V); the charge-finished state was
    not reached (cell at 50 %). Firmware: `battery.c` reads PB0 (`BATTERY_PB0_ENABLE`, on by default) and takes
    `BATTERY_CHARGE_OFFSET_MV` (90) off while charging; entering charging needs 500 ms of low, leaving only 50 ms of
    high, because the 500 ms delay with the offset still applied read 3782 mV at the unplug and gave a false "low"
    toast. The icon shows our own 5x5 white bolt while charging (`ui_battery`).
  - **PC3** read 1088 (0.88 V at the pin) on USB and 1125-1127 (0.91 V) on battery; stock reads it in
    `0803F4AC`. Not a USB detect, then. **It is a board temperature sensor** (2026-12-04): stock averages it over 50
    readings, shows it raw as "tempertur:%d" on a factory screen (`0801BC6C`) and corrects the position DACs `50`/`51` by
    (avg - record +0x65C) x K / 1000 (K at +0x660/+0x664, clamped to +-100), but only on models with "10" at characters
    5-6 (`08016A64`): forced to 0 here (our K: 0 and 87500, reference 270). No conversion to degrees anywhere. Our
    `:DEBug:PC3?` read 598 at 18.9 °C right after a restart, then rose 669, 791, 903, 1004, 1097, 1178 a minute apart, case
    closed, battery: a warm-up with a time constant of about 10 min, so it sits beside a part that heats (*likely* an NTC to
    3.3 V, at most about 45 counts per °C). Not usable as a thermocouple's cold junction (owner, 2026-12-04: no thermocouple
    mode). Pin 18, on the side facing the 12 MHz crystal.


## 10. Open items

| Item | How to settle |
|---|---|
| Physical name of each key code | Our image logs codes over USART0 while each key is pressed |
| Board stays on with key held and PA1 low? Off when released? | Scope 3V3 and PA1 at power-on and power-off |
| Keys 9 and 10 wired straight to ground | Continuity PC13/PC14 to GND through a key |
| Reg `0x03`, `0xB8`, `0xF8`, `0x90` meaning; chip behind `0xFC` | Phase 3 (emulation or SWD logging) |
| PB0 polarity (static: low = charging, section 9) and PB1 (D+ switch) | PB0 on USB charging, USB finished and battery only (phase B of the HDS2102S notes check); PB1 against the USB D+ line |
| Meter relay polarity and function 0 | Trace U15's relays; listen on USART1 |
| Generator state with an untouched FPGA | Gen Out on the 4000X |

## Minimal boot sequence for our first image

Goal: hold power, feed the watchdog, read keys, log on USART0, power off. No FPGA, no EXMC, no USB, no data
flash, no meter lines. GPIO register encodings (GD32F30x CTL nibble per pin, `CTL0` pins 0-7 at +0x00, `CTL1`
pins 8-15 at +0x04, `ISTAT` +0x08, `OCTL` +0x0C, `BOP` +0x10, `BC` +0x14): `0x2` push-pull 2 MHz, `0x3`
push-pull 50 MHz, `0x7` open-drain 50 MHz, `0x8` pull input (OCTL 1 = up, 0 = down), `0x4` floating, `0xB` AF
push-pull 50 MHz. Ports: A `0x40010800`, B `0x40010C00`, C `0x40011000`, E `0x40011800`.

1. **Reset handler, before touching RAM:** `cpsid i`; `SysTick_CTRL` (`0xE000E010`) = 0; `SCB_ICSR`
   (`0xE000ED04`) = `1 << 25` (clear pending SysTick); NVIC `ICER0/1` (`0xE000E180/184`) = `0xFFFFFFFF` and
   `ICPR0/1` (`0xE000E280/284`) = `0xFFFFFFFF`; `SCB_VTOR` (`0xE000ED08`) = `0x0800C800`; `FWDGT_CTL`
   (`0x40003000`) = `0xAAAA`.
2. **Power hold:** `RCU_APB2EN` (`0x40021018`) |= `1 << 2` (GPIOA); `GPIOA_BOP` = `1 << 1` (PA1 output latch
   high first, so there is no low glitch); `GPIOA_CTL0` pin 1 = `0x2`. PA0: `GPIOA_CTL0` pin 0 = `0x8`,
   `GPIOA_BC` = `1 << 0` (pull-down).
3. **Clocks** (or keep the bootloader's identical 120 MHz and only check `RCU_CFG0` SCSS = PLL): `SCB_CPACR`
   (`0xE000ED88`) |= `0xF << 20`; `RCU_CTL` (`0x40021000`) |= 1 (IRC8M); `RCU_CFG0` (`+0x04`) = 0 and wait SCSS = 0;
   `RCU_CTL` &= `0xFEF6FFFF`, &= `~(1 << 18)`; `RCU_INT` (`+0x08`) = `0x009F0000`; `RCU_CFG1` (`+0x2C`) = 0; then
   steps 1-8 of section 1 (HXTAL with a timeout that falls back to IRC8M and logs it, rather than hanging).
   Final `RCU_CFG0` = `0x080F0402`.
4. **SysTick 1 ms:** `LOAD` (`0xE000E014`) = 119999, `VAL` = 0, `CTRL` = 7; then `cpsie i`.
5. **Freeze the watchdog under the debugger:** `DBG_CTL0` (`0xE0042004`) |= `1 << 8` (FWDGT_HOLD).
6. **Keep other parts quiet:** PA4 (data-flash CS) push-pull high (`GPIOA_BOP` = `1 << 4`, pin 4 = `0x3`, after
   `RCU_APB2EN` GPIOA); leave PB12-15 floating (FPGA's flash bus); leave PB5-PB9, PD3, PD6 as the bootloader left
   them (inputs or open-drain low: *likely* all relays off); leave PB1 and the USB peripheral alone.
7. **USART0 log:** `RCU_APB2EN` |= `1 << 14`; PA9 = `0xB`, PA10 = `0x4`; `USART0_BAUD` (`0x40013808`) = `0x412`
   (115200 at 120 MHz); `USART0_CTL0` (`0x4001380C`) = `0x200C` (UEN, TEN, REN); poll `STAT0` (`+0x00`) TBE bit 7
   before writing `DATA` (`+0x04`).
8. **Keys:** `RCU_APB2EN` |= `1 << 4 | 1 << 6` (GPIOC, GPIOE). Every 20 ms from SysTick, run the four steps of
   section 7 one tick apart: idle = PC13 (`GPIOC_CTL1` pin 5), PC14 (pin 6), PE0, PE1 (`GPIOE_CTL0` pins 0, 1) at
   `0x8` with OCTL 1, and PC0-PC2 (`GPIOC_CTL0` pins 0-2), PC15 (`GPIOC_CTL1` pin 7) at `0x7` with OCTL 1; drive
   one group low (OCTL 0) while the other is pulled up, read `ISTAT`, swap. Build the 10-bit code exactly as stock
   so the table above applies; report a key after two equal samples and on release.
9. **Main loop:** `FWDGT_CTL` = `0xAAAA` every pass (and at most every 1 s in anything long); poll PA0
   (`GPIOA_ISTAT` bit 0).
10. **Power off:** ignore PA0 until it has been seen released once after boot (the user is still holding it at
    power-on). Then on a press held 1.65 s (as stock): log, `GPIOA_BC` = `1 << 1` (PA1 low), and stay in a loop
    that **keeps feeding the watchdog** until the supply drops. A watchdog or software reset here would pass
    through the bootloader and into our image again, which turns the board back on.

### Risks for that first image

- **SysTick from the bootloader** fires into the bootloader's handler until VTOR is ours, and that handler
  writes `20000060`-`20000070`: step 1 must come first.
- **Power-on time:** the board is held up only by the key until PA1 is high; set it in the first microseconds,
  never after anything slow.
- **No reset after power-off** (step 10). Under SWD, a reset with PA1 low switches the board off
  (`hardware/README.md`); use `tools/re/mcuflash.py hold-power` or hold the key.
- **Watchdog** is already running and can't be stopped; any blocking wait (HXTAL, later the FPGA-ready loop on
  reg `0x49`) needs a timeout and feeds.
- **Leaving the FPGA unconfigured by the MCU** is untested: the screen will show whatever the FPGA does after
  configuration (*likely* blank or stale), and the generator output state is unknown until checked.
- For Phase 2, add: EXMC clock, pins and registers of section 4; wait reg `0x49` == 1 (with feeds and a timeout);
  reg `0xAD` = 100; reg `0x03` = 1; palette regs `0xC0`-`0xCD`; frame write of section 6. That is the bootloader's
  own sequence plus the stock palette.
