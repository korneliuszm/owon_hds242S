# HDS25S FPGA register map (stock V8.8.0)

Status: first pass, 2026-11-29, from static analysis and emulation; **partly checked on the scope** the same day
(below, "Checked on the scope").
Phase 3 of the historical plan (tag `v0.9`). The MCU (GD32F303) drives Owon's stock bitstream in
the Anlogic EG4X20 through 256 16-bit registers on EXMC; this file says what the stock app writes and reads, in
which order, and what each register *likely* means. Background: [`bringup-notes.md`](bringup-notes.md) (EXMC
timing, LCD frame, palette), [`firmware-analysis.md`](firmware-analysis.md), the owner's bench notes, `hds25s/docs/protocol.md`.

Owon's code stays out of git: addresses, constants and descriptions only. Addresses are in the app
(`0800C800`-) of `out/firmware/gd32f303-flash-a.bin`.

## How this was found

| Tool | Does |
|---|---|
| `tools/re/fpgaxref.py` | Static: every use of the index table at `08046F50` (direct, and through pointers into it), paired with the accessor it feeds |
| `tools/re/fpgaemu.py` | Runs the stock app in Unicorn from its reset vector to the main loop and on: logs every access to the `0x60000000` window with the calling address, serves the data flash so FatFs mounts and `table.bin` loads, takes SCPI lines on USART0 and key presses, renders LCD frames to PNG. Boot takes about 1 s |
| `tools/re/fpgamodel.py` | The stand-in FPGA: which reads answer what (assumptions, listed under "Emulation model") |
| `tools/re/fpgasweep.py` | Sends SCPI commands (or keys) one by one and prints the registers whose value changed; built-in groups `timebase`, `vdiv`, `channel`, `trigger`, `acquire`, `readout`, `gen`, `mode` |
| `tools/re/fpgacaldep.py` | Changes the calibration record block by block (in RAM) and lists the registers that follow |

    uv run --no-project --with unicorn python tools/re/fpgaemu.py boot -o out/firmware/emu-boot.log
    uv run --no-project --with unicorn python tools/re/fpgasweep.py --group timebase
    uv run --no-project --with unicorn python tools/re/fpgasweep.py ":RUNNing STOP" ":DATa:WAVe:SCReen:CH1?" --full

`--no-project` keeps uv from syncing the repo's `.venv` and writing a `uv.lock` at the root. Logs and the boot
snapshot go to `out/firmware/` (git-ignored).

Confidence column:

- **E** (emulated): the stock code made exactly this access, with these values, in response to the named action.
  That proves what the MCU sends, not what the FPGA does with it.
- **S** (static): read from the disassembly; the path did not run in emulation.
- ***likely***: the meaning is inferred; the note or the open-questions table says what would confirm it.

## Checked on the scope

`tools/re/fpgalog.py` logs every register write the running stock firmware makes, over SWD: hardware breakpoints on
the four write accessors, about 50 ms per hit, watchdog frozen while halted. In the app only the LCD pixel stream
(`0803BDC6`) bypasses them. Logs: `out/firmware/swd-boot.log`, `swd-sweep.txt`.

- **Boot: identical to `emu-boot.log`** for all 236 lines up to the first LCD frame, values and call sites,
  including the 8192-entry generator table and the 48 `0xFC` values. After it, only expected differences: the
  pixel stream isn't seen, the real meter chip answers (extra `0xAA` = 1 writes from `08014DE0`), and the main loop
  follows. So every boot-time **E** row holds on this unit.
- **Timebase** (5 ns, 10 ns, 200 ns, 2 µs, 5 µs, 20 µs, 1 ms from 1 ms):
  - At 5 µs, 20 µs and 1 ms every changed register matches `sweep-timebase.txt` exactly (`12`, `14`, `15`, `17`,
    `1C`, `1E`, `22`).
  - At 5 ns, 200 ns and 2 µs (the `14` = 2, 250 MS/s mode) rate and pre/post-trigger (`12`, `14`, `15`, `17`)
    match; the window and trigger-delay registers (`1C`-`1F`, `20`, `22`-`25`) don't, and 10 ns changed nothing.
    *Likely* they follow an FPGA read the emulator only guesses (`0xD4` is read on those steps): open.

## Main findings

1. **The FPGA draws the graticule and the traces itself.** The MCU's 4-bpp frame holds only the menus and
   status bars; the waveform area (x 10-311, y 19-220) is pixel value 0, and the main loop never reads sample
   data. Reference waveforms are *uploaded* to the FPGA (regs `0x72`-`0x7E`), stopped captures are zoomed and
   panned by rewriting window registers (`0x1C`-`0x25`, `0x6C`-`0x71`), a progress bar is one register
   (`0xA6`), and screenshots are read back from the FPGA (`0xA0`-`0xA5`). Pixel value 0 is the key colour the FPGA
   replaces (measured 2026-11-29 with a test frame, `bringup-notes.md` section 6).
2. **Sample data is read only on request**, through a resampler: write the window (start, samples per column,
   count), request (`0x3A` = 1), wait for `0x3B` == 1, then read one register per channel (`0x4B` CH1, `0x4C`
   CH2) once per value, and finish with `0x4D` = 1. The same path serves the 600 screen points of
   `:DATa:WAVe:SCReen:CHn?` and the full 4000/8000-sample record (CSV export).
3. **Acquisition is configured, not started sample by sample**: the MCU writes rate, pre/post-trigger counts,
   record length and the display window, then `0x10` = 1. Run/stop is `0x2D`; the status comes from `0x3E`
   (stopped) and `0x3C` (triggered). No trigger position is read back: the MCU sets it (pre-trigger count).
4. **Sample clock 125 MHz** (rate = 125 MS/s / divider in `0x12`/`0x13`); `0x14` = 2 selects 250 MS/s, used only
   with one channel on (both halves of the MXT2088 interleaved on one input: `B3` offset, `5A` trim and `D0` clock phase are
   the per-unit corrections; what is left is in [internals.md](../internals.md#interleave-correction)). The generator is a DDS
   on the same 125 MHz: 48-bit phase step, 8192-entry 14-bit table.
5. **Calibration comes from RAM `20001E30`** (the 0x674-byte TXT record). `1:/system/table.bin` (0x83C bytes) is
   the settings block (`20001C70`, 0x1C0 bytes), then a copy of that record and four more bytes (0x838 in all), then a
   checksum word at `+0x838` (stock's loader `0803F270`); it lands in RAM
   as one piece. On this unit the copy is byte-identical to the record in MCU flash (`0807D800`).
6. Model switches in the code (`_LS`, `10`, `20`, `-…5` in the model string) select other front-end tables,
   a bandwidth-limit register (`0x2E`) and a serial bridge (`0xFE`). None of them ran in any emulated path
   (boot, every SCPI setting, autoset); self-calibration was not run.

## Access

Register index i is at `0x60000000 + (i << 17)`, 16 bits wide. A "32-bit" value is two registers, low half at i,
high half at i+1; "48-bit" is three. The app takes every index from the byte table at `08046F50` (entries
`0x00`-`0xC8`; the column "T" below is the table entry, useful for finding the code). Accessors: read
`080153E2` (unsigned), `080153BE` (signed), `080153CA` (32); write `080153EE`/`08015440` (16), `080153FA` (32),
`08015418` (48). Table entries `0x00`, `0x0B`, `0x0D`, `0x0F`, `0x15`, `0x16`, `0x19`, `0x1C`, `0x1E`, `0x24`,
`0x26`, `0x28`, `0x2A`, `0x2F`, `0x32`-`0x34`, `0x48`-`0x4A`, `0xC7` hold 0 (unused).

Settings the values come from (RAM): scope settings struct `20001C70` (CH1 at +0x0C, CH2 at +0x24, 0x18 bytes
each: +0 display, +4 position in counts, +8 coupling; trigger at +0x40: source, coupling, edge, sweep; +0x79
depth index; +0xA0 XY), working timebase `20001BF0` (+8 = sample-rate index into the table at `08046AA4`:
1000, 500, 250, 125, 100, 62.5, 50, 25, 12.5, 10 … MS/s).

## Registers

Direction is from the MCU. Values in backticks are hexadecimal, plain numbers decimal; "counts" are ADC counts,
25 per vertical division, signed.

### LCD and system

| Reg | T | Dir | Width | Meaning and encoding | Set by / evidence | Conf. |
|---|---|---|---|---|---|---|
| `01` | `02` | W | 16 | LCD frame data: 19200 half-words, 4 pixels each (`bringup-notes.md` section 6) | `0803BDAC`, every main-loop pass | E |
| `02` | `01` | W | 16 | Frame write gate: 1 before the 19200 words, 0 after | `0803BDB8`, `0803BDD6` | E |
| `03` | `7B` | W | 16 | Display layers. 1 = MCU frame only, 3 = frame plus waveform layer (*likely* bit 1 = show traces). Written 3 by every acquisition setup, 1 while Normal/Single waits for its first trigger, during autoset and self-calibration, and by the bootloader | `0804132C` (`08041382`-`080413BC`), `08021584`, `0803B610`, `0802D0B0` | E value, *likely* meaning |
| `49` | `6F` | R | 16 | FPGA ready: boot loops until it reads 1 | `08043540` | E |
| `F8` | `C8` | W | 16 | 1, once, right after the ready wait. *Likely* the panel's reset: ball J12 goes low for 1,000 pixel clocks, as it also does by itself after configuration ([gateware-tracing.md](../gateware-tracing.md)) | `0803E3B6` | E value |
| `AD` | `7A` | W | 16 | Backlight duty, 0-1000 (`0x136` at the saved brightness); rewritten every loop pass | `08031F52`, `0802DCA4` | E |
| `AB` | `77` | W | 16 | Buzzer: 1 for the beep time, then 0 | `0802E084` and four more | S |
| `C0`-`CD` | `8F`-`9C` | W | 16 | Palette, RGB565: pixel values 3-15 use `C0`-`CC` (0 transparent, 1 white, 2 black are fixed); `CD` colours only the FPGA's own layer (measured 2026-11-29, `bringup-notes.md` section 6) | `0802F1A8` at the end of boot; autoset rewrites it | E |
| `A6` | `79` | W | 16 | Progress bar drawn by the FPGA: bit 0 = show, bits 7:1 = percent (0-100) | `08033074(show, percent)`; autoset wrote `0xC9` | E |
| `FC` | `C6` | W | 16 / 32 | Serial bridge, `(address << 8) + data`: 48 writes at boot (addresses `10`-`1C`, `40`-`4A`, `20`-`39`, `01`-`05`, `60`, `65`), also the `:VIDEO` handler. The panel driver's setup registers: it goes out serially on balls K12, J14, J13 ([gateware-tracing.md](../gateware-tracing.md), V6.1.0) | `080412F8` from `080410A0`; `0803FD24`; `080434B0` | E values, *likely* target |
| `A5` | `70` | W | 16 | Screen read-back on (1) / off (0); 100 ms wait after switching on. The routine turns 40 blocks into 24-bit pixels and writes 5760 bytes per block to a file: *likely* the BMP screenshot | `080401F0` | S |
| `A1`/`A2` | `72` | W | 32 | Read-back pixel address: 0, then +1920 (6 rows of 320) per block, 40 blocks | `08040232` | S |
| `A0` | `71` | W | 16 | 1 = load the block at that address | `0804023E` | S |
| `A4` | `73` | R | 16 | Block ready when nonzero (polled without timeout) | `0804024A` | S |
| `A3` | `74` | R | 16 | One RGB565 pixel of the composed screen per read, 1920 reads per block | `0804025E` | S |

### Acquisition and timebase

| Reg | T | Dir | Width | Meaning and encoding | Set by / evidence | Conf. |
|---|---|---|---|---|---|---|
| `10` | `12` | W | 16 | 1 = apply the acquisition setup and restart capturing. Last write of every full setup | `08041590` | E |
| `11` | `17` | W | 16 | 1 = redraw / resample the stored record with the current window registers. Used instead of `10` when stopped or waiting for a trigger | `080415C8`, `0803F20E`, `0803F224`, `08041666` | E |
| `12`/`13` | `11` | W | 32 | Sample clock divider: rate = 125 MS/s / value (1 at 5 us/div and faster, 250 at 1 ms/div, 250,000,000 at 1000 s/div) | `08015DF2` | E |
| `14` | `10` | W | 16 | Rate multiplier: 1 = 125 MS/s and below, 2 = 250 MS/s (one channel on, 2 us/div and faster). The code also has 4 and 8 for 500/1000 MS/s models | `08015DE8` | E |
| `15`/`16` | `3F` | W | 32 | Pre-trigger samples. `0xFBF` (4031) at 8K, `0x7DF` (2015) at 4K, minus the horizontal offset in samples (1 div at 1 ms/div = 500); 0 if negative. One less (`0xFBE`) in 250 MS/s mode. Formulas at every timebase, limits, roll: [`horizontal-position.md`](horizontal-position.md) | `080414B2`; `:HORizontal:OFFSet` | E |
| `17`/`18` | `3E` | W | 32 | Post-trigger samples: `0xFC1` (4033) at 8K, `0x7E1` at 4K, plus the offset; `0xFC2` in 250 MS/s mode | `080414D0` | E |
| `1A`/`1B` | `40` | W | 32 | Record length: 4000 or 8000 (table `08046A9C`) | `080414EA`; `:ACQuire:DEPMem` | E |
| `1C`/`1D` | `42` | W | 32 | Window start: first record sample shown. Running: depth/2 − half-screen samples − 1 (`0x3E7` = 999 at 1 ms/div, 8K). Stopped: panning adds samples (1 div = +250 at 500 us/div). Deep read: 0 | `08041472`, `08041626` | E |
| `1E`/`1F` | `43` | W | 32 | Samples per display column (300 columns): 20 or 25 normally, 10 … 1 at fast timebases and when zooming a stopped record; 1 for the deep read | `0804147E`, `08041632` | E |
| `20`/`21` | `45` | W | 32 | Number of values the resampler produces: 600 (two per column), 300 when `1E` = 1; the record length for the deep read | `0804149A`, `0804163E` | E |
| `25` | `44` | W | 16 | Interpolation factor: 1 normally; 2, 5, 10, 20 at 50, 20, 10, 5 ns/div (one channel) | `080414F6` | E |
| `22`/`23` | `41` | W | 32 | Signed fine shift of the window (trigger delay compensation), from the calibration record by rate mode and column step: −147 at step 20, −177 at step 25, −87 at step 10 (125 MS/s). 0 for the deep read | `08041464`, value from `08038EA4` | E, calibration |
| `24` | `47` | W | 16 | Second compensation value from the same lookup: 0 except at 5 ns (`FFFA`) and 10 ns (`0005`). On the scope it is a fine trigger delay read as 8 bits: the trigger's record sample moves on by `24 & 0xFF` (-6: 250 samples; FreeHDS, 2026-12-02) | `08041506` | E, calibration, scope |
| `26` | `27` | W | 16 | Roll (scan) mode: 1 at 100 ms/div and slower | `08041404`, `0804141E` | E |
| `27` | `1D` | W | 16 | Channels on: bit 0 CH1, bit 1 CH2. Written before and after every setup | `0802EA3C` | E |
| `2B` | `25` | W | 16 | Acquire mode: 0 sample, 1 peak detect | `0800EB3E`; `:ACQuire:MODe` | E |
| `2C` | `6E` | W | 16 | XY display: 0 off, 1 on | `080244AE`; `:HORizontal:XY` | E |
| `2D` | `13` | W | 16 | 1 = stop, 0 = run | `0803F6D0`; `:RUNNing`, Run/Stop key | E |
| `60`, `61` | `3C`, `3D` | W | 16 | First and last display column: 0 and `0x12B` (299) | `08041526`, `08041536` | E value, *likely* meaning |
| `D0` | `9D` | W | 16 | Calibration byte (record +0x1EA, `0x12` on this unit), written only when a model check fails (it does here), then `D1`. The factory menu's "clock phase" item (`08011C10`, key handler `0802FC7E`) changes it as a signed byte clamped to +-64 and writes it with `D1` after 2 ms: the phase between the two ADC clocks for interleaving, set per unit | `08027C18`, `080277F8` | E value, *likely* meaning |
| `D1` | `9E` | W | 16 | 1 = strobe for `D0` (2 ms after it): resets the ADC clocks' PLL, then steps its phase `D0` times, *likely* 125 ps each ([gateware-tracing.md](../gateware-tracing.md), V6.1.0) | `08027C2A` and six more | E |

Timebase table, 8K depth, CH1 only, from `fpgasweep.py --group timebase` (E); decimal except the `1C` column:

| s/div | `12` divider | `14` | `1C` | `1E` | `20` | `25` | `22` |
|---|---|---|---|---|---|---|---|
| 5 ns | 1 | 2 | `F97` | 1 | 300 | 20 | −66 |
| 10 ns | 1 | 2 | `F90` | 1 | 300 | 10 | −55 |
| 20 ns | 1 | 2 | `F81` | 1 | 300 | 5 | −76 |
| 50 ns | 1 | 2 | `F54` | 1 | 300 | 2 | −137 |
| 100 ns | 1 | 2 | `F09` | 1 | 300 | 1 | −46 |
| 200 ns | 1 | 2 | `E73` | 2 | 600 | 1 | −49 |
| 500 ns | 1 | 2 | `CB1` | 5 | 600 | 1 | −64 |
| 1 us | 1 | 2 | `9C3` | 10 | 600 | 1 | −93 |
| 2 us | 1 | 2 | `3E7` | 20 | 600 | 1 | −154 |
| 5 us | 1 | 1 | `0F9` | 25 | 600 | 1 | −177 |
| 10 us | 2 | 1 | `0F9` | 25 | 600 | 1 | −177 |
| 20 us | 5 | 1 | `3E7` | 20 | 600 | 1 | −147 |
| 50 us | 10 | 1 | `0F9` | 25 | 600 | 1 | −177 |
| 100 us | 25 | 1 | `3E7` | 20 | 600 | 1 | −147 |
| 200 us … 50 ms | 50, 125, 250, 500, 1250, 2500, 5000, 12500 | 1 | `3E7` | 20 | 600 | 1 | −147 |
| 100 ms … 1000 s | 25000 … 250,000,000 (same 1-2-5 steps) | 1 | `7CF` | 20 | 600 | 1 | −147 |

With both channels on, 250 MS/s is not used: 1 us/div gives `14` = 1, `1E` = 5, `1C` = `CB1`. At 4K depth and
1 ms/div: divider 500, `1C` = `1F3`, `1E` = 10, `22` = −71.

### Channel front end

| Reg | T | Dir | Width | Meaning and encoding | Set by / evidence | Conf. |
|---|---|---|---|---|---|---|
| `29` | `1F` | W | 16 | Input coupling, 2 bits per channel (CH1 bits 1:0, CH2 bits 3:2): 1 DC, 0 AC, 2 GND. With one channel on, both fields carry that channel's code | `08012714`; `:CHn:COUPling` | E |
| `2A` | `20` | W | 16 | Attenuator, bit 0 CH1, bit 1 CH2: 1 for 500 mV/div and up (at the BNC); 15 entries in stock's table `0804705C` (3 bytes: attenuator, gain, a third), 10 mV-10 V on this unit | `08012620` (table `0804705C`, byte 0) | E |
| `58` | `21` | W | 16 | Gain code, 3 bits per channel (CH1 bits 2:0, CH2 bits 5:3). V/div at the BNC → code: 10 mV 3, 20 mV 0, 50 mV 2, 100 mV 6, 200 mV 4, 500 mV 3, 1 V 0, 2 V 1, 5 V 6, 10 V 4. Self-calibration writes `0x3F` | `08012620` (table byte 1), `0803B62C` | E |
| `59`, `5A` | `0C`, `0E` | W | 16 | Per-range trim (values near `0x3B0`), used as stored in the calibration record (+0x280 for `59`, +0x2A0 for `5A`). Two channels: `59` follows CH1's range, `5A` CH2's. One channel: both follow that channel's range (`5A` = `59` − `0xF` here), one per ADC half. A factor, not a DAC: the sample times this / 1024 ([gateware-tracing.md](../gateware-tracing.md), V6.1.0) | `0801E4C8` | E, calibration |
| `50`, `51` | `03`, `04` | W | 16 | Vertical position DAC, CH1 and CH2 (`0x3AA3`, `0x3E7B` at these settings); +1 div lowers it by `0x5D` at 1 V/div. Zero and gain from the record (+0x200 … +0x27F); a slow correction (`08016318`) can rewrite it from the main loop | `08023338`; `:CHn:OFFSet` | E, calibration |
| `37`, `38` | `30`, `31` | W | 16 | Channel position told to the FPGA, in counts (25/div, clamped ±127), CH1 and CH2; with one channel on both carry that channel's | `08012714` | E |
| `B2`, `B3` | `05`, `06` | W | 16 | Offset correction for the first and second ADC half. Both 0 with two channels; with CH1 alone `B3` = −9, with CH2 alone `B2` = +9 (record +0x4B0/+0x4B8, scaled by position): the interleave mismatch. Static (`08023338`): CH1 alone `B3` = a + (\|pos + 75\| x (b - a) / 2) / 75 with a, b the record words +0x4B0 and +0x4B8 (-9 and -9 here), `B2` = 0, clips `B4`-`B7` = +-(127 - \|B3\|); CH2 alone the mirror (`B2` = -value); two channels all 0 and +-127. A function of position only, not of V/div | `08023338` | E value, *likely* meaning |
| `B4`, `B5` | `07`, `08` | W | 16 | Upper clip limits (`0x7F` with two channels, `0x76` with one) | `08023338` | E value, *likely* meaning |
| `B6`, `B7` | `09`, `0A` | W | 16 | Lower clip limits (`FF81`, `FF8A`) | `08023338` | E value, *likely* meaning |
| `AE`, `7F` | `7C`, `7D` | W | 16 | Both 1 on a V/div change (right after the trims, 100 ms wait, then `2A` and `58`), back to 0 from the main loop 400 ms after those (501 ms in all, emulated at every range and both channels); `AE` alone, 50 ms wait, in the coupling path (`08015E1C` mode 1; not emulated). Not the relays' coils: in V6.1.0 they reach no front-end ball, only the capture's logic ([gateware-tracing.md](../gateware-tracing.md); the bench check: [internals.md](../internals.md#vertical-ranges-and-the-attenuator-relays)). Our firmware pulses them as stock does, when `2A` changes | `08015E1C` (modes 0, 1, 2), `080235C8` | E value, *likely* meaning |
| `6C`, `6D` | `4F`, `50` | W | 16 | Display gain for a stopped record, CH1 and CH2: `0x400` = ×1, `0x800` after 1 V → 500 mV | `08041544`, `08023090` | E |
| `6E`, `6F` | `51`, `52` | W | 16 | Display shift for a stopped record: the position now, counts (0 while running). Drawn = (sample + `70`) x gain / 0x400 + `6E` | `08023090`; checked 2026-12-02 | E |
| `70`, `71` | `53`, `54` | W | 16 | Shift before the gain: minus the position at the stop (0 while running; `0x32` = CH2's -50 at boot) | `08023090`; checked 2026-12-02 | E |
| `2E` | `22` | W | 16 | Bandwidth limit, a bit per channel, set = limited on this board (stock writes it inverted on "_LS" boards, FromAtotheZ/OpenHDS notes). **Not written by stock on the HDS25S** (model check `08016AC4`); FreeHDS writes it (`CHAN<n>:BWL`, bit 0 checked on the scope) | `0802E27C` | S, scope |

### Trigger

| Reg | T | Dir | Width | Meaning and encoding | Set by / evidence | Conf. |
|---|---|---|---|---|---|---|
| `31`/`32` | `29` | W | 32 | Trigger word: bits 7:0 edge (0 rising, 1 falling), bits 13:12 sweep (0 auto, 1 normal, 2 single), bits 16:14 source (0 CH1, 1 CH2); bits 11:8 and 19:17 written 0 | `08041BE8` | E |
| `2F` | `23` | W | 16 | Trigger coupling: 0 DC, 1 AC | `08041C48`; `:TRIGger:COUPling` | E |
| `33`, `34` | `2B`, `2D` | W | 16 | CH1 trigger level, upper and lower threshold, in counts: upper = level / (V/div) × 25 + position, lower = upper − 12 (hysteresis). 480 mV at 1 V/div: `000C`, `0000` | `08021278` | E |
| `35`, `36` | `2C`, `2E` | W | 16 | Same for CH2 | `08021278` | E |
| `30` | `1B` | W | 16 | **Force trigger**: 1 with source CH1, 2 with CH2; not written when stopped. A Single capture waiting for a trigger that never comes completes at once (`TRIG:STAT?` WAIT -> STOP; without the write it stays WAIT). In Normal the frame is drawn (a screenshot showed the new waveform; `TRIG:STAT?` stays WAIT). Not an automatic level: the trigger point stayed at the set level. Reads back `FFFF`. Stock writes it from the trigger soft key's second mode (`08041D38`, a key next to "Trig") and in Auto Setup before measuring (`0800E468`); its status bar marks "Trig" for 10 passes after (`08045EBE`). Checked 2026-12-02 over `:DEBug:FPGA` | `08015A68` | E |
| `3C` | `1A` | R | 16 | Triggered flag: nonzero = a trigger was seen. Polled every loop pass while running; gives "TRIG" against "AUTo"/"READy" | `080215DC` | E |
| `3E` | `14` | R | 16 | 1 = acquisition stopped (after `2D` = 1, and *likely* after a single capture). Polled every loop pass | `08040482` | E read, *likely* single |
| `3F` | `46` | R | 16 | Roll mode: write position, scaled by the timebase into screen columns | `0803FC64` | E read |

Status as stock derives it (`08021584`): stopped → `STOP`; auto sweep → `TRIG` if `3C` else `AUTo` (`SCAN` in
roll mode); normal → `TRIG` if `3C`, else `READy`; single → `READy`.

### Readout

| Reg | T | Dir | Width | Meaning and encoding | Set by / evidence | Conf. |
|---|---|---|---|---|---|---|
| `3A` | `35` | W | 16 | 1 = request a readout of the current window | `0803F1FA`, `08023F68` | E |
| `3B` | `36` | R | 16 | 1 = values ready. Polled every 1 ms, up to 1000 times (`080237F0`) | `080237FC` | E |
| `4B`, `4C` | `37`, `38` | R | 16 | Sample stream, CH1 and CH2: one signed 8-bit value per read (the code sign-extends the low byte). The screen read discards 1 read first, each deep-read block discards 2 | `0803F238`/`0803F246`, `0803EFCC` | E |
| `4D` | `39` | W | 16 | 1 = readout finished | `0803F264`, `08023F9A` | E |
| `39` | `3A` | W | 16 | Deep-read mode: 1 before reading the whole record, 0 after | `08023F40`, `08023F8E` | S |
| `4E` | `3B` | R | 16 | 1 = deep-read mode ready (polled like `3B`) | `08023F44` | S |
| `4A` | `6D` | R | 16 | 1 = redraw done, polled after a window update (`11`) when a readout follows while waiting for a trigger | `0803F046`, `08023F2E` | S |

### Measurements and counters (FPGA-computed, read by the MCU)

Read by SCPI `:MEASurement:…?` and the on-screen measurements. CH1 register first, CH2 second.

| Reg | T | Dir | Width | Meaning | Evidence | Conf. |
|---|---|---|---|---|---|---|
| `62`, `65` | `61`, `62` | R | 16 s | Maximum, counts; read every loop pass. Model answer `0x30` at 1 V/div gave `MAX?` 1.92 V | `080398E8` | E |
| `63`, `66` | `63`, `64` | R | 16 s | Minimum (`FFF0` gave `MIN?` −0.64 V; `PKPK?` = max − min) | `0803A1A0` | E |
| `D6`/`D7`, `D8`/`D9` | `A1`, `A3`, `A2`, `A4` | W | 16 | Upper and lower comparator level for the period logic, CH1 and CH2: rewritten every pass as (max + min) / 2 truncated toward zero, +4 and −4 counts (raw `62`/`63`, `65`/`66`, no position). Needed for `D4`/`DE`: see below | `08045562`, `0804558C` | E value, *likely* meaning (fix below, scope test pending) |
| `E8`, `F1` | `B3`, `B4` | R | 16 | Two signed bytes, CH1 and CH2: low byte (`0803A890`) *likely* the upper level, high byte (`0803A85C`) the lower; read once each per pass. Feed `F2`/`F3` | | E read, meaning *likely* |
| `F2`, `F3` | `B5`, `B6` | W | 16 | Written every pass: with d = (low − high byte of `E8`) / 10 truncated, low byte = low − d, high byte = high + d (each kept to 8 bits). *Likely* the 10 %/90 % levels for rise and fall time | `080455A0`-`080455E0` | E value, *likely* meaning |
| `D4`, `D5` | `9F`, `A0` | R | 16 s | Whole periods found in the record. At 100 ns/div and faster they and `DE` count the interpolated data (40 MHz at 20 ns: 17 periods in 526 = 1.25 GS/s), and the pair flickers between two values at 5-200 ns (scope, 2026-11-30) | `08039A54`; model: 5 periods + span 100 at 500 kS/s gave 25 kHz | E |
| `DE`, `DF` | `A9`, `AA` | R | 16 s | Span of those periods in samples; period = span / periods / rate | `08039A70` | E |
| `DA`-`DD` | `A5`-`A8` | R | 16 s | `DA`, `DB` CH1; `DC`, `DD` CH2: read by autoset | `08038A14` | E read, meaning open |
| `E0`/`E1`, `E9`/`EA` | `AB`, `AD`, `AC`, `AE` | R | 16 s | Positive pulse width | `08039DCC`; `PWIDth?` | E read |
| `E2`/`E3`, `EB`/`EC` | `AF`, `B1`, `B0`, `B2` | R | 16 s | Negative pulse width | `08039D20`; `NWIDth?` | E read |
| `E4`/`E5`, `ED`/`EE` | `B7`, `B9`, `B8`, `BA` | R | 16 s | Rise time | `0803A0BC`; `RTime?` | E read |
| `E6`/`E7`, `EF`/`F0` | `BB`, `BD`, `BC`, `BE` | R | 16 s | Fall time | `08039978`; `FTime?` | E read |
| `F4`/`F5`, `F6`/`F7` | `BF`, `C0` | R | 32 | RMS accumulator; wrong at one sample per column (200 ns/div and faster: a 1.24 V RMS sine read 0.73 or 1.77 V by phase, 2026-12-02), where we sum the screen values instead | `0803A040`; `RMS?` | E read |
| `68`/`69`, `6A`/`6B` | `67`, `68` | R | 32 | Sum for the average | `08038C22`; `AVERage?` | E read |
| `B0`, `B1` | `69`, `6A` | R | 16 s | Amplitude (top − base) in counts: `0x20` gave `VAMP?` 1.28 V | `08038824` | E |
| `B2`, `B3` | `6B`, `6C` | R | 16 s | Read by autoset (same indexes as the offset-correction writes) | `08038844` | E read, meaning open |
| `41`/`42`, `43`/`44` | `4B`, `4C` | R | 32 | Frequency counter: signal cycles, CH1 and CH2 (read only when `3C` is set) | `08039C98`, `08039BE6` | S |
| `45`/`46`, `47`/`48` | `4D`, `4E` | R | 32 | Frequency counter: gate length in clock periods | `08039CA8` | S |

Measured 2026-12-01 (the owner's bench script `frontcheck.py`): the gate counter keeps counting the live input while acquisition is
stopped (the firmware holds the last running count), and 180 reads around a cycle count of 65,536 showed no torn 16-bit
halves. Reg `29` with CH2 off: CH1 AC at 250 MS/s showed no comb with CH2's field at its own code or at CH1's.


The MCU only scales these (counts × V/div / 25, sample periods × rate); it does not compute them from samples.

**The period comparator must be written by the MCU** (found 2026-11-29, FreeHDS, from stock's
`08045528` and `emu-idle.log`). Our open firmware never wrote `D6`-`D9` or `F2`/`F3`. After a power cycle (FPGA
registers at reset), `:MEASurement:CH1:FREQuency?` on a 1 Vpp sine read 3-7x high at every timebase and trigger
level, while the captured samples had the right period: ±1-count noise on the sine's slow edge, with no
hysteresis band, counted as extra periods in `D4`. Earlier the same code read exactly 1 kHz, because stock's
values stayed in the FPGA across `mcuflash.py`'s core reset. Stock's formulas (above) were checked in
`fpgaemu.py` with set `62`/`63`/`E8` answers (e.g. max 12, min −13 → `D6` = 4, `D7` = −4; `E8` = `F30C` →
`F2` = `F50A`). The fix writes them every poll, outside `scope_init()`; to be confirmed on the scope.

**Scaling, from stock's code (`0803885C` and the routines it calls; checked 2026-11-29 by emulation with set
register answers, `fpgasweep.py --set`):** the width, rise and fall registers are (sum, count) pairs, not 32-bit
halves: `E0` sum in samples, `E1` count (valid 1-40), likewise `E2`/`E3`, `E4`/`E5`, `E6`/`E7` (CH2
`E9`-`F0`). Time = sum / count / rate (× the interpolation factor's inverse when it is > 1). Frequency =
rate × `D4` / `DE` (path taken when settings +0x3A9 = 0x55, as on this unit; else the counter `41`-`48`),
valid above 2 Hz and up to 30 MHz (`08018458`). Average = `68`/`69` / 600 − position; RMS = √(`F4`/`F5` / 600,
or / 300 at one sample per column), no position subtracted; VAMP = low byte of `B0`, unsigned; MAX/MIN minus the
position, clipped at ±100 counts (*likely* the screen). Volts = counts × (V/div / 25). The SCPI reply is the
on-screen text parsed back (`0802E608`): 4 significant digits, `%.4e` for volts and `%c%.4e` (a space, or
`<`/`>` when clipped) for frequency and times. Times are the shown number × 1e3, 1e6 or 1e9 for ms, us and ns,
so `PERiod` is in picoseconds only in the us display range. Emulated: `62` = `0x30`, `63` = `FFF0`, `B0` =
`0x20`, `68` = 6000, `F4` = 24000, `D4` = 5, `DE` = 1000, `E0`/`E1` = 100/2 at 1 ms/div, 1 V/div gave
`1.9200e+00`, `-6.4000e-01`, `1.2800e+00`, `4.0000e-01`, `2.5300e-01`, ` 2.5000e+03`, PERiod ` 4.0000e+08`,
PWIDth ` 1.0000e+08`.

**CH2 on this unit is saved with probe 10X**, so stock's SCPI CH2 scales are at the probe tip: `:CH2:SCALe 1V` is
100 mV/div at the BNC (range 3, the boot setting), 10-50 mV are refused. With that, CH2 uses CH1's gain-code table
(`58` bits 5:3) and its trim is record +0x2A2 + 2 × range (`5A` with both channels on): `03AA`, `03AD`,
`03AD`, `03AC`, `03A8`, `03AB`, `03B0` for 10 mV-1 V at the BNC (`sweep-vdiv.txt`, emulated).

### Reference waveforms

| Reg | T | Dir | Width | Meaning and encoding | Set by / evidence | Conf. |
|---|---|---|---|---|---|---|
| `72` | `55` | W | 16 | Reference slot being loaded, 0-3 | `08041B30` | S |
| `73` | `56` | W | 16 | Load gate: 1 before the data, 0 after | `08041B3C`, `08041BCE` | S |
| `74` | `57` | W | 16 | Column data: one word first, then 300 words, each `first value + (second value << 8)`: the column's two bytes | `08041B54`-`08041BAE` | S |
| `77`, `79`, `7B`, `7D` | `59`-`5C` | W | 16 | Per-slot value from the saved file (+0x0C); *likely* position | `0803F194`, `0803F964` | S |
| `78`, `7A`, `7C`, `7E` | `5D`-`60` | W | 16 | Per-slot value from the saved file (+0x10) | `0803F1AC`, `0803F97C` | S |
| `75` | `58` | W | 16 | Reference display mask, bits 0-3 (0 at boot: no `R%d.bin` files on this unit) | `080330D0` | E |
| `76` | `78` | W | 16 | Setting +0xA4 (0 at boot, 1 after autoset). Meaning open | `0801E546` | E value |

Tried on the scope (2026-12-02, `:DEBug:FPGA`): slot 0 loaded as stock does (`72` = 0, `73` = 1, 301 words of a sine to `74`,
`73` = 0), then `75` at 1, 15 and 255, `77` at 0 and `0x400`, `03` at 7: no trace on the panel or in the read-back, and `75`
reads back `FFFF`. Something else enables them (unknown); our reference waveforms are drawn by the MCU
([internals.md](../internals.md#reference-waveforms)).

### Signal generator

| Reg | T | Dir | Width | Meaning and encoding | Set by / evidence | Conf. |
|---|---|---|---|---|---|---|
| `90` | `8B` | W | 16 | Output on (1) / off (0) | `0802A46C`; `:CHANnel ON`; `:FUNCtion <mode>` also sets it | E |
| `B8` | `8C` | W | 16 | Always the complement of `90` (1 = off; 1 at boot before anything else) | same | E |
| `8B` | `87` | W | 16 | Waveform engine: 0 table (sine and the arbitrary shapes), 1 square, 2 ramp, 3 pulse | `08013DB8` | E |
| `83` | `85` | W | 16 | 1 = restart the table write address | `0801544C`, `0800F038` callers | E |
| `84` | `86` | W | 16 | Table data, 14-bit unsigned (`0000`-`3FFF`), 8192 writes (8191 for ramp); sine starts at `2000` and goes down | `0801550C` etc. | E |
| `80`-`82` | `7E` | W | 48 | DDS phase step = f × 2^48 / 125 MHz (1 kHz: `0000 8637 BD05`; 1 MHz: `020C 49BA 5E35`). Square mode writes a fixed `0E38 E38E 38E3` instead (step through the edge table) | `0800F018`, `0801FC1E` | E |
| `85`-`87`, `88`-`8A` | `8D`, `8E` | W | 48 | Square: half period in 8 ns steps minus 1, written to both (1 kHz: `F41A`; 100 kHz: `0267`) | `0801FB92`, `0801FBA0` | E |
| `8C`, `8D`, `8E` | `88`-`8A` | W | 16 | Written 0, then a computed value that was 0 in every test (sine, ramp). Meaning open | `08021D78` | E value |
| `5B` | `84` | W | 16 | Amplitude, a factor on the samples in the FPGA, not a DAC ([gateware-tracing.md](../gateware-tracing.md), V6.1.0): `29BE` at 1 V, `5390` at 2 V (calibration, record +0x470 …) | `0801F878` | E, calibration |
| `54` | `82` | W | 16 | Amplitude range value from the record: `2134` up to 500 mVpp open-circuit, `0A8C` above (record +0x46C/+0x46E; "Calibration formulas"). *Likely* an attenuator or gain setting | `0801E62C` | E, calibration |
| `56` | `83` | W | 16 | Offset DAC: `1B0B` at 0 V, `17B7` at +0.5 V, `1E4E` at −0.5 V (record +0x4A0) | `0801F952` | E, calibration |
| `AA` | `75` | W | 16 | Shadowed bits (`20001990`): bit 0 = meter mode (set by `:MODe DMM`, cleared every scope-loop pass), bit 1 = a meter function line | `080194A8`, `08014DBC` | E |

Table shapes seen (E): square = 2296 × `0000`, 1800-step rise, 2296 × `3FFF`, 1800-step fall; ramp = fall then
rise split by the symmetry; pulse = rise edge, high, fall edge, low in one 8192-entry period.

GPIO seen beside the registers (E): `:MODe DMM` drives PB7, PB6, PB8 high; `:MODe AG` sets PB9, `:MODe OSC`
clears it; **PB9 also goes high on Stop and low on Run**: it is the Play/Pause key's light, lit while low
(owner, by eye, 2026-11-29). Stock sets it up push-pull, 2 MHz (`0803F7B4`). No meter line moved during the emulated boot (saved mode: scope).

### Not used on this model, or unknown

| Reg | T | Notes | Conf. |
|---|---|---|---|
| `FE`/`FF` | `C1` | 32-bit `(device << 24) + (address << 16) + data`, 2 ms before and after: a serial bridge (*likely* to an ADC with registers, on other models). About 60 call sites (`0803C0B0`, self-calibration); none ran in emulation | S |
| `F9`/`FA`, `FA`/`FB` | `C2`, `C3` | 32-bit writes of 3 flag bits (`0803C4B4`, written twice 10 ms apart) and of one value (`08015ECC`). Same model-dependent code | S |
| `0A`, `0B`, `19`, `64`, `67` | `C4`, `C5`, `18`, `65`, `66` | In the table, no code found that uses them | S |
| `F8`, `76`, `8C`-`8E`, `E8`/`F1`/`F2`/`F3`, `DA`-`DD` | | Written or read as listed above; meaning open | |

## Sequences

All from emulation logs (`out/firmware/emu-boot.log`, `fpgasweep.py --full`).

### Boot (stock, to the first main-loop pass)

1. PA1 high. Read `49` until 1. `B8` = 1 (generator off), `F8` = 1.
2. Default settings, once per channel (before `table.bin` is read): front end (`37`, `38`, `29`, `59`, `5A`, `50`
   or `51`, `B2`-`B7`, `33`-`36`), then a full acquisition setup (below) with default numbers; `2A`, `58`.
3. `table.bin` loaded; `2D` = 0; `D0` = `0x12`, `D1` = 1; two more full setups with the saved settings.
4. `2C` = 0, `76` = 0, `2B` = 0, trigger word `31`/`32`, `2F`, levels `33`-`36`, `75` = 0.
5. Generator: `83` = 1, 8192 × `84`, `85`-`8A`, `80`-`82`, `54`, `5B`, `56`, `8B`, `90` = 0, `B8` = 1.
6. `FC` list (48 writes), first LCD frame (`02` = 1, 19200 × `01`, `02` = 0), `AA` = 0, palette `C0`-`CD`.
7. Main loop, every pass: frame, `AD` (backlight), `AA`, max/min reads and `D6`-`D9`, `F2`/`F3`; then the
   status reads `3E` and `3C`; `AE`/`7F` back to 0 when their timer ends.

### Full acquisition setup and start (`0804132C(0)`)

Order as written; this is what every timebase, depth, channel on/off, sweep or run command ends in.

1. `27` = channel mask.
2. `03` = 3 (1 if a Normal/Single capture has not triggered yet).
3. `26` = roll flag, only when it changes.
4. `14` = rate multiplier, `12`/`13` = divider.
5. `22`/`23` fine shift, `1C`/`1D` window start, `1E`/`1F` samples per column, `20`/`21` value count.
6. `15`/`16` pre-trigger, `17`/`18` post-trigger, `1A`/`1B` record length.
7. `25` interpolation, `24`.
8. `60` = 0, `61` = `0x12B`; `6C` = `0x400`, `6E` = 0, `70` = 0, `6D` = `0x400`, `6F` = 0, `71` = 0.
9. **`10` = 1.** Then `27` again.

Trigger settings are separate and may come before or after: `31`/`32`, `2F` (`08041BE8`), `33`-`36`
(`08021278`). A sweep change writes the trigger word, `2D` = 0, then the full setup.

### One capture and reading it back

Single capture, as stock does it for `:TRIGger:SWEep SINGle` (E up to the wait; the completion flag is
*likely*):

1. `31`/`32` = `0x2000 | edge | source << 14`, `2F` = coupling, levels `33`/`34` (or `35`/`36`).
2. `2D` = 0, then the full setup ending in `10` = 1.
3. Poll `3E` until it reads 1 (stopped) and `3C` for "triggered". Stock polls once per main-loop pass, with
   no timeout.

Screen points (600 per channel), as `:DATa:WAVe:SCReen:CHn?` does it (`0803F1E8`, E):

1. `3A` = 1.
2. If stopped or waiting for a trigger: `11` = 1 (the FPGA resamples the stored record).
3. Poll `3B` until 1 (1 ms apart, give up after 1000).
4. One discarded read of `4B` (CH1) or `4C` (CH2), then 600 reads: each value is the low byte, signed.
5. `4D` = 1.

Whole record (`08023F00`, the CSV export; S):

1. `39` = 1; poll `4E` until 1.
2. Window: `22`/`23` = 0, `1C`/`1D` = 0, `1E`/`1F` = 1, `20`/`21` = record length, `25` = 1; `11` = 1 when
   stopped or waiting.
3. `3A` = 1; poll `3B` until 1.
4. Per channel, in blocks of at most 600: two discarded reads, then the block's reads of `4B` or `4C`.
5. `39` = 0, `4D` = 1; if it was running, a full setup (`10` = 1) to resume.

Volts = (value − position) × V/div / 25, as in the owner's bench notes, `hds25s/docs/protocol.md`; the position is the one written to `37`/`38`.

### Timebase, horizontal position, depth

- Running: the full setup with new `12`-`14`, `1C`, `1E`, `20`, `22`, `25` (table above); `15`/`17` carry the
  horizontal offset. Then `10` = 1. The horizontal position in full (running, stopped pan, roll, limits, keys):
  [`horizontal-position.md`](horizontal-position.md).
- Stopped (`0804132C(1)`): only the window is rewritten (`03`, `22`, `1C`, `1E`, `20`, `25`, `24`, `27`,
  `60`, `61`, `6C`-`71`), then **`11` = 1**: the stored record is redrawn zoomed or panned. A V/div change while
  stopped changes `6C`/`6D` (display gain) the same way.

### Trigger

- Edge: `31` bit 0. Source: `31` bit 14. Sweep: `31` bits 13:12 plus a full setup. Coupling: `2F`.
- Level: `33`/`34` (CH1) or `35`/`36` (CH2), recomputed whenever the level, V/div or position changes.

### Vertical

- V/div: `59`, `5A` (trim), `AE` = 1 and `7F` = 1, 100 ms later `2A` (attenuator) and `58` (gain), `37`, `38`,
  `29`, `50`/`51` (position DAC for the new range) with `B2`-`B7`, levels `33`-`36`, the last six twice; `AE`/`7F` = 0
  400 ms after `2A` (the main loop, every pass afterwards). One channel on: both trims; two: that channel's only.
- Position: `37`/`38`, `29`, `50` or `51`, levels.
- Coupling: `37`, `38`, `29`, `59`, `5A`.
- Channel on/off: `27`, front-end set for both channels (single-channel values differ: `59`/`5A`, `B2`-`B7`),
  then a full setup (the rate mode can change).

### Generator

- On/off: `90` and `B8` (complement).
- New shape: `83` = 1, 8192 × `84`, shape-specific registers (`85`-`8A` square; `8C`-`8E` sine and ramp),
  `80`-`82`, `54`, `5B`, `56`, `8B`, `90` = 1, `B8` = 0. The sine table is the slow one in stock (computed point
  by point, far longer than the other shapes in emulation).
- Frequency: `80`-`82` only (sine); square rewrites its table and `85`-`8A`; pulse rewrites its table (duty,
  width and edge times are in the table).
- Amplitude: `5B` (and `54` on a range change). Offset: `56`. Load: nothing (display only, as measured).

## Calibration record: what feeds which register

`fpgacaldep.py` (E), offsets in the 0x674-byte record (RAM `20001E30` + offset; in `table.bin` at 0x1C0 +
offset):

| Record offset | Register | |
|---|---|---|
| `1E6` | (`5A`) | `55`: +0x668 is valid (V3.3.3 to V8; else it can hold anything) |
| `1EA` | `D0` | one byte, `0x12` |
| `668` | `5A` | signed: the second ADC half's trim less the first's, one channel on |
| `200`-`21F`, `240`-`25F` | `50` | CH1 position DAC: two tables (*likely* zero and gain) |
| `220`-`23F`, `260`-`27F` | `51` | CH2 |
| `280`-`29F` | `59` | CH1 per-range trim, value used as stored |
| `2A0`-`2BF` | `5A` | CH2 |
| `2BA`-`469` (rows 0-2), `53C`, `5CC` (rows 3, 4) | `22`/`23`, `24` | trigger delay per rate mode and column step (`08038EA4`); layout under "Calibration formulas" |
| `07E` | `5B` | flatness mode flag (1 on this unit) |
| `1EC`-`1F8` | `5B` | generator flatness, 1-30 MHz |
| `46A`-`46F` | `54` | generator: number of amplitude ranges, `54` value per range |
| `476`-`48F` | `5B` | generator amplitude points |
| `4A0`-`4AF` | `56` | generator offset |
| `4B0`, `4B8` | `B2`/`B3` | interleave offset (static: `08023338`) |

## Calibration formulas

Decoded 2026-11-29 from the stock app (static, with emulation to check), so our firmware can compute these
registers for any unit. `tools/re/calformulas.py` implements every formula below, step for step (C truncation,
float32 where stock uses single precision). It reads the record from `gd32f303-flash-a.bin`, or from a
`table.bin` with `--table`. `calformulas.py check` runs this unit's cases.
"Record +x" is the 0x674-byte TXT record (MCU flash `0807D800`, RAM `20001E30`). "Settings +x" is the block at
`20001C70`; the record follows it in RAM, so settings +x = record +(x − 0x1C0). Integer division truncates toward
zero, and division by zero gives 0 (Cortex-M `sdiv`).

### Generator: `54`, `5B`, `56` (`0801E554`)

One function writes all three: `54` at `0801E62C`, `5B` at `0801F878`, `56` at `0801F8EC` (output on) or
`0801F952` (output off). Nothing else writes them. Inputs from the settings:

| Settings | Meaning |
|---|---|
| +0x158 (int) | Amplitude in mV **peak-to-peak at the load**: the value SCPI and the screen show |
| +0x164 (int) | Offset in mV at the load |
| +0x148 (double) | Frequency in **µHz** (`:FUNCtion:FREQuency 12000000` stored 1e13: sine capped at 10 MHz) |
| +0x1A0 | Output on (1): also read beside the `90` writer (`0802A470`) |
| +0x1A4, +0x1AC | 1 = High-Z; else the load in ohms |

1. **Load** (`080182E4`). Stock converts to the open-circuit voltage of a 50 Ω source: d = 1.0 for High-Z (or
   when `2000053C` = 1), else d = R / (R + 50). Then A = trunc(amplitude / d) and O = trunc(offset / d), both
   in mV. With 50 Ω the stored amplitude is halved and the DAC values stay the same. That is why "load is a
   display setting" (`protocol.md`). **The calibration is in open-circuit Vpp**: 1 V gave 1.024 Vpp at 1 MΩ
   (`protocol.md`).
2. **Range and `54`.** N = u16 record +0x46A (2 here). The points P_k = (x_k, y_k) are u16 pairs at record
   +0x476 + 4k, k = 0 … 2N. Let i be the first k < 2N with x_k ≥ A (i = 2N if none). Then **`54` = u16 record
   +0x46C + 2·(i div 2)**. On this unit the points are (20, 1196), (500, 29749), (501, 5344), (5000, 53512), so
   **A ≤ 500 mV uses range 0 (`54` = `2134`), 501-5000 mV range 1 (`0A8C`)**, and above 5000 mV
   `54` = `5B` = `FFFF` (record +0x470/+0x488, erased).
3. **Amplitude DAC before flatness**: D = y_i if i is even (below x_0, or exactly at a range's first point), else
   D = (A − x_{i−1})·(y_i − y_{i−1}) / (x_i − x_{i−1}) + y_{i−1}. This is linear within a range, and the range
   switch gives the second point pair its own gain. Below x_0 (20 mV here) stock holds y_0: 10 and 15 mVpp came out
   as 20 mVpp. Ours (`gen.c`) scales the `5B` of x_0 by A/x_0, as range 0's line meets 0 within 6 codes: 10, 12, 15 and
   19 mVpp measured 9.8, 11.9, 14.8 and 18.7 mVpp (2026-12-02, CH2 at 10 mV/div).
4. **Flatness** (record +0x7E = 1, as here): c = f32 correction in 0.01 %, from the frequency f in µHz. Between
   the band edges e = 1, 5, 10, 15, 20, 25, 30 MHz the record words are w = +0x1EE, +0x1F0, +0x1F2, +0x1F4,
   +0x1F6, +0x1F8, +0x1EC (0, 72, 281, 602, 1019, 1531, 2210 here). Below 1 MHz c = 0. Above 30 MHz
   c = w(30). In between, c = w(e) + (f − e)/1e10 · (w(next) − w(e)) / span, with span = 400 for 1-5 MHz and 500
   otherwise (10 kHz units). Stock tests each edge as "f ≤ e − 1 µHz". Then **`5B` = trunc(f32(D) ·
   (c/10000 + 1))**, clamped to 0 … `FFFF` (`0801F788`-`0801F866`).
   With the flag ≠ 1, stock adds trunc((A − 500)·c/1500) counts for A > 500 instead (float32, `0801F808`). That
   uses the same table, but stops at 25 MHz unless the model string has 'E' or 'U' (`08016B98`, `08016C68`;
   `0801F2AA`). It is not reachable here and only partly read (*likely*).
5. **Offset DAC `56`**: two int32 points at record +0x4A0: (x0, y0, x1, y1) = (−1000 mV, 8626), (+1000 mV, 5219)
   here. V = O when the output is on, else 0. **`56` = (V − x0)·(y1 − y0)/(x1 − x0) + y0**, low 16 bits,
   extrapolated beyond ±1 V, independent of amplitude, range and frequency.

So the output is *likely* `5B` × (range gain) as the waveform amplitude, with `54` the attenuator or gain
setting, and `56` a separate offset DAC with a negative slope (≈ −1.70 counts/mV here).
`:FUNCtion:OFFSet -0.5` stores −490 mV: that is the known SCPI truncation, not calibration.

### Trigger-delay compensation: `22`/`23`, `24` (`08038EA4`, `0803B758`)

`0804132C` calls `0803B758` (which zeroes the fine sum at `20000164` and adds the horizontal-offset part), then
`08038EA4`. Its return value goes to `22`/`23` (32-bit, sign-extended), and `20000164` goes to `24` (low 16
bits). Stock's own debug strings (`080392E8`-`080393B0`, `Acquisition.c`) name the quantities: zip_ratio
(samples per column, `1E`), interpolation_ratio (`25`), adc_data_per_fgpaCLK_original_index (row),
ratio_index (entry), coarse and fine.

1. **Row** (rate mode): s = trunc(8 ns × rate) = ADC samples per 125 MHz FPGA clock, from the rate table
   `08046AA4` at timebase +8. The row is the position of s in {0, 1, 2, 4} (`08046DD4`), 4 if absent. **Row 0
   below 125 MS/s, row 1 at 125 MS/s, row 2 at 250 MS/s**; rows 3 and 4 (500 MS/s and 1 GS/s models) are never
   used here, and those record bytes hold unrelated data on this unit.
2. **Entry**: if zip < 2, idx = 22 + position of the interpolation ratio in
   {0, 1, 2, 3, 4, 5, 7, 8, 10, 13, 20, 25, 40, 50, 80, 100} (`08046D98`; 38 if absent). Else idx = position of
   zip in {2, 3, 4, 5, 8, 10, 13, 20, 25, 40, 50, 80, 100, 125, 200, 250, 400, 500, 800, 1000, 1250, 2000}
   (`08046DA8`; 22 if absent).
3. **(coarse, fine)** = two int16 at record + base + 4·idx: base = +0x2BA + 0x90·row for rows 0-2 (36 entries
   each, up to +0x469), +0x53C for row 3, +0x5CC for row 4.
4. **`22`/`23` = s16(start + coarse − 16·[8K depth])**: start = trunc(−8 × samples per column) when the
   interpolation ratio is < 2, else 0. The 8K test is settings +0x79 = 1. Models with "10" at record
   +0x40 add ±1 steps (`08039266`-`080394AA`); not this one.
5. **`24` = (fine0 + fine) & `FFFF`**, with fine counted only when zip < 2 (stock zeroes it otherwise, below). For
   a running acquisition: fine0 = 0 unless columns per sample c (= the interpolation ratio) > 1.1. Then
   n = trunc(c·s), h = the horizontal offset in display columns (settings +0x80, 25 per division),
   m = (150 − h) rem n (or |h + 150| rem n when h < −150), and fine0 = −(n − m), or 0 when m = 0. When s > 1
   and n is 20 or 4, fine0 += c (only in the h ≥ −150 branch). Below 125 MS/s n = 0 and the division by zero
   gives fine0 = 150 − h. That explains the boot-time default `24` = `0096` in `swd-boot.log`, written before
   the settings are loaded. A stopped record (pan) uses −(pan position rem c) instead (`0803BA70`, *likely*,
   not modelled). Models with "_LS" and "20" use other branches (`0803B80E`, not modelled).

Units are open (*likely* `22` in ADC samples, `24` in interpolated sub-steps); the open-questions test
(shift them by hand on a stopped edge) still applies.

**Stock writes into its RAM copy of the record** (`20001E30`) on every lookup (`0803916E`-`0803924C`):

- With zip ≥ 2 it zeroes the fine value of the entry it used.
- For rows 0-2 it writes (coarse, fine) = (−31, 22) to row 2 entry 35 (+0x466/+0x468), unless the model has
  "_LS" and "20".
- For row 3 it writes (−57, 0) to entry 33 (+0x5C0), unless "_LS".
- In a calibration mode (`2000016C` = 1) the entry is replaced by the working values at `20000168`/`2000016A`,
  with anything beyond ±5000 replaced by 0. This is *likely* the trigger-delay self-calibration filling the
  table.

On this unit the normal-mode writes change nothing: every fine value at a zip entry is already 0, +0x466 already
holds (−31, 22), and row 3 is never used. They matter only on another unit, or if `table.bin` (saved from RAM,
*likely*) drifts from the MCU-flash record. Our firmware should apply the same overrides when it reads the
table, so it matches stock on any unit. It must not write the record.

**Fast timebases on hardware.** `swd-sweep.txt` fits the same formula if the samples-per-column float at
`20001BF0` holds a value the emulator doesn't produce (*likely*):

- 5 ns: `1E` = `7FFFFFFF` (saturated) and `22` = −16. The start value saturates and s16 of it is 0; entry 22 of
  row 2 is (0, 0).
- 2 µs: `1E` = `212D0`. A float near 135888.9 gives −8 × that = `6979` after s16, and −16 gives `6969`.
- 200 ns: −39 needs start = −1, i.e. 0.125 samples per column.

So the lookup is right, and the difference sits upstream in the window computation, after the `D4` read noted
under "Checked on the scope".

### Trigger level: `33`-`36` (`08021278`)

The level is kept per channel and per trigger coupling (DC, AC) as an int in counts: settings +0x44 + 8·channel +
4·coupling (settings +0x41). That is L = trunc(level / (V/div) × 25) + channel position (`37`/`38`), the same
scale as the samples (volts = (count − position) × V/div / 25). It is clamped at ±100 counts (±4 div: 20 V at
2 V/div became 8.00 V), *likely* on the screen position. Rising edge (settings +0x42 = 0): **upper `33` = L,
lower `34` = L − 12**. Falling: upper = L + 12, lower = L. CH2 uses `35`/`36`. A 12-count hysteresis is 0.48 div.
An edge change alone rewrites only `31`, so the band stays on the old side until the level, V/div or position
next changes (*likely* a stock quirk; our firmware should rewrite both).

480 mV at 1 V/div is L = 12 counts (`000C`/`0000`, as in `swd-boot.log`). A 0.7 Vpp sine centred at 0 V
spans ±8.75 counts: it crosses the lower threshold (0) but never reaches the upper one (12). If the FPGA needs
the upper threshold, that sine cannot trigger. Since the scope reported a trigger, *likely* the FPGA fires on
the lower threshold, or the "triggered" state came from Auto sweep. Check: Normal sweep with the level at
+0.4 V, then +0.2 V, on a 0.7 Vpp sine.

### Predicted and stock values (this unit)

| Setting | Register | `calformulas.py` | Stock | Source |
|---|---|---|---|---|
| Saved: 1 Vpp, 0 V, 100 kHz, output off | `54`, `5B`, `56` | `0A8C`, `29BE`, `1B0B` | same | `swd-boot.log` |
| 2 Vpp, 1 Hz | `5B` | `5390` | same | E |
| 0.1 Vpp | `54`, `5B` | `2134`, `1742` | same | E |
| Offset +0.5 V / −0.49 V, output on | `56` | `17B7` / `1E4E` | same | E |
| 1 Vpp at 12 / 27.5 / 40 MHz | `5B` | `2B73` / `318C` / `32F7` | same | E (direct call) |
| 1 Vpp into 50 Ω (stored 0.5 V) | `5B` | `5390` | same | E |
| 1 ms, 20 µs, 100 µs … 50 ms (zip 20) | `22` | −147 | same | `swd-sweep.txt`, E |
| 5 µs, 10 µs, 50 µs (zip 25) | `22` | −177 | same | `swd-sweep.txt` (5 µs), E |
| 2 µs, 1 µs, 500 ns, 200 ns (250 MS/s, zip 20/10/5/2) | `22` | −154, −93, −64, −49 | same in E; hardware differs (above) | E |
| 100, 50, 20, 10, 5 ns (interp 1/2/5/10/20) | `22`, `24` | −46, −137, −76, −55, −66; `24` 0, 0, 0, `0005`, `FFFA` | same in E | E |
| 1 ms at 4K | `22` | −71 | same | E |
| 1 ms, 8K | `24` | 0 | same | `swd-boot.log`, E |
| 480 mV at 1 V/div, rising | `33`, `34` | `000C`, `0000` | same | `swd-boot.log`, E |

Beyond these 48 fixed cases (`check`), 1000 random generator settings (amplitude 0-6 V, offset ±4 V,
0-42 MHz, load, output state) and 400 random trigger-delay settings (rate, zip, interpolation, depth, offset
±400 columns) gave the same values as stock's own functions called in the emulator.

## Emulation model

`fpgamodel.py` answers: `49` = 1, `3B` = `4A` = `4E` = 1, `3E` = the last value written to `2D`, `4B`/`4C` = a
test sine restarted by `3A`; every other read is 0 unless set with `fpgasweep.py --set`. Also stubbed: clocks,
ADC0 (battery `0xD00`; `0xC00` shows "Low Battery"), key matrix idle, SPI flashes, busy delay. The meter chip
(USART1) is absent: `:MODe DMM`/`AG` take several emulated seconds waiting for it. With all-zero measurement
reads the UI shows "Vpp=0.000mV", so the measurement paths ran only as far as their first read.

## Open questions

| Question | Cheapest check on hardware |
|---|---|
| Does `3E` go to 1 by itself when a single capture completes? Are `3C`/`3E` latched or live? | SWD: read `20000158` and `20000190` (stock's copies) while arming Single; no FPGA read needed |
| Do the discarded reads of `4B`/`4C` (1 for the screen, 2 per deep block) drop real samples? | Our firmware: stop on a ramp from the generator, read the record twice with different block sizes |
| ~~Are the 600 screen values two per column?~~ **Settled 2026-11-29: 300 (max, min) pairs**, the first of each pair always ≥ the second on rising and falling slopes (our image 3, 1 kHz loopback at 1 ms/div, sample mode, `out/open-sine.csv`). Values 300-599 when `20` = 300: a repeat of 0-299 (scope, 2026-11-30) | Fast-edge loopback; compare against a deep read |
| ~~Is pixel value 0 the key colour?~~ **Settled 2026-11-29: yes.** Does `03` bit 1 switch the trace layer? | Toggle `03` between 1 and 3 under a test frame |
| What do `10` and `11` need beforehand (order, delays)? Stock writes them last, with no delay | SWD breakpoint log on `080153EE`/`080153FA` (watchdog frozen) while changing the timebase: compare with `emu-boot.log` |
| `22`/`23`, `24` units | Shift them by hand on a stopped edge and watch the trace move |
| ~~`14` = 2: interleaved single channel?~~ **Yes** (125 MHz line, -44 dB, in the 250 MS/s deep record, 2026-11-30). Sensitivity of `B3`, `5A` and `D0`, which half is odd or even in the record | the owner's bench script `ilvcheck.py` with `:DEBug:ILV` steps |
| `AE`/`7F`: what they hold in the capture; whether the relays latch | Read the relays' marking; the supply current at 200 and 500 mV/div |
| `D0`/`D1`, `76`, `86` and `CE` (V6.1.0 takes writes there), `3D` and `40` (it answers reads), `8C`-`8E`, `E8`/`F1`/`F2`/`F3` | SWD log during the matching menu action (trigger 50%, autoset, generator modulation if any) |
| Generator square: why a fixed `80`-`82`. (`85`/`88` = 125 MHz / 2f - 10 read 1000.0 Hz and 99999.7 Hz on the 4000X; the half period is whole 8 ns steps, so 5 MHz gave 4.808 MHz: ours uses the pulse table from 10 kHz, 2026-12-02) | `0801FB20` has the arithmetic |
| Measurement register scaling (`E0`-`F7`, `68`-`6B`) | Read them over SWD through stock's own variables with a known signal, or from our firmware |
| Real values of everything marked calibration | SWD log of one stock boot plus a V/div and timebase sweep gives the unit's actual numbers: must equal `emu-boot.log`, since the emulator used this unit's `dataflash.bin` |

The single most useful hardware step: **log index and value at the four write accessors during a stock boot
and a timebase sweep, and diff against the emulator's logs.** A match validates the emulator (and with it every
E row); a difference shows which input the emulator lacks.
