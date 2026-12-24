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
| FPGA image | V8 image | 742 437 bytes, its own content | Stock's design stays; FreeHDS's own needs the work under "Our gateware" below |

## Suggested V12 layout (for step 2)

| Address | Contents |
|---|---|
| `0x08000000`-`0x0800CFFF` | Owon's bootloader (never written) |
| `0x0800D000` | stage 0 (one page) |
| `0x0800D800` | main image |
| ... `0x080FB800` | loader slots A and B, commit page just below `0x080FC000` |
| `0x080FC000`-`0x080FFFFF` | Owon's flag page, unit record and calibration (never written) |

## The LCD frame: a run budget (found on hardware, 2026-12-20)

The V12 FPGA takes the frame exactly as V8's (reg `02` = 1, 19200 half-words to reg `01`, reg `02` = 0), but it
seems to store it as runs of one pixel value and to start over from the frame's top after about 8192 of them. Past
that point the panel shows the frame's first rows again, shifted sideways. FreeHDS's scope screen showed its top bar
in place of the soft-key line, and the copy jumped whenever the measurements' digits changed.

How it was found, by SWD with the core halted and an IP camera on the screen:
- A slow test pattern (2080 runs) showed correctly. The scope frame from RAM (9218 runs) broke at about row 206, where
  its 8192nd run falls, and a checkerboard pattern broke where its 8192nd run falls.
- The same scope frame with a solid measurement panel (4078 runs) showed correctly.
- Not the cause: EXMC write speed (DSET 32 and 255 changed only the shift), banded versus whole-frame sending,
  continuous redraw, stopped acquisition, reg `F8` = 0 (stock V12.1 writes 0, we write 1), reg `03` = 1.

The exact model, measured the same way with test frames (2026-12-20): **at most 8192 entries; an entry is a run of
one pixel value of at most 255 pixels, in sending order (rows left to right, the high nibble first), continuing
across row ends; value 0 counts like any other**. A frame of 8192 entries showed whole, one of 8193 wrapped, and the
predicted wrap points (row, column) matched the photos.

What FreeHDS does about it on V12:
- The scope's measurement strip is solid instead of dotted (`src/ui/scope_screen.c`).
- The meter's trend joins columns only where the step is at most 8 px (`src/ui/widgets.c`): a noisy trend's lines
  cost about 3000 entries.
- `tests/ui_preview.c` counts every preview screen's entries with that model and warns over 7400; a screen over 8192
  shows as LEAN, and `tests/ui_bands.c` fails if its lean frame is still over. The most now: About over the system
  menu 9989 (lean), self-calibration results 8036, cursors 7651.
- Hardware showed screens the previews missed (2026-12-20: About 8214-8226 entries, the self-calibration prompt over
  a scope screen with measurements and decode up to 8621). So `src/frame.c` paints and counts each frame before
  sending it (no frame buffer: the paint runs twice) and, over 8192, sends it with `gfx_lean` set: the scope screen
  then leaves out the measurement strips, references, decode lines and the menu under a box.
  `frame_entries_max()` and `frame_lean_frames()` (read over SWD) show what the hardware sent.

## Deep read (decode, waveform reads): 4E needs 11 = 1 (found on hardware, 2026-12-20)

With decode on, every deep read gave up after 1 s ("UART timeout" on screen, the scope polled once a second): after
deep_hold's pause (`2D` = 1) the V12 FPGA never raised `4E` for `39` = 1. Tried over SWD with the core halted:
`2D` = 1 then `39` = 1 left `4E` at 0 for 1.5 s (also with `2D` = 0 after it, or `2D` = 1 straight after `39`);
`39` = 1 while running, then `2D` = 1, gave `4E` after 3-10 ms; `2D` = 1, `39` = 1, `11` = 1 gave it after about 3 ms
(4 of 4 each). Stock V12.1's read (`08026A20`) writes `39` = 1, waits for `4E`, sets the window, `3A` = 1, waits for
`3B`, reads, then `39` = 0 and `4D` = 1. `3B` read 1 even before `3A` was written, so its wait proves nothing here.
That SWD result misled: there milliseconds passed between writes. One `11` = 1 right after `39` = 1 (e4d1f79) is
ignored. A program in RAM found that a single write after a fixed delay works only sometimes (at 500 us/div never
before 2.5 ms, at 3 ms not, from 4 ms yes; other timebases differ), while `11` = 1 repeated every ms until `4E` came
in 7 of 7 tries after 1-14 ms (500 us/div 7-9 ms). `3B` does fall after `3A` = 1 and returns in about 8 us: its
earlier "always 1" was SWD's slowness. FreeHDS on V12 now repeats `11` = 1 every ms while waiting for `4E`
(`src/scope_hw_stock.c` `wait_mode`). With that done over SWD, the scope's decoder read a CH341's "FreeHDS 0123" at 9600
and 115200 baud (auto baud), no timeouts, about 48 polls a second. Slower timebases than index `0x11` are unchecked.

Slow timebases: the wait for `4E` lasts about one record (5 ms/div 73 ms, 50 ms/div about 800 ms; from 100 ms/div past
the 1 s limit). On V12 decode skips records over 350 ms with "too slow" (`src/decode_scpi.c`), and the scope screen
leaves at least twice a capture's time free before the next (`src/scope_ui.c`).

## Our gateware (since the merge of FreeHDS 0.23.0): runs on V12 since 2026-12-23

FreeHDS 0.20.0 brought its own FPGA design (`docs/gateware.md`), tested by its author on an HDS242S with 512 KB. On V12 the author's
released image of 0.23.0 (BUILD `32AC5CA2`, the whole image's CRC-32 `0x8A0003DC`) runs unchanged on one unit (V12.1, 1 MB), written over USB with
`tools/gateware.py`; the scope's own installer still refuses. On 2026-12-23, with the MCU firmware of `c5e2c56`:

- The way back first: `keep`, `test-golden` (**with the primary slot empty the FPGA starts from the golden one**), `restore`, `prove`, each power
  cycle clean. No JTAG was connected.
- Then `write` and a power cycle. The picture is where stock's is, colours right: **the panel goes by data enable**, so V8's line timing below does no
  harm and no image of V12's own is needed.
- Generator to CH2 at 2 Vpp: 2.02-2.06 Vpp at 1 kHz and 1 MHz (stock's FPGA 2.00-2.02 and 1.98-2.02), frequencies equal. An idle UART line on CH1: 4.60 V
  (4.64 V). A trace moved from -3.5 to +2 divisions keeps its reading within about 0.05 division, so the position period is right. Trigger and Modbus
  decode as before; 408.5 kS/s at 5 ms/div where stock's gave 100.
- Not checked: the meter, the ADC clock's phase and edges (this board's ADC is marked MXT2144), the fast timebases, the loader's picture, self calibration.
- **0.24.0's image (BUILD `0D95FD02`, CRC-32 `0xAD230231`) since 2026-12-24**, with the firmware of `8a14c26`: every pad as in 0.23.0's but the read-back of six
  data lines; written over the running 0.23.0 and loaded by `reload`. CH2 as before (one 1.88 Vpp of a 2 Vpp 1 MHz sine in the first run, not seen again in
  ten). UART trigger on a 9600 baud line: a sent byte 10 of 10, one never sent 0 of 10, the start bit, and the first and second byte after 5 ms of silence.
- **`thin-trace-test1`'s image (BUILD `3F13C152`, CRC-32 `0xFC8B7623`) since 2026-12-24**, with the firmware of `75c495d`: Display > Thin trace.
  Rows lit per column, off and on: CH1 on GND 3.0 and 1.0; CH2 near 0 V at 1 V/div 4.7 and 2.4; a 1 kHz sine, 2 Vpp, 0.5 V/div,
  500 us/div 15.8 and 5.7. No empty column, no edge apart. Both channels, trigger, Modbus decode, generator (1 kHz to 1 MHz) and, by the owner, the meter work.
- TD 4.6.8 can't build the design: it uses 125 ERAM9K of the chip's 64. The author's TD 2026.2 is needed.

What was known before:


- `GWI_STOCK_CRC` (`src/gwinstall.h`) is V8's image, `0xE9967213`. V12's slot has CRC-32 `0x01DF5F91` (the slot's 0xC0000 bytes of the unit's
  backup). While it is missing, the scope's own install, its Restore Stock and
  its automatic restore don't work on V12: use `tools/gateware.py restore` over USB. With it, a stored image installs by itself (`gwauto.c`).
- **Balls: traced on 2026-12-23**, with the map the FreeHDS author shared (`out/fabric/fabric-map.json`, learnt from his own designs; not in
  git) and `tools/re/fabric/` on the unit's own image. Same 113 balls as V8, each with the same direction; standard, drive, slew and pull agree
  with `gateware/constraints/pins.adc` on all its 109. What each carries, against `balls.csv`:
  - The same, traced: D0-D15, the 8 index bits, NE, NOE and NWE; the 16 ADC bits (along the offset adders' carry chains); gain, coupling, attenuator
    and bandwidth lines; J4 and G3; CH2's position; the generator's data, range, offset and off; the panel's 16 colour bits (each next to its own bit of
    palette register `CD`), HSYNC, VSYNC, data enable and setup data; backlight, buzzer, E4; T14, and T13 with V8's 1,204 of 2,315 clocks.
  - The same, inferred: N5 (CH1's position). It is a PWM of a 16-bit register like P4's, but the strobe behind it comes over a clock line the
    tools can't name. `50` moves CH1 on the scope, so it is that register. The clock outputs H3, F1, E7 and N16 and the setup port's J13 and
    J14 follow from their kind and place; the 10 MHz input T7 from its place.
  - J12, the panel's reset: the author's map finds no driver (its data reads as a constant 1). A second map, learnt with TD 4.6.8, finds it: a
    register that holds it low for about 1,000 pixel clocks after configuration and after a write to `F8`, as V8. Our design does the same.
  - The position PWM's period (N5, P4): 30,000 clocks with the author's map, run at 0, 1, 15000 and 29999, as V8. The second map gave 25,904, one
    bit (4,096) apart: its misreading (the scope's readings above).
  - **Different: the panel's timing.** 401 clocks a line and data enable from clock 75 (V8 and ours: 375 and 49); 264 lines and the sync widths
    are the same. It makes no difference on the screen.
  - The generator behaves as V8's (`stockgen.py`), with one hold a clock apart from V6.1.0's. `stocklevels.py` takes about 6 minutes on
    this image; two maps give the same levels.
- **Panel port:** V12's stock design forwards the panel's setup from register `FD`, our gateware from `FC` as V8. `src/lcd.c` reads the
  gateware's ID (`FH`, `DS`) and takes `FC` then; it is part of the loader (V28). The main image draws through it.
- The decode logs lay where the FPGA image is kept in the data flash; they moved to `0x607000`-`0x696FFF` (`src/dflash_layout.h`).
