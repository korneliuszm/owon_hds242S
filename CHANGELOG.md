# Changelog

Versions are the main image's (`*IDN?`'s last field, System > About): X.Y.Z from 0.15.0 (headings `## X.Y.Z (date)`, tags
`vX.Y.Z`), X.Y up to 0.14. The loader has its own number (`loader V<n>`).
History was squashed on 2026-11-30 and again on 2026-12-01 (the old commits: tags `pre-squash-20261130`, `pre-squash-20261201`).

## Unreleased

- Merged FreeHDS 0.25.0 and 0.26.0 into the HDS242S V12 version (below): the I2C trigger and CIC2 high resolution with their
  FPGA image, clearer measurement and cursor readouts, thin trace on by default. Our flash layout stays (updates over USB),
  and the settings record grows to 352 bytes: the I2C trigger's block follows the generator's Timed block. Loader V29: the scope takes it over V28 by itself.
- **About 30 KB more room in the fast flash and quicker drawing** (from FreeHDS after 0.25.0): the fonts are stored without
  their repeated and blank rows, and constants and functions that run rarely are linked past the fast flash. Every picture
  is the same.
- **The decoder no longer reads an idle line's noise as bytes**: UART, RS-232, and RS-485 or Modbus with a Receiver input need a
  swing of 1 V at the probe's tip (or 4 divisions on a finer V/div), else "no signal". CH1 - CH2, LIN and CAN are as before.
- **Modbus diagnostics record again under FreeHDS's own FPGA design** (HDS242S V12): every count stayed 0, as its record reader
  gave no time of the record, and the decode log dated its frames by the same missing time. Found on the scope 2026-12-25.
- **X-Y and component tester** (HDS242S V12): Analyze > X-Y. X-Y draws CH1 against CH2. Component drives a part from Gen Out
  through one resistor (CH1 on Gen Out, CH2 on the part) and shows its current-voltage curve and what it is: resistor, capacitor,
  inductor, diode. `:XY:DISPlay`, `:XY:FREQuency`, `:XY:RESistor`. Tried on the V12 with a 47 nF capacitor.
- `:DEBug:CHIP?`: the MCU's flash and SRAM sizes, its device ID, and whether a probe has debugged it since power-on.
- **Thin trace** (FreeHDS's own FPGA design, needs the image of release `thin-trace-test1` or later; by Korneliusz, issue #10; merged from FreeHDS's `thin-trace` branch; checked by its author on an HDS242S, and on the V12): Settings > Display > Thin trace, or
  `DISP:CONT THINTRACE,ON`, draws the traces with a pen of one pixel instead of three. Off by default, kept over power-off;
  muted with an older FPGA image.
- **The OpenOSC Panel's Decoder shows what the scope decodes**, for every protocol: `DEC:RES?` and `DEC:DATA?` now answer in OpenOSC's
  forms (18 fields; CSV with named columns, a row a frame or transaction). Their earlier replies are `DEC:RES:RAW?` and `DEC:DATA:RAW?`.

- Meter: a **battery test**, the first row of the meter's Settings (System, then F1). It notices the battery by itself, names what it is by its voltage (AA / AAA, Li-ion 18650,
  lithium packs 2S, 3S, 4S and 6S) and shows a large battery with a coloured bar and a face: green, yellow or red. The kind and the voltage stand small under it. It also tells no
  battery, one the wrong way round, and a voltage it can't place. F1 or Back goes to DC V. `CONF:BATT`. It was on F4 for two days: F1, F3 and F4 are FreeHDS's own again (F4 mV, or mA and
  the 4-20 mA loop from a current function).

- Generator: shape **Timed**, a pulse given by its high and its low time, each a number with its unit (us, ms or s; 1 us to
  9999.999 s): 1 s in every 30, or 1 ms in every 10, exact to 8 ns. Amplitude, offset and load work as for the other shapes.
  `SOUR:FUNC TIM`, `SOUR:TIM:HIGH`, `SOUR:TIM:LOW`. The times are kept in the settings; an older build plays the pulse instead.

- Merged FreeHDS 0.24.0 into the HDS242S V12 version: the UART trigger (with that release's FPGA image) and its other changes, below.
  `:SBUS1:UART:TRIGger:BASE` and `DEC:UART:RAD` stay two settings: the trigger's value and the decoder's display.
- Merged FreeHDS 0.23.0 into the HDS242S V12 version, run on one unit, under Owon's FPGA design and under ours. The V12 board keeps Owon's:
  the scope still refuses to install our FPGA image by itself there, and only `tools/gateware.py` writes it. What changes for a V12 owner:
  - The decode logs moved to `0x607000`-`0x696FFF` (the FPGA image is kept where they were), so logs recorded before are no longer listed;
    fetch them first. The meter logs' ring is 12 % smaller (1,031 sectors).
  - `DEC:UART:FORM` and `DEC:UART:RAD` set the same thing, Decode > Show as. Settings written by the V12 version are read.
  - The triangle goes up to 25 MHz as the other shapes.
  - Loader V28: it draws through the panel port of our FPGA design too.

- HDS242S V12: the Modbus diagnostics take 1.7 KB less flash, and 2.6 KB of the fast flash is free again (their
  pages' strings and tables now sit with their code past it). The pages and SCPI replies are unchanged.

- Generator: every shape goes up to 25 MHz (owner, 2026-12-21): square and pulse from 10 MHz, ramp and the library from
  1 MHz. The sine stays at 25 MHz. At 25 MHz a period is 5 samples of the 125 MS/s DAC and the output stage's edges are
  10-20 ns, so square, pulse, ramp and library shapes are far from their form at the top of the range.

- HDS242S V12: Decode > Diagnostics for passive Modbus RTU sessions. Per-device errors, same-record
  response timing, register changes and CSV export with `tools/host/mbdiag.py`.
  Shares records with Decode Log and preserves its file format. Its pages are tables with ruled rows and columns in
  the menus' fonts, colours and key cards; response times in milliseconds.

- Decode log (owner, 2026-12-20; HDS242S V12 first): Decode > Log (`:DECode:LOG:STATe ON`) stores every frame the decoder reads
  into the data flash `0x170000`-`0x1FFFFF` (576 KB, up to 8 logs), until the area is full: Modbus RTU and UART as frames
  (time in microseconds, duration, baud, the bytes, flags for a bad CRC, a frame cut by the record's edge, framing and parity
  errors), the other decoders item by item, and a gap record for each stretch the FPGA recorded nothing (windows, microseconds,
  bytes lost). `tools/host/declog.py` fetches a log and writes CSV or hex lines (`docs/scpi.md` "Decode log"). While it runs the
  decoder reads back to back (the scope still draws twice a second), and a read waits for a whole record (`deep_set_fresh`).
- USB drive: each decode log is a file `DLOGnnn.BIN` (the log as stored in the flash, up to 9; the volume grows by 648 clusters of
  its fixed layout). `tools/host/declog.py csv DLOG001.BIN` turns it into CSV on the PC, no SCPI needed.
- Fix: a decode read of a running acquisition could return the last record's tail behind the new samples (it waited too
  briefly); only the decode log asks for the longer wait.
- USB drive: `SETTINGS.TXT` is 2,048 bytes (it was 1,024): its last lines were cut off.
- FFT view on the scope (HDS242S V12 only; owner, 2026-12-20): Analyze > FFT > Show draws the spectrum of CH1 or CH2
  in place of the waveform, from a 1K, 2K or 4K point record read about 2.5 times a second while running, or once on
  Stop and on a setting change. Hann, Blackman or rectangular window, dBV (10 dB/div) or linear Vrms, a top level in
  Auto or from a list, a frequency marker (on the peak, or moved by Left/Right) and the peak read out. Real FFT in float
  with no libm; its 22 KB work area sits in the upper RAM bank (`.fftram`). No stored settings yet. `:FFT:*` commands:
  `DISP`, `SOUR`, `WIND`, `POIN`, `UNIT`, `REF`, `RANG`, `MARK` and the queries `:FFT:PEAK?` (Hz, dBV, Vrms),
  `:FFT:MARK:DATA?` and `:FFT:INFO?`. Checked on the unit: a 10 kHz sine reads 10.008 kHz, and the level follows the
  generator within 1 % of the scope's own RMS.
- USART0's receive pin (PA10) has its pull-up on in the main image: on a unit without the BLE bridge (the HDS242S tried
  first) a floating line could read noise as commands, or as XOFF, which pauses replies to the bridge. With a bridge
  fitted nothing changes: it drives the line. The loaders keep it floating (unchanged, so no loader update).
- Decode > Show as (`DEC:UART:RAD HEX|ASC|DEC`): UART, RS-232 and RS-485 data in hex, ASCII or decimal (owner,
  2026-12-20), kept over power-off: the settings record grows to 144 bytes (a sixth block; older records show hex).
- UART decode of a stream sent back to back (no idle a frame long in the record) syncs on a real start bit: of the
  falling edges within the first three frames, the one whose decode of the record has the fewest framing errors. Before,
  a record starting inside a character showed a few wrong bytes, some unflagged.
- Meter: a bargraph under the reading (|reading| over the range's full scale, ticks every tenth, red on OL and in current
  modes); not in continuity and diode, which have no scale (owner, 2026-12-20).
- A range change's attenuator relay pulse ends on time during a record read too (deep reads poll it while they wait),
  and decode skips its capture while the relays switch: on the HDS242S, 2 <-> 5 V/div (10x probe) with decode on
  held the coils through a 1 s timeout.
- Decode's running list sizes each box to its text: three-digit decimal values showed as empty boxes.
- HDS242S V12 board (`FREEHDS_BOARD=HDS242S_V12`): the screen keeps within its FPGA's 8192-run frame store (a solid
  measurement strip, a leaner meter trend, a test of every preview screen); deep reads repeat `11` = 1 while waiting for
  `4E` (decode timed out); decode is "too slow" without reading for records over 350 ms, and spaces its captures by
  three times their time, and starts 4 s after power-on. A frame that would still overflow (a box such as About or the
  self-calibration prompt over a busy scope screen) is counted first and sent lean: without the strips, references,
  decode lines and the menu under the box. Notes in `hds242s/docs/port-v12-differences.md`.

## 0.26.0 (2026-12-25)

- **I2C trigger** (FreeHDS's own FPGA design; with this release's image, with 0.25.0's the menu doesn't offer it; checked on an HDS242S from 100 kHz to 3.4 MHz): Trigger > Type I2C, with SDA and SCL on CH1 and
  CH2, triggers on a START, a STOP, a repeated START, an address, a data byte or a byte nobody acknowledged ([user guide](docs/user-guide.md#i2c-trigger)). Address, read or write, the byte's value
  and comparison, its place after the address and the acknowledge can be asked for; SDA's channel is the decoder's. SCPI: `TRIG:MODE I2C` and `:TRIGger:I2C:*`
  ([scpi.md](docs/scpi.md#i2c-trigger)).
- **For hosts: the UART trigger's commands of 0.24.0 and 0.25.0 have new names**, and the old ones are gone: `TRIG:MODE SBUS1` is `TRIG:MODE UART`, `:SBUS1:UART:TRIGger:*` is `:TRIGger:UART:*`.
- **High resolution shows far fewer false signals** (FreeHDS's own FPGA design; with this release's image; checked on an HDS242S: 385 kHz at 1 ms/div 22 dB weaker, 11 dB before): Acquire > Mode Hi-res now filters where it took a plain mean, to
  2 s/div. A signal too fast for the record used to appear as a slow one that isn't there; it is now weaker by twice the dB (0.9 of the sample rate: 37 dB instead of 19). Noise falls by a further fifth, and an
  edge stands exactly where Sample mode has it. A signal at a quarter of the sample rate reads 19 % low (10 % before). No new setting; with 0.25.0's image all is as it was.
- **Thin trace is on by default** (FreeHDS's own FPGA design): on a new install and after Restore defaults. An updated scope keeps its setting, which was off unless you turned it on: Settings > Display > Thin trace.
- **An I2C address shows in a narrow box:** where `50W` doesn't fit the decode strip's box, it shows `50` instead of nothing.
- **The UART trigger is in the middle of its bit:** the FPGA's own delay of 56 ns is taken off, so its place in the record is that much earlier.
- **The settings record is 336 bytes** (312 before). Going back to 0.20.0 or later keeps every setting that version knows; the I2C trigger is Edge there. `SETTINGS.TXT` on the USB drive is 4 KB long
  (2 before).
- **About 30 KB more room in the fast flash:** the fonts are stored without their repeated and blank rows, and texts and code that are rarely used sit in the slow part.
  Every picture is the same, and drawing takes less time (on an HDS242S a plain scope frame 6.1 ms instead of 6.5, a full one 11.1 instead of 12.8).
- **The firmware is 3.5 KB smaller** through compiler options alone.
- **Auto finds a signal from any timebase:** from a fast one, such as 5 ns/div, it missed a slow square wave like the probe compensation signal. With no signal at all it now takes about 6 s to say so, not 4.
- **A check of a scope's own ADC timing**, for a computer on USB: `tools/host/adctiming.py` measures how much margin FreeHDS's fixed sampling moment has on this unit and says good, thin or bad. It works with
  0.25.0 and its FPGA image, changes nothing for good and needs nothing connected ([how to read it](docs/gateware-bench.md#a-units-adc-timing)). An HDS242S, warm, came out good.
- **Less drawing for nothing:** the meter screen is no longer redrawn 20 times a second for a steady reading; the count N now moves at most twice a second, and everything else still
  shows at once. The scope's full measurement strips are drawn about a quarter faster (on an HDS242S 8.5 ms a frame instead of 11.1), with the same text but for a few pixels.
- **Auto Setup on an idle bus leaves the UART or I2C trigger as it was**, its level too: with no signal found, that went to 0 V, and the trigger missed the bus when it woke.
- **No more stripes behind the measurements and the cursors' readout:** each text stands on a black patch and the trace shows all round it, on a crowded screen too. Four measurements draw 13 % faster, eight 20 % (HDS242S).
- **The cursors' readout has its times on one line and its voltages on the next:** dT and 1/dT, then V1, V2 and dV; V1 stood behind the times.
- **The hardware counter is called Counter in the measurement strip**, as in the menu; it was `Ctr`.

## 0.25.0 (2026-12-25)

- **Thin trace** (FreeHDS's own FPGA design, with this release's image; by Korneliusz, issue #10; checked on an HDS242S): Settings > Display > Thin trace, or
  `DISP:CONT THINTRACE,ON`, draws the traces with a pen of one pixel instead of three. Off by default, kept over power-off;
  muted with an older FPGA image.

- **A little less noise near 0 V with CH1 alone** at 10 us/div and slower while running (FreeHDS's own FPGA design, no new image needed; measured on an HDS242S): its input goes to the ADC's second
  half only while interleaving (250 MS/s). The trace may sit 0.2-0.3 of an ADC step higher or lower there than before.

- **The newer HDS242S with a 1 MB MCU** (stock V11 or V12), by korneliuszm, PR #11 ([models](docs/models.md#the-1-mb-boards)): the same `app.bin` now serves it and the 512 KB scopes, and
  finds out by itself which one it runs on. Its first install takes `install-1mb.bin` and a probe; updates go over USB or BLE with `oscupdate.py` or the browser flasher (whose install by probe still
  refuses it). Checked on one HDS242S of each board, the 1 MB one with FreeHDS's FPGA image and
  `oscupdate.py`. **Untried there:** this firmware under Owon's FPGA image, which a first install starts with, the browser flasher, and going back to stock with `restore-app`. A scope with the PR's own build needs `install-1mb.bin` once.
- **`app.bin` starts with a 2 KB lead page.** On the 512 KB scopes nothing changes: any V3 loader and older tools take it, and older files still go on. Loader V28, which the scope takes from the
  new firmware by itself, refuses an image made for the other board.
- **Fixed:** `backup.py` ended in `FAIL` on a scope that had our FPGA image installed, over Owon's kept as the fallback in the FPGA's flash.
- **The SWD tools tell the board themselves**, from the file and from the MCU, and refuse a mismatch before anything is halted or written.

## 0.24.0 (2026-12-23)

- **UART trigger** (FreeHDS's own FPGA design, with this release's image; run on an HDS242S on the scope's own generator, 115,200 baud to 10 Mbaud): Trigger > Type UART triggers on a
  start or stop bit, a byte (equal, not equal, greater, less; set in hex, shown as a character too), a parity error or a framing error, in any
  frame or the Nth after a silence of 1 us to 10 s. Baud rate, bits, parity and polarity are the decoder's; until a rate is known the top bar says
  `No baud` and each start bit triggers. SCPI in Keysight's names: `TRIG:MODE SBUS1`, `:SBUS1:UART:TRIGger:TYPE`, `QUALifier`, `DATA`, `BURSt`, `IDLE`,
  `BASE`, and ours `STATus?`. Kept over power-off; an older FPGA image doesn't offer it.
- **Fixed:** with a decoder on, Normal showed `TRIG` (`TRIG:STAT?` `TD`) for about 0.1 s twice a second while nothing triggered, with every trigger type and at every timebase.
- **Browser flasher:** the backup before an install now saves everything (`<model>-<unit ID>-backup.zip`: the MCU's flash, its option bytes and both SPI
  flashes), or the MCU's flash alone, saying why, if the rest can't be read. Checked against a simulated probe only, **not yet run on a scope**.
- **The settings record is 312 bytes** (288 before). Going back to 0.20.0 or later keeps every setting that version knows; the UART trigger is Edge there.

## 0.23.0 (2026-12-22)

- **The traces' vertical positions are kept over power-off** (Restore defaults: CH1 centred, CH2 at -2 div), and with them a trigger level more than 4 div
  from 0 V, which came back at 4. 0.20.0 to 0.22.0 still read the settings: the traces at those defaults, the level at 4 div. Checked on an HDS242S.
- **Fixed: the Mode key during a long reply** could put bytes of the meter's trend into the end of what was still being sent
  (`WAV:DATA?`, `WAV:FRAM?`) without an error. The trend now starts once that is out. Checked on an
  HDS242S: 10 of 10 replies damaged before, none of 10 after.
- **Fixed:** `SETTINGS.TXT` on the USB drive was cut off at 1 KB, without the generator's, meter's and decoder's settings; Self calibration left
  Level 2 at 4 div where it was further from 0 V.
- **Fixed: Modbus with more bytes than the list holds:** the frame the full list cut off was shown as complete with a wrong CRC; it now has no CRC,
  as one cut by the record's end. Host-tested.
- The generator screen's text and layout code runs from the slower flash, for room: about 2 ms more a frame on an HDS242S (from the main loop's rate), still 17.6 frames a second.
- **SCPI:** `WAV:SPEC:DIST?` (OpenOSC 0.24.3's THD+N and SINAD line of its FFT) answers `NAN` and `-113`, as `WAV:SPEC?` does: no FFT here.
- **SCPI docs and test:** OpenOSC 0.24's new decoders `DEC:PROT CJTAG` and `I3C` and its `DEC:CRSF:BAUD` are answered as its other decoders we have
  not built: the protocols `-224`, the node `-113`. No firmware change.

## 0.22.0 (2026-12-21)

- **Current clamp on the meter:** Settings > Meter > Current clamp shows DC and AC mV and V in amperes by the clamp's factor (1, 10 or
  100 mV/A, or any from 0.10 to 10000), in the big digits, the statistics, the trend and the meter log. The top bar then reads `CLAMP DC`
  or `CLAMP AC`; no current function is ever selected, and the voltage warning still goes by the volts. SCPI: `SYST:DMM:CONT CLAMP`,
  `CLAMPPRESET`, `CLAMPFACTOR`. Checked on an HDS242S with open leads (0.16 mV read as 0.0016 A at 100 mV/A), not yet with a clamp.
- **Limit alarm on the meter:** Settings > Meter > Limit alarm turns the reading orange, shows `ALARM HI` or `ALARM LO` and beeps (at once,
  then every 3 s) above a limit, below one or outside two, on the value in the big digits: relative, clamp and scaled loop included. It has
  a unit and pauses, saying so, on readings of another quantity, held ones, and in continuity and the diode test. `OL` in volts and amperes is past the limit; in other units it never alarms. Kept over
  power-off with its exact limits. SCPI: `SYST:DMM:CONT ALARM`, `ALARMUNIT`, `ALARMHIGH`, `ALARMLOW`. Watching, pausing and a power cycle
  checked on an HDS242S; passing a limit and the beeps in host tests only.
- **System > Dim after offers 10 and 30 minutes** too (`SYST:DISP:TIM 600` and `1800`, as OpenOSC). 0.20.0 to 0.21.1 dim after 5 minutes
  with either.
- **The settings record is longer than 256 bytes now** (288). Going back to 0.20.0 or later keeps every setting that version knows;
  0.19.0 and older can't read the longer record and start from the last one an old version wrote, or from the defaults.
- **Fine timebases** (FreeHDS's own FPGA design): Timebase > Fine (`:TIMebase:VERNier`) lets the arrows and the Scale row
  step between the 1-2-5 steps (1.0, 1.1 ... 9.9 of each decade) and `TIM:SCAL` take any value to three digits, such as
  3.47 us/div. Captured, drawn, zoomed and measured as the listed ones; kept in the settings and in saved references.
  Checked on an HDS242S.

- **Fine V/div** (FreeHDS's own FPGA design): Channel > Fine (`:CHANnel<n>:VERNier`), a switch per channel, lets Up/Down and the V/div
  row step between the 1-2-5 steps (1.0, 1.1 ... 9.9 of each decade) and `CHAN<n>:SCAL` take any value to three digits, such as
  2.35 V/div, from 10 mV to 10 V at the input. The next coarser step's samples are magnified on the screen, so readings, cursors, the
  trigger level, `WAV:` replies, references and saved records stay right in volts; kept in the settings, which an older version reads as
  the nearest step. Checked on an HDS242S.
- **The trace at the fastest timebases is the sin(x)/x curve through the samples** (FreeHDS's own FPGA design, from the image that
  comes with this version; 100 ns/div and faster with one channel, 200 with both), where straight lines joined them. The screen's
  readings (Vpp, maximum, minimum, mean, RMS, period, widths, rise and fall time), `WAV:VIEW?` and new references are of the curve;
  saved waveforms, `WAV:DATA?`, decoding, Span Record and the trigger stay on the samples. Settings > Display > Interpolation
  (`DISP:CONT INTERPOLATION,0|1`) goes back to Linear, better for edges with fewer than about two samples in them, where the curve
  rings before the edge. Kept in the settings; an older FPGA image draws lines as before. Checked on an HDS242S.
- **F1's card fits a fine V/div beside a fine timebase:** where the pair is too wide, to two digits (`89mV 8.9ms`); three digits of a
  fine timebase ran past the card's edge beside the wider V/div names.

- **The OpenOSC Panel reads the scope's status and settings in two lines** (`ACQ:STAT?`, `ACQ:SETT?`, OpenOSC's grouped reads)
  instead of 35 queries: over USB on an HDS242S, 5 ms instead of 74, and about twice the trace updates. Not yet tried over Bluetooth.

- **The OpenOSC Panel sets and follows the meter:** the scope takes the meter's commands as OpenOSC's `DMM:<command>` too
  (`DMM:CONF:VOLT:DC`, `DMM:FUNC?`, `DMM:AUTO`, `DMM:RANG`), the form the panel sends, where every click on a function was refused and
  the panel always read "DC Voltage". `SYST:DMM:RANG:LIST?` gives mV, mA and A their own one range (mV listed all the volts
  ranges, currents none), and `RANG?` in A is 1. Checked with the panel on an HDS242S.
- `ACQ:INT?` and `ACQ:INT:STAT?` (interleaving: always by itself, and whether it runs) and `DISP:CONT? POSITION<n>` (no shift) are answered,
  the first two in the panel's grouped reads as well.

- **CAN decoding reads the signal either way round:** with CANH alone on a probe, or CANH and CANL swapped on the two channels, the
  frames are shown all the same and the tag says so (`CAN 500k inv`); `DEC:RES?` has a new last field for it. The right way round comes
  first and is unchanged; the other is kept only once a whole frame reads right (CRC and end). Checked on an HDS242S with a
  125 kbit/s frame from its generator, both ways up: shown within 0.5 s. While running, a frame's box is as wide as its text: a CAN ID and
  its CRC stood in empty boxes.
- `tools/featcheck.py`'s `wgen` checks where the generator's edge lies with the firmware's own delay (within 12 ns of the trigger)
  instead of writing another one, which the firmware took back. Passes on an HDS242S (edge 3 to 6 ns early).

- The browser flasher, README and user guide name the family FreeHDS runs on (Owon's HDS25, HDS242 and HDS272,
  with or without the generator, S) instead of the HDS25S alone, and say which models are tested.
- **The widest trigger levels** in the top bar (`-159.2mV`) no longer lose their last pixels beside the widest sample rate.
- **The decode strip shows a frame that starts under the protocol's tag**, from the tag's end on with its box open there; it was left
  out. Running, the first frame of the list is no longer lost behind a long tag (`RS-232 115200`). Checked on an HDS242S.
- **A stopped decode no longer stays "busy"** after a computer read from the scope at the wrong moment (long records of FreeHDS's own
  FPGA design): the frames were gone from the strip until Run. Checked on an HDS242S.
- **Decode boxes at 5-50 ns/div (100 with two channels) under Owon's FPGA design** sit under their frames when stopped; they were drawn
  several times too narrow, in the wrong place. Not yet checked on a scope. FreeHDS's own FPGA design was right already.
- **`SYST:WIRE:RSSI?` with a parameter other than a level** (a whole number from -127 to 0, as the BLE bridge appends it)
  answers `NAN` with error `-108`, as OpenOSC refuses one, instead of `NAN,NAN,0`.
- **MDIO decoding reads the data just before MDC's rising edge** instead of just after it, so a PHY that changes MDIO right
  after a slow edge is read right. Host tests only, not yet tried on a bus.
- **A key pressed while a computer reads both channels no longer mixes two records** (`WAV:FRAM?`, `WAV:ENV?`): the second channel
  comes from the same record, or, when the key restarted the capture (timebase, Run, ...), arrives as 128s with error `-230`
  queued; it was a newer record's under the same number, without an error. A long record's reply (over 8000 values) now
  survives a key that leaves the capture alone. A frame asked right after `RUN` is one record's too. Checked on an HDS242S.
- **The BLE bridge sleeps again after a query that never got its reply**, within 20 s; a host polling more often than every
  10 s kept it awake for good. Host tests only; it takes a bridge update.
- **Restore defaults resets CAN's decode input and bit rate** as well; they stayed as set, while RS-485's input and the baud went back.
- **Modbus decoding of a long record with more than 200 bytes** no longer shows the middle of a frame as an address and a
  function when the sender is slightly faster than the set baud. Found by random records; host tests only.
- **The command-line probe tools refuse Owon's newer boards with a 1 MB MCU** (an HDS242S with V11, for one: [models](docs/models.md#the-1-mb-boards)) by
  the chip itself, before anything is halted or written: installing, restoring, the SPI flashes and the backup. The browser
  flasher did so already. Simulated only.
- **`mcuflash.py write-stage0`** (SWD) refuses, before it erases anything, a scope without a loader slot the new stage 0 can
  start (another flash layout, or both slots erased or damaged) and says to write `install.bin` with `write-app` instead;
  one damaged slot is no obstacle. It also refuses a stage 0 of a later layout. Simulated only, not yet run on a scope.

## 0.21.1 (2026-12-21)

- **The browser flasher follows the scope through its restart with the new FPGA image** and says done once the scope is back
  running it, where every successful install ended with "No answer while it installs". A scope not back within 30 s is said so.
- **The browser flasher keeps a Restore Stock:** a scope that chose Owon's FPGA design gets the firmware but not our image,
  which would have ended that choice; **Install our FPGA image anyway** sends it.
- **An installed FPGA image starts at once** (owner, 2026-12-21): the scope restarts with it as soon as the install is done,
  the settings saved first, rather than after 10 s with no key pressed. It still waits for a save in progress or a running meter log.
- **The FPGA install's notice stays on the screen the whole time** with its percentage (it flashed up every 5 s before), giving way
  to other notices such as "Battery low". It no longer says "done: loads soon" while the new image isn't running yet: the scope
  restarts with it, or says "FPGA ready: waits for log/save" while a save or a meter log holds it.
- **The first install leads on to the FPGA image:** once the probe has installed the firmware, the page offers to send our
  FPGA image over USB (the probe writes only the MCU's flash).
- **USB: the scope is "FreeHDS"** for every model (it was "FreeHDS HDS25S", also on an HDS242S); the host tools take both names. Loader V27 for the same
  name during updates, written by the firmware itself at the next update.
- **The browser flasher carries the latest release: nothing to download.** Update over USB offers **Update to
  <version>**: it shows the version the scope runs against the release's, sends only what the scope lacks (the firmware,
  the FPGA image, or both, the firmware first) and says plainly when the scope is up to date. The first install with a
  probe takes the release's `install.bin` the same way. The files come with the page (its build copies them from the
  GitHub release, and again at every release) and are checked against the release's SHA-256 before anything connects.
  Your own build's files can still be picked ([web-flasher.md](docs/web-flasher.md)).

## 0.21.0 (2026-12-21)

- **Our FPGA image is released** (owner, 2026-12-21): `freehds-fpga-0.21.0.fpga` beside `app.bin`, installed by the firmware
  itself (`oscupdate.py app.bin freehds-fpga-0.21.0.fpga`, or the browser flasher), Owon's kept as the fallback. Passed its
  bench stages on an HDS242S; **the HDS25S is untested under it** ([docs/gateware.md](docs/gateware.md)).
- The release check fails when the gateware model's or the tools' tests were left out.

- **The browser flasher sends the FPGA image too.** Update over USB takes `app.bin`, the FPGA image, or both: the firmware
  first, then the image to it, which the scope keeps and installs by itself; the page shows the install until it is done.
  A damaged image, or one for another register map than the firmware picked with it, is refused before anything is sent,
  and a transfer cut short leaves nothing behind: run it again ([web-flasher.md](docs/web-flasher.md)). Run again with the
  image already on the scope, it follows the install all the same, and it says done only once the image runs or is installed.

## 0.20.0 (2026-12-21)

- **Trigger out on the compensation terminal, with the next gateware image: the pulse the right way round.** The board inverts the FPGA's line on
  its way to the terminal, so a pulse came upside down (session 4: idle at 3.3 V, low for 3.4 us; Inverted gave none). The terminal also rises
  some 1.4 us late and slowly, so time from its falling edge: Inverted gives a low pulse at once, about 1.4 us longer than Width; a high pulse
  shows from about 2 us of Width, the generator's rhythm up to some 200 kHz ([user guide](docs/user-guide.md#trigger-out)).
- The top bar's sample rate is rounded: whole numbers from 10 up unless an exact half (`62.5MS/s`), one decimal below (`9.6MS/s`, `2MS/s`), where it showed four digits (`2.016MS/s`). The rate itself and the SCPI replies are unchanged.
- **Zoom and move a stopped trace with our own gateware,** as on a Keysight 4000X: stopped, the timebase draws the stored
  record wider or closer about the middle of the screen, Left and Right pan it at every timebase, roll's too, and the channel
  positions move the trace. Measurements, cursors, decoding and references follow what is shown; Run captures at it. With
  Owon's FPGA design nothing changes.
  ([docs/gateware-firmware.md](docs/gateware-firmware.md#stopped-zoom-and-move)).
- **A sweep (Auto, Normal, Single) chosen while stopped keeps the stored trace and acts at Run,** by key, menu and `TRIG:SWE`, as on a
  Keysight 4000X and as OpenOSC takes `TRIG:SWE`; it used to start the scope at once. A script that started it with `TRIG:SWE` sends
  `RUN`, or `SING` for one capture.
- **Amplitude without overshoot, with our own gateware:** top minus base from a histogram of the trace, as a Keysight 4000X defines it, where
  it was maximum minus minimum; a sine, a triangle and noise read peak-peak as before. Span Record and `WAV:MEAS?` use the same rule with
  either FPGA design; a sine's amplitude there was the distance of its halves' means, 36 % low.
- **Fixed, with our own gateware: maximum, minimum, mean and RMS were wrong by the channel's position** when it wasn't 0.
- **Far more captures a second with our own gateware:** the FPGA starts each capture by itself and shows all of a
  frame's as one trace, so a rare glitch is seen: about 7,500 a second to 5 us/div with the whole memory, where one a
  frame was drawn (some 66). Timebases to 2 ms/div; slower ones as before. Maximum, minimum and Vpp are over all of
  them, as the screen; the other measurements are the last capture's. After a Stop the picture stays until you move it,
  zoom or change V/div; then the last capture alone is shown. For the next gateware image (none is released yet); on an HDS242S
  7,576 a second at 5 us/div
  ([docs/gateware-firmware.md](docs/gateware-firmware.md#captures-that-follow-by-themselves)).
- **A rare glitch shows dimmed, with the next gateware image:** of all captures in a frame the last is drawn bright and what the others
  reached beyond it at half brightness, with persistence on or off; they used to be one bright band. Run on an HDS242S, as are averaging and segments below
  ([docs/gateware-design.md](docs/gateware-design.md#the-last-capture-bright-the-others-dim)).
- **Averaging, with the next gateware image:** Acquire > Mode Average with 2x to 32x captures (`ACQ:TYPE AVERage`, `ACQ:COUNt`), 8000
  values a channel: noise down by the square root of the number at every timebase, with the full bandwidth. Single stops once all are in.
  On an HDS242S the noise fell from 0.68 to 0.32 counts at 32x ([docs/user-guide.md](docs/user-guide.md)).
- **Segments, with the next gateware image:** Acquire > Segments splits the memory into 2 to 200 records of one trigger each, so rare or
  fast events are all caught with no gap drawn between them. Single fills them once; Run keeps the newest. Stopped, Up and Down in Trigger
  mode step through them, each with its time after the first and after the one before; Show All draws them together. SCPI
  `ACQ:MODE SEGMented`, `ACQ:SEGM:*`, `WAV:SEGM:*` (Keysight's), and `hds.py segments` saves them all to a PC. Run on an HDS242S
  ([docs/user-guide.md](docs/user-guide.md#segments)).
- **Trigger out, with the next gateware image:** Trigger > Trigger out gives a pulse a trigger (8 ns to 500 us, either way round) on the probe
  compensation terminal or on Gen Out (1.8, 2.5 or 3.3 V, only once you switch that output on), or the generator's cycle on the terminal.
  Trigger > Source Gen triggers on the generator's cycle. SCPI `TRIG:OUTP*` and `TRIG:EDGE:SOUR WGEN`. None of it is kept over power-off.
  On an HDS242S: forced pulses at 1.8, 2.5 and 3.3 V, 5 us wide, both ways round; on the terminal a pulse 0.3 us after a real
  trigger (inverted) or 2.9 us (its slow release). Gen Out's pulse after a real trigger is still to be measured, with a second instrument ([docs/user-guide.md](docs/user-guide.md#trigger-out)).
- **Fixed, with our own gateware: `WAV:VIEW?` slowed the scope at 1 ms/div and slower.** Each answer read the whole record
  (108 ms on an HDS242S); it takes the points already on the screen now.
- **Persistence, with the next gateware image:** Settings > Display > Persistence keeps the highest and lowest level each
  column has reached on the screen, dimmed behind the trace, until you change the timebase, V/div, position, trigger or
  channels, or choose Clear display. Off by default; not with Owon's FPGA design. Over SCPI: `DISP:CONT PERSISTENCE` and
  `DISP:CONT CLEAR` ([docs/gateware-design.md](docs/gateware-design.md#persistence)).
- **OpenOSC Panel draws the live trace much faster:** some 170 to 220 frames a second in simulation, where it
  was 5 to 9. Its every request for the screen's trace came back with the whole screen instead of the part asked for, so it
  dropped the frame and read all settings again. `WAV:VIEW? [n]` now answers `WAV:STAR..STOP` in at most
  `n` buckets (100-1024, 320 without), as OpenOSC's; a window past the screen gets the 300 columns, as before. Under our own gateware
  `WAV:FRAM?` and `WAV:VIEW?` also keep the trigger at the sample the host was told, though it falls up to 2 samples apart from
  record to record ([docs/scpi.md](docs/scpi.md)). An HDS242S answers 215 to 249 views a second over USB; the panel itself is not yet tried on it.
- Fixed: `WAV:VIEW?`'s time axis was twice too long at 100 ns/div with both channels on under stock's gateware.
- With the next gateware image, period, duty, widths and rise and fall times read in high resolution at 10 to 50 us/div for
  small signals too, where they stayed blank.
- **Fixed: the status bar repeated over the key cards on the scope screen** (v0.19.0 and earlier, with the measurement
  strip on). Stock's FPGA holds 8,192 colour runs a frame, and the strip's dots took more. The strip now shows the traces
  on every other row; it is solid on a crowded screen, and the measurements are left out when cursors, decode and toasts
  leave no room. Other screens that could pass the limit: a noisy meter trend is drawn in wider bars, the trim results in
  the smaller font, a toast over a menu in the cards' place. A test counts every screen's runs. Still possible with a
  saved reference of many tall edges, or a user wave of many cycles ([docs/internals.md](docs/internals.md#run-limit)).
  Not yet seen on a scope.
- **The scope installs an FPGA image by itself** (owner, 2026-12-19): `tools/oscupdate.py app.bin fpga.bin` sends the firmware, then the
  image into the data flash, over USB or BLE. The scope keeps a copy of stock's image, proves on a unit's first install that it can be put back,
  writes the new one and checks it, while you go on working. Settings > System > FPGA image and `:SYSTem:GATEware:INSTall` do it by
  hand or put stock's back, which then stays (`:SYSTem:GATEware:AUTO`), as does `oscupdate.py --fpga-stock` without the screen. An image that
  leaves the FPGA silent after a power-on is replaced by stock's by itself. Nothing is stored over files of stock's. For our own gateware, of
  which no image is released yet. Run on an HDS242S ([docs/gateware.md](docs/gateware.md#install-from-the-scope)).
- The generator's and most of the meter's code runs from the slow flash: 23 KB of the fast one are free. A meter frame takes 0.3 ms longer by emulation; not measured on a scope.
- **The FPGA's configuration flash over USB or BLE** (`:SYSTem:GATEware:*`, `tools/gateware.py`; [docs/gateware.md](docs/gateware.md)):
  for work on our own gateware. Keeps a copy of stock's image to fall back on, writes and checks an image, puts
  stock's back, runs the pin mapping, and loads the FPGA again where its gateware can. The scope's own install builds on it. Run on an
  HDS242S on 2026-12-19. `gateware.py reload` no longer ends with an I/O error as the scope leaves USB to start over: it
  waits for the scope and fails only if it isn't back in 25 s, did not start over, or runs another image than asked.
- **Fixed: `viewcheck.py`, `stopcheck.py` and `gencheck.py` left CH1 at another V/div** when its probe factor was not 1X
  (10 V/div at 10X came back as 100 V/div, its position and trigger level moved too): V/div is at the probe tip, and they
  gave it back before the probe factor. All on-scope checks now give every setting back on every exit, the screen and a
  stopped scope included, and say what was not taken (`HDS25S.kept`).
- **SWD tools and the browser's first install: the watchdog is held from the first contact on, before anything halts the
  MCU.** A probe can stop the MCU by itself on contact, and the scope then switched off after 19 s in the middle of a
  backup (HDS242S, 2026-12-19). A MCU found halted, or left so by a read that failed, runs again; only an unfinished
  write stays halted, its power held, for the retry. New: `tools/re/mcuflash.py resume`. Not yet run on a scope.
- `tools/viewcheck.py --edge` measures where the trigger's crossing sits at 20-100 ns/div, against the position and the
  level: an HDS242S has it 1.2-1.3 columns early at 50 ns/div, cause open.
- `:DEBug:TEMPerature?`: the MCU's own temperature sensor in degC and raw counts, for comparing warmth between builds
  and gatewares. It shows the MCU, not the FPGA; only differences count ([docs/scpi.md](docs/scpi.md)). Not yet read on a scope.
- The scope's FPGA code sits behind a backend chosen at boot by the gateware's ID registers (`src/scope_hw.h`,
  [docs/gateware-firmware.md](docs/gateware-firmware.md)): groundwork for our own gateware. Stock's is driven exactly
  as before.
- Bench checks for our gateware only ([docs/gateware-bench.md](docs/gateware-bench.md) stages 2 and 4): `:DEBug:FPGA:BUS?`
  (a million bus accesses at full speed), `:DEBug:ADC:*` (the ADC's phase, edges and positions held, then given back),
  `tools/gw_bench.py bus`, `port` and `adc`, and stage 2's bus-and-clock image `fh_bus_top`. It and the pin mapping
  gateware give every ball they don't drive the weak pull of the level stock's gateware gives it
  (`tools/re/fabric/stocklevels.py`). Not yet run on a scope.
- Our gateware's display path and generator group ([docs/gateware-firmware.md](docs/gateware-firmware.md) step 4):
  the trigger marker, time cursors and record map placed where our gateware draws the trace; `gen.c` opens the
  generator's group around its use and shuts it when the output is off. The attenuators hold their state through boot
  until the stored ranges are in, and a record completed between polls is no longer lost at a Stop. A bench-only
  build option `-DBENCH_GROUPS=<mask>` opens our gateware's groups one at a time (`*IDN?` ends `+bench-g<mask>`).
  Stock's gateware is driven exactly as before. Not yet run on a scope.
- Our gateware drives the meter's two FPGA lines as stock's V8 image does, from stock's register `AA`, which the meter
  writes unchanged: the function line, and a 54 kHz wave (*likely* the meter chip's power) only while the meter is on
  ([docs/gateware-registers.md](docs/gateware-registers.md#the-meters-lines)). A test now fails if our gateware leaves
  any ball stock uses without a port. Not yet run on a scope.
- Our gateware's panel timing, panel reset and setup port are those of stock's V8 image, which the owner's scopes run,
  no longer V6.1.0's: 375 x 264 pixel clocks, 66.5 frames a second, syncs high
  ([docs/gateware-registers.md](docs/gateware-registers.md#the-panels-timing)). Not yet run on a scope.
- Checks of our whole gateware image before it is first loaded ([docs/gateware-bench.md](docs/gateware-bench.md)
  stage 3): a simulation reads every register from configuration against its documented start value and compares
  each output ball's levels with stock's; every build holds its I/O (ball, direction, standard, drive, pull, slew)
  against stock's, and writes a summary of its resources, timing, seed and build ID.
- Under our gateware ([docs/gateware-firmware.md](docs/gateware-firmware.md) step 5): measurements and the frequency
  counters from the gateware's own sets, Auto Setup again, the whole record memory in every record (32K values running and 64K for a Single
  with one channel, half with two, at 4 to 8 times the sample rate from 10 us/div down to the slowest; `ACQ:MDEPth` takes a shorter one; `?` gives the length of the record a read gets; a `WAV:STOP` past it is cut to the record; WAV reads stream
  the longer ones; the decoders, `WAV:MEAS?` and Span Record cover the whole record, so UART decodes to 4 times the baud at a timebase), and high resolution (Acquire > Mode Hi-res, `ACQ:TYPE HRESolution`: 8000 values a channel, each averaging as many samples as that leaves, 25 at 100 us/div).
  Fixes from the review of step 4: a Stop before a new setup's first record shows that record's own rate and timebase;
  a record completed during a setup is taken; an attenuator change no longer ends a Single with the old range's
  record; a generator whose group can't open reads off. Stock's gateware: no change (these rows are not offered).
  Fixes from the review of step 5: a Stop or a host's read during a capture longer than half the gateware's memory
  (64K one channel, 32K two) waits for it instead of reading a half-overwritten record; `ACQ:MDEP` can raise the
  length while a record is shown, and `ACQ:MDEP?` answers the configured length, as OpenOSC; a rolling record past
  8K reads each piece from its own place; `WAV:FRAM?`, `WAV:ENV?` and `WAV:DATA?` describe the record they send after a
  setting; a flat input shows no widths or edge times; a host reading a long block slowly keeps its record (10 s), and
  a piece that can't be read queues `-230` (a first one answers `NAN`). Under stock's gateware a stored Hi-res mode stays in the settings for ours.
  Fixes from the review of the step 5 fixes and the reference slots: Stop no longer holds the scope up to 1 s during
  such a capture; it shows `WAIT` and stops when the capture ends, however long (a Single's 64K from 100 ms/div), and a second Stop
  stops at once. A host's read waits for the capture before it pauses (at most 1 s, else `NAN`), and a read that finds
  no record leaves the scope running instead of paused for good. References show while a Single is armed. Span Record
  reads again after a pan. Under stock a stored Hi-res no longer comes back after Sample, Peak, Sample.
  Fixes from the review of the timing work: with a decoder on, such a capture completes and a waiting Stop ends (each
  decode restarted the capture); a screen change, a new acquisition mode, Auto Setup or self calibration during a waiting Stop leaves the scope
  stopped instead of running; a host's read during the wait answers `NAN` at once. A gateware build that fails
  leaves no bitstream in its work folder either.
  Not yet run on a scope.
- Under our gateware ([docs/gateware-firmware.md](docs/gateware-firmware.md#fault-recovery)): Gen Out stands at 0 V whenever
  the generator is shut (at power-on once the FPGA runs, in the loader, after a fault), not at about +3.5 V; needs the new
  image. When the gateware loses its setup (its PLL's lock, a reset) the firmware notices within 20 ms and sets everything up
  again without a restart, the generator's output off; after three times in a row it stops and says what to do. Self calibration runs, with
  trims of its own: those found under stock's gateware are never used under ours, nor the reverse. Not yet run on a scope.
- Under our gateware ([docs/gateware-firmware.md](docs/gateware-firmware.md#trigger-kinds-and-holdoff)): the trigger
  types pulse width, runt, window, slope, timeout and Nth edge, and holdoff (Settings > Trigger > Type and Holdoff;
  OpenOSC's `TRIG:MODE`, `TRIG:POL`, `TRIG:WHEN`, `TRIG:TIME:LOW|UPP`, `TRIG:LEV:LOW|HIGH`, and ours where it has none:
  `TRIG:MODE WIND|TIM|NEDG`, `:TRIGger:HOLDoff`, `:TRIGger:NEDGe:EDGE`). The top bar shows the type's sign, and a
  hollow `T` the second level. Stock's gateware: Edge only, its rows and replies unchanged; a stored type stays in the
  settings for ours. Fixes from their review: Stop waits for a capture still waiting for its trigger or triggered late
  (a second Stop ends it; it used to stop at once, dropping a record triggered after its own time); Auto Setup sets
  Edge, rising, and gives the type back when cancelled or without a signal; Inside and Outside work with the limits in
  either order; Runt refuses a width condition (`-221`); in Auto a long time or holdoff no longer lets the scope's own
  trigger come first; slow timebases that would roll take triggered records with a type other than Edge; times reply
  to 10 digits and the menu reaches 1 s; a host's type change no longer moves an open editor to another row;
  `TRIG:LEV:LOW|HIGH` judge the order in whole counts. Fixes from the review of those fixes: `TRIG:MODE RUNT` is
  taken at any `TRIG:WHEN` (Runt ignores it; only a condition other than `ANY` while Runt is set is `-221`); a
  power-off during Auto Setup no longer stores its temporary trigger; a Stop that waits says why (`Waiting for
  trigger: Stop again to end`), and in Single the record it waited for still counts as the Single (Save on Single);
  with no record (just dropped, or out of roll) a Stop waits for the capture instead of keeping none; with a decoder
  on, a slow type's records complete (each decode restarted the capture). Not yet run on a scope.
- Under our gateware ([docs/gateware-firmware.md](docs/gateware-firmware.md#either-edge)): the trigger's edge can be
  Either, for the Edge and Runt types: Settings > Trigger > Edge or Polarity, the Trig key's third press, or
  `TRIG:EDGE:SLOP EITHer` (Keysight's word; OpenOSC has none). The top bar shows a double arrow. The panel shows it as
  rising. Not yet run on a scope.
- Under our gateware ([docs/gateware-firmware.md](docs/gateware-firmware.md#trigger-coupling)): Settings > Trigger >
  Coupling has LF reject (`:TRIGger:COUPling LFReject`): what is slower than about 39 kHz, such as hum, no longer moves
  the trigger. AC trigger coupling takes out only what is slower than 9.5 Hz, not 19. Not yet run on a scope.
- Under our gateware ([docs/gateware-firmware.md](docs/gateware-firmware.md#noise-reject)): Settings > Trigger > Noise
  reject (OpenOSC's `TRIG:EDGE:NREJ`), for every trigger type, off by default: the signal has to move 24 counts, about a
  division, before the next edge counts, instead of 12, so noise on a slow edge doesn't trigger. While on, the frequency
  counter too needs that swing. Not yet run on a scope.
- Under our gateware the first two references shown (R1-R4, Settings > Reference, `:REFerence`) are drawn by the
  gateware's two reference slots, the others by the firmware as before; they look the same and sit in the same place
  ([docs/gateware-firmware.md](docs/gateware-firmware.md#references)). Stock's gateware: no change. Not yet run on a
  scope.
- `tools/re/backup.py`: the whole backup over SWD in one command.
- `tools/re/fabric/`: traces what an FPGA image does with every ball; stock V6.1.0's table is in
  [docs/gateware-tracing.md](docs/gateware-tracing.md).
- USART0's receive pin (PA10) has its pull-up on in the main image: on a unit without the BLE bridge (the HDS242S tried
  first) a floating line could read noise as commands, or as XOFF, which pauses replies to the bridge. With a bridge
  fitted nothing changes: it drives the line. The loaders keep it floating (unchanged, so no loader update).
- `SYST:CAL:GAIN? <ch>,<V/div>` and `SYST:CAL:ZERO?` (OpenOSC 0.23.28, 33ca6f70): the stored calibration, read. We keep no gain
  profile, so every channel and range of this model answers `1.00000000,0` (factor 1, not in use); `ZERO?` answers `HARD`
  while a zero trim of Self calibration is in use, else `FACT` (never `SOFT`). A channel or range the model lacks is `NAN`
  and `-222`. Setting `GAIN` stays `-241`. As OpenOSC, an empty field is `-109` and a V/div that is not a whole number of
  mV is `-222`.
- **4-20 mA loop on the meter** (OpenOSC 0.23.30): F4 in mA steps DC, AC, then Loop. The big digits keep the current;
  the state row adds the span's percentage and the value in units (`30.0°C 50.0%`), with `OPEN`, `LOW`, `HIGH` and NAMUR
  NE43's `FAULT LO`/`FAULT HI`. Settings > Meter > 4-20mA loop: OpenOSC's eleven presets, the two ends, unit,
  resolution, 0-20 mA input, square root, NE43, and the scaled value in the big digits. Kept over power-off in a new
  settings block (older builds ignore it); the loop itself is not taken up at power-on. `CONF:LOOP`, `FUNC?` `"LOOP"`,
  `SYST:DMM:RES?` function 14 and the `SYST:DMM:CONT LOOP*` rows.
- `WAV:POIN:MODE MEAN` (OpenOSC 0.23.28): each point is min, max and the mean (int16, codes x 256), preamble type 2.
  A stride too short for it sends PEAK or STR instead and the preamble says which.
- `SYST:PROF?` (OpenOSC's) answers the command profile, `XDM1041` on the meter screen and `DS1052` otherwise, and
  `SYST:CAP?` lists `PROF` in `DATA=`. `*IDN?` is unchanged.
- `SOUR:FUNC:MODE` (OpenOSC's sweep and burst program, which this generator lacks) answers `-241`, and `NAN` when
  asked, as OpenOSC does on a board without it.
- **Triangle is a generator shape** (owner, 2026-12-14): in the Shape lists and as OpenOSC's `SOUR:FUNC TRI`, up to 1 MHz,
  apart from the ramp and its symmetry. The OpenOSC Panel's X-Y curve tracer (0.47.0) sweeps with it. An older build
  loads the saved settings with the ramp in its place.
- **Fixed: after `SOUR:UART` the next shape kept the UART signal's repeat rate** (a 1 kHz triangle played at 94 Hz, seen
  2026-12-20): the frequency from before comes back with the next shape, and is the one kept over power-off.
- **Trigger out's pulse is 5 us wide at first** (it was 1 us): the probe compensation terminal releases slowly and shows no high pulse under about 2 us.
- **Fixed: the triangle dropped to its bottom for a moment at every peak** (seen 2026-12-20; a ramp of symmetry 1-99 %
  too), after a pulse or square had played: the ramp left the generator table's last point from the shape before. It now
  fills the whole table, with either FPGA design.
- **Decoded UART bytes as characters** (owner, 2026-12-14): Decode > Format Hex or ASCII, OpenOSC's `DEC:UART:FORM HEX|ASC`,
  for UART, RS-232 and RS-485 on the strip; bytes without a visible character stay in hex. `DEC:DATA?` is unchanged.
- **Timebase > Trig point: 10 %, 50 % or 90 % of the screen** (owner, 2026-12-17; after Keysight's time reference;
  `:TIMebase:REFerence LEFT|CENTer|RIGHt`): where the trigger point sits, 50 % as before by default. It stays there when
  the timebase changes; Home view, Trigger 50 % and Auto Setup bring the trigger point back to it. Kept over power-off.
  A stopped zoom with our own gateware still draws about the middle of the screen. Not tried on a scope yet.
- **Room for four times as many settings** (owner, 2026-12-17): a stored record may hold 1024 bytes instead of 256 (256
  are used). Records are written in pieces, so this takes no RAM. 0.19.0 still reads today's records after a downgrade.

## 0.19.0 (2026-12-12)

- **Renamed FreeHDS on GitHub** (it was Hardware-FreeHDS) **and made public** (2026-12-12): the history starts with the
  release commits; the tags `pre-squash-*` that older entries and `docs/reviews.md` name are in a private archive.
- **The host library and everyday tools are in this repo** (`tools/host/`: `hds25s.py`, `hds25s_ble.py`, `hds.py`, `oscm.py`,
  `blelog.py`; 2026-12-12): the update tools need only `uv venv && uv pip install -r tools/requirements.txt`, no other
  repository. Their tests run in CI.
- **The HDS242, 252 and 272, with and without the S: prepared, not tried on one yet** (2026-12-12; [docs/models.md](docs/models.md)).
  `*IDN?` and `INFO.TXT` name the model from the unit's record. Without the S (no generator) the output stays off, Settings
  has no Generator row and `OUTP ON` is `-241`. Macronix data flash is accepted beside GigaDevice. Both SWD installers
  refuse a unit whose record names another board: the 100 and 200 MHz models have a different ADC.
- The frequency from the sampled counter has no 35 MHz cap any more; only a count the sample rate can't give is refused.
- `TRIG:MODE` (OpenOSC's trigger type): `EDGE` is taken and answered; the qualified types are `-241`. The OpenOSC
  Panel's Bode sweep sends `TRIG:MODE EDGE` first and stopped when it was refused (`-113`).
- **One record for a host's reads, as OpenOSC** (2026-12-11; [docs/scpi.md](docs/scpi.md#one-record)): the first of
  `WAV:PRE?`, `DATA?`, `SEQ?`, `MEAS?` takes the newest record and the reads after it, of either channel, are of that
  record, until `WAV:SNAP`, `PRE?` again on a channel, `FRAM?`/`ENV?`/`VIEW?`, a setting, a key or 2 s without a read.
  `WAV:SEQ?` numbers those records, so it moves when a host takes a new one (it moved only on `WAV:SNAP` or a read
  before, and the panel's Bode sweep skipped every point waiting for it). While held, a running acquisition is paused
  with its run state kept (`TRIG:STAT?` and the screen still read running; the trace stands still), and a new record
  waits until one has begun after the last restart (up to 1 s, else `NAN` and `-230`). Reads that stop the acquisition
  (decodes, Self calibration's) now pause it the same way, with the same FPGA writes, and no longer count as a Stop.
  Stop (command or key) keeps the held record; a key pressed during the wait ends it.
- **Arbitrary waveforms from the host** (owner, 2026-12-11): OpenOSC's `SOUR:ARB:DATA` (a block of 2-1024 codes
  0-4095), `SOUR:ARB:SRAT` (1 S/s to 20 MS/s), `SOUR:ARB:POIN?`, `SOUR:ARB:SOUR?` and `SOUR:FREQ` as the table's
  repetition rate, with OpenOSC's error codes, so the panel's Arbitrary workspace works. Arb plays the table (held
  point by point; code 0 the low level, 4095 the high one); `SOUR:ARB:WAVE USER` or a library name switches between it
  and the library. USB only (BLE refuses the block); kept until power-off, never saved. The generator screen shows
  Wave User with its points, the table in the preview and a Sample rate row (F2). ([docs/scpi.md](docs/scpi.md#arbitrary-waveform))
- **`SYST:CAP?` gains an `OPENOSC=` token**: `MODEL=HDS25S,FW=<version>,OPENOSC=0.23.7,...` (`MODEL=` and `FW=` as
  in 0.18.0), the OpenOSC command level FreeHDS answers, which a panel gates features on in place of our version. FreeHDS keeps
  its own identity, never OpenOSC's (owner, 2026-12-11): USB 1209:0002 and `*IDN?` `FreeHDS,HDS25S,<serial>,<version>`
  as in 0.18.0. Fyfar's OpenOSC Panel takes it as built from the owner's fork (`jlpoltrack/openosc-panel`, branch
  `hds25s-model`; [docs/panel.md](docs/panel.md)). Loader V26 (V25: its USB IDs back; V26: no code change, so units holding V24 in their spare slot replace it). Builds of 2026-12-11 briefly
  answered as OpenOSC on 0483:572A (loader V24); the tools, the flasher and the bridge no longer take that form.
- Our copy of the panel (`panel/`) is removed: we follow upstream's panel through the owner's fork instead. The upstream
  job that reviewed it now reviews what each upstream panel release asks of the instrument and ports the firmware
  side ([docs/panel.md](docs/panel.md)). `tools/openosc_panel_check.py` runs the panel headless against the scope on
  USB (Web Serial stood in for, every command logged, a screenshot per view); it replaces `tools/panel_cmd_probe.py`,
  which read our copy's queries.
- Browser flasher: refuses a main image whose `*IDN?` isn't FreeHDS's (any `OpenOSC,` identity included).
- Browser flasher: the web panel's Update over USB and First install with a debug probe (backup, install, restore)
  move into a page of their own, `flasher/` (Vite, React, TypeScript), with their checks (`check:fwupdate`,
  `check:swd`), `hw:fwupdate`, `hw:swd` and the wiring picture; the update and SWD code is unchanged. A landing page
  offers the two actions. `tools/check_layout.py`, `tools/swd_wiring_image.py` and `tools/release_check.sh` now use
  `flasher/`. `.github/workflows/flasher-pages.yml` publishes it on GitHub Pages once the repository is public
  ([docs/web-flasher.md](docs/web-flasher.md)).
- BLE bridge: binary replies reach a BLE host as USB gives them (a block `#<d><len><data>\n`, the screenshot as a bare
  PNG): the bridge decodes the scope's `B64` lines (`bridge/main/b64rx.h`), so the radio carries a quarter less and an
  OpenOSC Panel can read them. `hds25s_ble.py` reads both these and an older bridge's lines.
  `STATS 8` counts the lines decoded and damaged. The scope is unchanged.
- BLE bridge: a query keeps it awake until its reply line is in, at most 10 s (`bridge/main/replywait.h`), so a reply
  later than 2 s is no longer lost and a host need not send keep-alive lines; lines without a query keep the 2 s.
  `STATS 8` counts the queries and the waits that ran out. This bridge build is host-tested only: not yet run on a scope.
- BLE bridge, flasher and host tools no longer take 2026-12-11's brief OpenOSC form (`OpenOSC,DS1052|XDM1041,<serial>,<level>+FreeHDS.<version>`,
  USB 0483:572A): the bridge's update self-test, the flasher's USB filter and identity check, `openosc_panel_check.py`,
  and `hds25s.py` (`is_open_idn`, its USB IDs; `open_version` removed) keep every older FreeHDS identity
  and stock's. Loader V26 replaces a V24 left in the spare slot ([docs/loader-and-updates.md](docs/loader-and-updates.md)).

## 0.18.0 (2026-12-10)

**A unit on 0.17.0 or older (flash layout V2) cannot take this update directly:** the updater refuses its loader.
Move it to layout V3 first with the migration image from tag `layout-v2-migration` (`docs/install-recovery.md`
section 8; it rewrites stage 0 once, a probe recovers a power cut inside that ~76 ms window), or install
`install.bin` over SWD.

- Flash layout V3: loader slots of 32 KB (were 48 KB) at `0x0806C800` and `0x08074800`, so the main image may grow to
  382 KB (`APP_MAX` 391,168 bytes, was 350 KB); stage 0 tagged 3, loader V21 (its link moved), `:LOADer:LAYout?`
  answers `0800D000,391168,3,0`. The migration image M3 (`:SYSTem:LAYout:MIGRate <crc>` wrote both V3 loader slots
  and rewrote stage 0 in a ~76 ms window) moved the owner's unit from layout V2 on 2026-12-10 and was then removed; a
  unit still in V2 needs it built from tag `layout-v2-migration` (`git archive layout-v2-migration`, runbook
  `docs/install-recovery.md` section 8). `oscupdate.py` and the panel's updater refuse a V2 loader and point there,
  and no image may write stage 0 again (only SWD). The main image writes loader slots only under a stage 0 of this
  layout: under an older one `:SYSTem:LOADer:SLOTs?` says `STAGE0`, `:SYSTem:LOADer:UPDate` is refused, and
  `:SYSTem:LOADer` still goes through stage 0.
- System > About shows both loader slots' versions under the firmware's ("Loader V21 A, V21 B"; a dash for an empty or
  damaged slot), read when the box opens.
- Loader V23 and the main image: every file built at `-Os` (the last `-O3` file, the jump between images, now times its
  100 ms USB detach by the cycle counter instead of a counted loop, V22), and that wait bounded by a pass count too,
  so a cycle counter that does not run can't hold the jump (V23).
- Screens redraw at most 20 times a second (was 30): the FPGA draws the trace, so only the readouts and menus follow.
- Loader V20: the same code built at `-Os`, about 23 KB instead of 34.5 KB (the handoff spin keeps `-O3`);
  the main image writes it to the spare slot at boot, the previous loader stays in the other slot (F2).
- Decode: WS2812 LEDs (`DEC:PROT WS2812`, System > Decode > Protocol WS2812): each LED's green, red and blue,
  numbered from the reset, codes between the two widths marked.
- Decode: IR remote codes (`DEC:PROT IR`, System > Decode > Protocol IR) from a receiver module's output: NEC
  (with its repeat code and command check), RC-5 and RC-6, address and command.
- Decode: MDIO (`DEC:PROT MDIO`, System > Decode > Protocol MDIO): clause 22 frames on MDC (Source) and MDIO,
  read or write, PHY and register address, data, an unanswered read marked; clause 45 frames by position.
- Decode: 1-Wire (`DEC:PROT ONEWIRE`, System > Decode > Protocol 1-Wire) at standard speed: resets with their
  presence pulse, the ROM command and the bytes, a ROM code's CRC-8 checked.
- Decode: Modbus RTU (`DEC:PROT MODBUS`, System > Decode > Protocol Modbus): UART bytes on RS-485's input grouped
  into frames by their silences, the address, function, data and CRC-16 (checked) shown.
- Decode: CAN (`DEC:PROT CAN`, System > Decode > Protocol CAN): Classical frames from a transceiver's RXD or CANH -
  CANL on CH1 - CH2 (Decode > Input, `DEC:CAN:SOUR`), at a set or detected bit rate up to 1 Mbit/s (Decode > Bit
  rate, `DEC:CAN:BITR`) and sample point (`DEC:CAN:SAMP`): resynchronised on edges, destuffed, the CRC and ACK
  checked; 11- and 29-bit IDs, remote frames. CAN FD too (`DEC:PROT CANFD` selects the same decoder): up to 64
  bytes, the data phase at `DEC:CAN:FD:BITR` and `FD:SAMP`, the stuff count and CRC-17/21 checked. `DEC:DATA?`'s
  value column widens past two digits for IDs and CRCs.
- Decode: LIN (`DEC:PROT LIN`, System > Decode > Protocol LIN): break, then each frame read at its SYNC's own bit
  time: the ID with its parity, the data and the checksum (enhanced or classic, `DEC:LIN:CHEC`), checked; lengths per
  ID with `DEC:LIN:LENG`, else taken from the response. Baud and source are UART's. `DEC:RES?` no longer shows a
  second channel's levels left from an earlier I2C or SPI decode.
- Decode: RS-485 (`DEC:PROT RS485`, System > Decode > Protocol RS-485): UART across the pair, CH1 - CH2 from one
  record in volts (each channel at its own V/div, probe and position), or a receiver's RO on one channel (Decode >
  Input, `DEC:RS485:SOUR DIFF|CHAN1|CHAN2`, kept over power-off), with OpenOSC's `DEC:RS485:POL`. It takes 8 KB of RAM
  for the second channel's record.
- Decode: RS-232 (`DEC:PROT RS232`, System > Decode > Protocol RS-232; kept over power-off): UART on a line inverted
  as TIA-232 has it, with the UART framing and baud settings. An older build given the record decodes UART instead.
- Meter: the top bar names resistance `RES`, as the other functions are named in words (it showed `Ω`).
- Meter: Settings > Meter > Diode beep (Off, the default; `SYST:DMM:CONT DIODEBEEP`; kept over power-off): in the
  diode test the buzzer holds while the leads are shorted (0.100 V or less), beeps once on a silicon junction
  (0.450-0.900 V) and twice on a likely Schottky (in between); once per contact after OL, never in hold, relative or
  auto hold (OpenOSC 5fb025e's diode tones, on the scope's own beeper rather than a Wireless Module). Every sound now
  goes through one player, so a key beep no longer cuts auto hold's beep short or the other way round.
- SCPI: OpenOSC's `SYST:WIRE:BUZZ`, `SYST:WIRE:BUZZ?` and `SYST:WIRE:BUZZ:STOP` (its Wireless Module buzzer). This
  model has none: the query reads `0,0`, a melody is checked as OpenOSC checks it and then refused (`-221`).
- SCPI docs: OpenOSC 0.23.20's new decoders (`DEC:PROT MAVLINK|SBUS|CRSF|DSHOT`, `DEC:SBUS:POL`, `DEC:DSHOT:MODE`) are
  listed as not built: the names answer `-224` as OpenOSC's other missing protocols do, and a test now holds it.
- Scope: the top bar shows the sample rate, a record map as OpenOSC's (the record, the part on screen and the
  trigger; none while rolling) and the battery's percentage beside its icon, as the meter's does. The trigger point's
  marker over the grid takes the trigger source's colour, as its level does (it was orange).
- Scope toasts made consistent: the horizontal position is `Trig point` in both F2's and F3's modes (it was `H pos` in
  one, `Trig pt` in the other); the F2 hold says `View centered` (stopped: `Trig point centered`), the F3 hold
  `Level 50%, trig point centered`; the key hints all say `Up/Dn` and `L/R`; Force with the scope stopped says
  `Force: Run first`; a refused screenshot says `Busy, try again`.
- On-screen text in US English: System > Colors, the meter's Warning color, `… canceled` (Auto Setup, Self
  calibration, a screenshot). SCPI names and replies keep their spelling (`CANCELLED` is OpenOSC's).
- BLE bridge: a release build (from `git archive`, no git) reports the firmware's version, `v0.17.0` form, in
  `c3update.py --version` (it said `1`); a build in git keeps `git describe`.
- Web panel: the connect screen names its build (`Panel build <commit> · <date>`, the last change to the panel), so
  an offline copy can be told from the hosted one; in a browser without Web Bluetooth (Firefox) it says why the
  Bluetooth choice is missing.
- Web panel: Update firmware over USB (connect screen, or the menu with an HDS25S connected): picks `app.bin`, shows its
  size, CRC-32 and SHA-256, and updates through the loader as `oscupdate.py` does, over WebUSB (Chrome, Edge); it also
  finishes an update that left the scope in the loader. The panel's own SCPI link still sends no firmware command
  ([docs/web-flasher.md](docs/web-flasher.md)).
- Web panel: First install with a debug probe (SWD), on the connect screen: with a CMSIS-DAP v2 probe over WebUSB
  (the Raspberry Pi debugprobe), backs up the whole 512 KB with the unit ID, installs `install.bin` and restores stock
  from the backup, as `tools/re/mcuflash.py` does (same session, guards and checks; no OpenOCD). Built and checked
  against a fake probe; backup and install tried on a scope at 2 MHz (restore not yet; [docs/web-flasher.md](docs/web-flasher.md)).
- Web panel, link stability (OpenOSC Panel 0.34/0.38): a resync after a timeout marks its own try (`*ESE n`,
  `*ESE?`), so a late answer can't leave every later reply one behind; a failed resync makes the next batch resync
  first; a stray `#` is read as text, not as a block of NaN length (it froze the tab); a batch queued for one
  connection never runs on the next; over Bluetooth, four failed resyncs in a row (about 17 s) close the link so the
  panel reconnects, and edits wait 6 s (3 s on USB); Disconnect waits at most 1.5 s for a stalled loop.
- Web panel (OpenOSC Panel 0.38): a hidden tab over Bluetooth paces the scope loop (250 ms a pass); record readouts
  measure the channel `WAV:SOUR` already names first (one source change a pass, not two); a screenshot dialog closed
  before its image arrived no longer keeps the image in memory.
- Web panel (OpenOSC Panel 0.36): the scope's CSV and PNG buttons become one Export menu with a third choice,
  PulseView (`.sr`, a sigrok session of the full record, float volts). Full-record exports stop a running scope for
  the read and start it again as it was (Single re-armed), so CH1 and CH2 come from one record; channels of two
  records save no file.
- Web panel: a Reference menu beside Export works the scope's own reference waveforms R1-R4: save CH1 or CH2 into a
  slot, show or hide, Follow or Fixed, clear. The panel draws the shown ones as the scope does, dimmed and dashed in
  the channel's colour, and keeps up with changes made on the scope's keys. New query `:REFerence:STATe?` (a
  signature that changes with each save or clear, and the held, shown and follow masks) and `SYST:CAP?` token `REF`.

## 0.17.0 (2026-12-06)

**Update in this order:** the scope, then the bridge (the BLE level in `SYST:WIRE:RSSI?` needs both; an older
bridge keeps working with the new scope).

- Review fixes: the scope's soft-key cards no longer come up by themselves after 24.8 days without a key, nor under
  the trim results; meter and generator top-bar text sits on the pills' line.

- Meter voltage warning: from 60 V DC by default, OpenOSC's (was 48 V); 30 V AC as before. A threshold set to 48 V
  by hand was stored as the default, so it reads 60 V now (owner, 2026-12-06).
- Web panel: the meter page's "Hazardous voltage" banner follows the scope's own voltage warning (on/off, the DC and AC
  thresholds, on at the threshold, held down to 95 %), as the scope warns; `SYST:CAP?` lists `VWARN` for it. Older
  firmware keeps the panel's fixed 60 V DC / 30 V AC (openosc-panel 8d8a52f).
- `SYST:WIRE:RSSI?` (OpenOSC's): `NAN,<BLE dBm>,0`, the level from the BLE bridge, which appends it to a host's line
  holding that query alone; `NAN,NAN,0` over USB. `SYST:CAP?` lists `RSSI`. The bridge is no longer strictly
  transparent (owner, 2026-12-06), but still answers no command itself.
- Web panel over Bluetooth: the link's level in the status bar every 5 s, and an amber warning at -81 dBm or when a
  poll takes over 1 s, cleared after two good polls, hideable (openosc-panel 8d8a52f). Needs the new scope firmware
  and bridge; with an older bridge only the stall warning works.
- Web panel: +Width and −Width readouts (Measure), computed in the browser from the trace on screen: 50 % crossings,
  interpolated, mean of the complete pulses; "≈" under 10 trace points, "—" when no pulse is complete (openosc-panel
  fbf32c8).
- Web panel: upstream's cleanup taken in (shared slider and typing guard, the meter page split into components so a
  reading no longer re-renders all of it); no behaviour change (openosc-panel fabe5d4).
- Web panel FFT: the peak's frequency tag moves below a level label it would cover, on a backing of its own; the
  periods note counts the analysed part, and a spectrum cut to a wireless link's read limit says so (openosc-panel
  8d8a52f).
- Web panel decode table: an ID column (address, CAN ID) when a decoder reports one; OpenOSC's only, FreeHDS's
  `DEC:DATA?` has no such field (openosc-panel 8d8a52f).
- BLE bridge: advertises every 20 ms for 30 s after power-on or a disconnect (then 152.5 ms as before), so a host
  finds it at once; its blue LED no longer flashes per transfer (the C3 sits in a closed case).
- **OpenOSC's look** (`docs/ui-look.md`) in Adobe's Helvetica bitmaps from X11 (Adobe/DEC licence) in place of the
  X11 fixed fonts, two sizes: 12 px for titles, labels and the top bars, 14 px for values and rows; one font per item,
  no bold, every stroke 1 px (IBM Plex Sans, tried first, mixed 1 and 2 px stems). Text sits with its capitals in
  the middle of its pill, card, key or row (`gfx_text_top`). The loader keeps the fixed fonts.
- Scope soft keys are OpenOSC's cards: F1 Scale (the selected channel's V/div and the timebase, `1V 1ms`; `0.5V`
  for 500 mV and then `0.5s` for 500 ms where the pair is too wide), F2 Position (channel,
  coupling, probe), F3 Trigger (source and sweep, in the menu's words: `CH1 Auto`), F4 Analyze or Cursor; the selected card filled in the colour of what
  it moves. The top bar carries the trigger's edge, source and level, as OpenOSC's (no channel scales); the trigger
  point is told by its toast. The cards show for 4 s after an F-key or arrow (they never showed on the scope before
  this fix: only in the previews); otherwise the values alone sit on one line under the grid, so its last half
  division stays visible. The measurement and cursor strips sit above the cards.
- Top bars: USB, BLE and the generator's output as "U", "B" and "G" pills, as tall as the bar (rows 1-17). Generator cards titled Wave and Frequency.
- Meter: the reading stays seven segments (Plex digits, tried, were half their height across the width); the unit
  is in Plex instead of the medium font at 2x. Its soft keys are cards too; the trend's scale labels no longer lose
  their last letter.
- Meter keys in OpenOSC's groups: F1 V (DC, AC, Hz), F2 Res/Cap (Ω, continuity, diode, capacitance), F3 A (DC, AC),
  F4 mV, or mA from current; F3 replaces holding F1 or F2 for current. The cards show the groups (the top bar names the
  function); N, the readings counted, follows Min, Avg and Max when it fits.
- Generator and Settings rows: one font, Helvetica 14, ON and OFF as words in it; a row with no use shows `--`.
  The number editor hides zeros left of its first digit and the cursor. Units follow numbers without a space
  everywhere on screen (`10s`, `2.00div`, `12.000V`; SCPI replies keep theirs). Generator cards: `Amplitude`, and the
  frequency as the row shows it. Analyze's `Measurements` row is `Measure`.
- Toasts only for what the screen doesn't show: a limit, a refusal, a result, a hint. Arrows on V/div, timebase and
  trigger level, the sweep, CH2, the edge, the generator's output and load, relative and auto hold off raise none.
- Back on the scope closes the decode table (View back to Strip), so the waveform returns without the menu.
- Trim results: a table with real columns. The meter trend's labels show four digits when two would read the same.
- Scope: the timebase as `5ns`, not stock's `5.0ns`; F4 `Menu` for `Y-T`; a drawn trigger edge in the top bar.
- Meter: Settings > Meter > dBm (Off, the default; 50 Ω; 600 Ω; `SYST:DMM:CONT DBM`): in AC V and AC mV the state row
  shows the reading as power into that reference to 0.1 dB (`13.0dBm` at 1 V into 50 Ω, `2.2dBm 600Ω` into 600 Ω),
  not while relative (OpenOSC d733ac4, which shows 50 Ω always).

## 0.16.0 (2026-12-04)

**Update in this order:** Tools-Bench and the hosted panel, then the scope, then the bridge (its self-test accepts the
new name; an older bridge keeps working with a renamed scope).

- **Renamed FreeHDS** (OpenHDS until now; another project took that name for Owon's HDS2202S): `*IDN?` says
  `FreeHDS,HDS25S,...`, the USB product string `FreeHDS HDS25S`, the About box, the loader's screen and the web panel
  follow. Host tools, the panel and the bridge's self-test still accept `OpenHDS` and `OpenScopemeter`. Loader V17 (its
  USB strings and screen). Update Tools-Bench first: older `hds25s.py` doesn't know the new name. Update the hosted
  panel before a scope too (push `main` and wait for the hourly rebuild, or rsync `dist`): an older panel refuses
  `FreeHDS`. The USB drive's label is `FREEHDS`.
- Meter: the diode test's OL no longer sets off the voltage warning (red reading, red/green key light): it is an
  open junction at the test's own few volts, not an unknown voltage.
- `:DEBug:PC3?`: the board temperature stock calls "tempertur" (PC3), raw. It sits beside a part that heats, so it
  is no cold junction for a thermocouple (owner: no temperature mode; `tools/pc3log.py` logs it).
- Review fixes (Fable, f4ad6ac..c74c2e0): the strips' dotted line drew one dot past its end when it started on an odd
  column and ended on an even one (not reached by today's layout; `test_hdots_reference` checks it against single
  pixels); `drawprof.py --heavy both` now turns CH2 on; the panel checks that all three names connect.
- Review fixes (Fable, c6cbdb3..v0.15.0):
  - Scope top bar: every V/div, coupling and probe fits its readout (`10kV GND 1000X` lost its X, a 1000X probe read
    as 100); `test_readout_fit` checks all 120 and the row against the icons.
  - Scope strips: the outline drawn in two passes (`gfx_text_halo`) instead of nine and the dots by row, the same
    pixels: a scope frame 5.6 ms on the scope, a reply that lands mid-frame waits 6.3 ms at worst (`tools/respcheck.py`;
    543k instructions on average, 968k before the fix, 435k before the strips). With eight measurements or Source Both
    and the cursors on, a frame 10.6 ms and the worst reply 10.7 ms (`respcheck.py --heavy`; 12.1 ms before the dots
    were written by words).
  - The meter's key light and voltage warning follow every loop pass (`meter_ui_tick`), not only frames drawn: a long
    Bluetooth reply turned the light red although readings came.
  - No strips under an open menu or the decode table; two close cursors' tags stacked instead of covering each other;
    `CAL` at the grid's top right, clear of the cursor tags.
  - Generator: a frequency below 1 kHz to the millihertz (0.4 Hz showed as `0Hz`, without its period).
  - Unused widgets removed (`ui_meas_panel`, `ui_readout_row`, the status bar's timebase, trigger and rate); docs made
    current (OpenOSC comparison, user guide).

## 0.15.0 (2026-12-04)

**Update the scope first, then the bridge**: the new bridge sends the scope its clock sync, which an older scope refuses.

- Date and time: there is no clock crystal, so host tools set it when they connect (Tools-Bench `hds25s.py` and its
  tools, `oscupdate.py`, the web panel) and the BLE bridge, whose clock runs on while the scope is off, gives it back a few
  seconds after the scope starts; the newer setting wins either way. Shown in About (ticking) and `INFO.TXT`, not on the screens
  (owner); the drive's files carry it as their date (2026-11-30 while none is set), and a meter log's CSV header its start
  (`Time (s) from 2026-12-03 21:14:05`). `SYST:DATE`, `SYST:TIME`, `SYST:TZON` (SCPI-99) and `SYST:CLOC:SYNC?`; `SYST:CAP?`
  lists `CLOCK`. The bridge's one command of its own (it stays transparent otherwise).
- Meter screen redesigned (owner, with two review opinions): the function row and the bar graph are gone (U15 converts
  about twice a second, so the bar was no faster than the digits); the range follows `AUTO` in the status bar, which turns
  red in current mode; `HOLD`, `AUTO HOLD` and `REL` with its reference sit in a row right above the reading; the digits
  span the width at one height for every reading (about 110 px, the widest reading's, right-aligned), 0.8 as wide as
  tall, a 5-digit reading's leading 1 a narrow half digit as on a 19999-count LCD, and 0.7 for a reading too wide for
  that (`-0.1234`; owner); Min, Avg
  and Max in the medium font and the reading's unit and decimals, with that unit at 2x at the right, centred between the digits and the soft keys (in the trend view the unit
  stays beside the smaller digits); the count is left out.
- Measure > Amplitude (`Amp`, top minus base: the FPGA's, or the record's with Span Record; `MEAS:SHOW VAMP`).
  Switched on, it is the panel's twelfth bit. With Span Record, a record of under 4 counts' swing shows its pk-pk.
- Meter voltage warning (OpenOSC #327): a yellow triangle with a bolt at the right of the state row from 48 V DC or 30 V AC
  (owner; OpenOSC 60 V DC), or on OL in V or mV; it clears below 95 %, and shows while held or relative. Settings >
  Meter: Voltage warning, Warn at DC, Warn at AC (10-250 V), Warning colour; `SYST:DMM:CONT WARNING|WARNDC|WARNAC|
  WARNCOLOR` (`<menu>:CONT` now has number rows); kept. As OpenOSC's: the sign is the warning, the reading keeps its
  colour by default; the 95 % hold-on only within one function, and a raised threshold applies at the next reading.
  Frames the meter leaves out (switching, settling, U15's first after a range change) keep the state.
- Settings records may be 256 bytes (128 before; this build writes 136). An older build skips the longer record: after a
  downgrade it loads the last short record still in the flash, or its defaults; back on this build, the settings
  saved meanwhile win over the longer records from before.
- Generator Load, High-Z or 50 Ω (a row on the generator screen, whose preview is 16 px shorter for it; Settings >
  Generator; `OUTP:LOAD 50|INF`; kept): amplitude and offset are set and shown at the load, as stock's; at 50 Ω the
  open-circuit output is twice the figures and the limits halve; `50Ω` in the status bar. Self calibration's image
  step runs at High-Z and puts the load back.
- Generator shape library: Shape **Arb** plays one of stock's 14 extra shapes, picked on a new Wave row (StairUp/Dn/UD,
  ExpRise/Fall, Log, Sinc, Gauss, Lorentz, HSine, AmpALT, AttALT, BesselJ, BesselY), computed by the scope in float
  (`genwave.c`: our formulas and maths, not stock's tables), up to 1 MHz; each fills the amplitude end to end.
  `SOUR:FUNC ARB` (was -241) and `SOUR:ARB:WAVE`; Settings > Generator > Wave; kept.
- Meter: the big view's unit sits midway between the digits and the soft keys (owner).
- Scale (F1): a held arrow steps V/div or time/div once per 500 ms, not every 80 ms (OpenOSC #280); a press always steps.
- `SYST:SET? "scope.keys.keep_offset"` and `"generator.reference_output"` read `true` (OpenOSC's paths: Auto Setup
  never moves a position here, and the probe terminal is always on).
- Meter: Min, Avg and Max at the same places in both views.
- BLE bridge clock while the scope is off: the 17.5 MHz RC / 256 as its slow clock instead of the 136 kHz RC, which
  gained 1.55 % overnight (about 5 µA more in deep sleep), and a learned rate correction taken off each deep sleep,
  updated whenever a host sets the time after 2 h or more of sleep (`bridge/main/clockrate.h`; docs/bridge-ota.md).
- Meter statistics restart after a range chosen by hand (key, `:DMM:RANGE`); an autorange step keeps them (owner).
- Title bar: `BLE` in blue on every screen while a Bluetooth host has sent a command in the last 10 s (the bridge's clock
  sync aside: the scope can't see a connection itself); the meter's `LINK` is gone, its fault states (`STARTING`,
  `STALLED`, `NO LINK`) stay (owner).
- A pending waveform record is dropped when the scope screen is left or another capture ends before it is read (it shares
  the buffer with the meter's trend, and must match its picture); a meter log's time no longer wraps after 49.7 days.

- Meter logs: Settings > Meter > Log On records the reading every Log interval (1 s to 10 min, OpenOSC's; kept over
  power-off) until Off, leaving the meter or full (about 400,000 readings); `REC` while it runs, auto off waits. The last
  20 logs are kept, sharing the space (a new one takes room from the oldest), each `METERnnn.CSV` on the USB drive (time,
  value, unit, function); `SYST:DMM:CONT LOGSTART`, `LOGINTERVAL`. A log started before this build's start-time format is
  not found (unreleased).
- Meter keys: holding F1 or F2 for 1 s selects DC or AC current, and in current returns to DC or AC V (was HOR twice;
  their taps now act when let go); F3 and F4 also leave current; HOR and CH1/2 do nothing on the meter now. Down shows
  the trend and Up hides it (was CH1/2), Left and Right set its span (was Up/Down); the key hint line is gone, and the
  big view's digits grow into its place (122 px, were 96).
- Flash: only the hot code and the constants must sit in the zero-wait flash now; the rarely run (cold) files follow
  them and may run past it (owner). The hot code and constants have 30 KB of the zero-wait flash left (the cold code,
  26 KB, still fits in it too, after them).
- A screenshot Save while the scope is stopped also stores the whole record of each channel shown as `WAVnnnn.CSV`
  beside `SHOTnnnn.PNG` (time from the trigger, volts at the probe tip, 8,000 points).
- The USB drive is FAT16 with 8 KB clusters now (about 330 MB, nearly all the logs' reserved regions; nothing is stored for
  it); it was FAT12. The logs use `0x200000`-`0x6FFFFF` of the data flash, clusters stock's FAT marks free (owner).
- One reply reader for USB and BLE (`reply_rd.c`, host-tested); no change in what either link sends.
- Decode > View: Table, the decoded frames as a table over the grid (number, time from the trigger, value, the UART
  character; errors red), scrolled with the arrows, kept over power-off; `SYST:SET "scope.decoder.view"`.
- Meter: a Trig/Δ tap now toggles auto hold and a 1 s hold toggles relative mode (swapped, owner).
- Settings > System > Colours: Standard or High contrast (black background, white text, saturated accents; the traces
  and grid keep their colours), on every screen and in screenshots, kept over power-off;
  `SYST:SET "scope.appearance.scheme"` (OpenOSC's path).
- Trigger > Save on Single (`:SAVe:SHOT:SINGle ON|OFF`, kept over power-off): a Single capture that completes saves a
  screenshot by itself, 0.7 s later, once the captured trace is on the screen: arm it and leave the scope.
- Meter: a current function chosen by its key stays across a visit to another screen; coming back to the meter returns
  to it (was DC V). The leads are still switched to volts while another screen shows, and boot never starts in current.
- The screen is drawn in bands of 48 rows and sent band by band (`frame.c`), instead of kept whole in RAM and sent by
  DMA: 30.7 KB of static RAM freed (about 31 KB free now, was 0.6 KB). Same pixels as 0.14 (every preview screen and
  the emulated FPGA writes compared, and checked on the scope); a frame now holds the main loop for its painting and the
  3.2 ms send (a scope frame 6.0 ms), with the bridge's receive ring serviced between bands: a reply that lands mid-frame
  waits up to about 3 ms on the scope screen and 10 ms on the generator's. `tools/respcheck.py` measures this.
- Loader V16: the same screen, sent by the CPU as before; the DMA self-test it no longer needed is gone (it shares
  `lcd.c` and `gfx.c` with the main image).
- Scope screen (Fable reviews, 2026-12-04): the measurements and the cursor readout are strips along the grid's bottom
  instead of boxes over the signal (even columns, as few rows as fit); one state pill (`AUTO`/`TRIG` green, `WAIT`
  orange, `STOP` red) instead of RUN/STOP and a word; cursor tags `T1`/`T2`, `V1`/`V2`; with the cursors on F4 reads `Cur T1+2` (`Analyze` left no room
  for it), and a test checks that every soft-key value fits.
- Scope soft keys as the footer (owner, 2026-12-04): their values alone, F1 the timebase, F2 the trigger point as a
  time, F3 the edge and level; the channel readouts move to the top bar (the timebase, trigger and sample rate leave
  it); the grid's last 15 rows are no longer covered; `CAL` at the grid's top left.
- Play/Pause key light patterns (owner, 2026-12-04; red, green while PB9 is low): scope green running, a flash per
  trigger in Normal, a slow blink while Single is armed; meter green while readings arrive, a double blip while held, 8 Hz
  red/green during the voltage warning; generator green with the output on; three flashes every 10 s on low battery
  (`src/led.c`, `tests/test_led.c`).
- Meter voltage warning: the digits turn red by default (owner, 2026-12-04; was OpenOSC's unchanged colour, now the
  choice White).
- Generator screen: the preview scales to the signal (+-20 mV ... +-5 V, 1-2-5), its levels and period in rows of their
  own; the frequency to the hertz (`1.234567MHz`); at 50 Ω the open-circuit amplitude under the preview; the Ampl key
  in Vpp.

## 0.14 (2026-12-03)

**Update the scope first, then the bridge** (`tools/oscupdate.py --ble app.bin`, then `tools/c3update.py ble_bridge.bin`): the
link runs at 1.5 Mbaud now, and a scope and bridge of different rates don't talk over Bluetooth. USB reaches the scope at any time.

- Web panel over Bluetooth: while a reply is overdue it sends an empty line each second, which keeps the bridge awake (Auto
  Setup's reply was lost); the scope view is labelled a Bluetooth preview.
- The BLE bridge link runs at 1.5 Mbaud (was 460800; loader V13): a screen-view read over Bluetooth 39-64 ms (was 85-93),
  a two-channel record 0.4 s (was 1 s). Update the scope first (USB or BLE), then the bridge. The bridge's flow control
  keeps 6 KB of headroom and resends an XOFF that wasn't heard after 20 ms.
- Loader V15 queues a whole update window (32 lines, was 3): BLE updates at 1.5 Mbaud resend nothing (13.8 s);
  `oscupdate.py --ble` prints the loader's UART counters and errors at the end.
- USART0: a batch of commands that outruns the 3-line queue waits in the receive ring instead of losing a line (`-363`;
  the panel over Bluetooth stalled 3 s at a time at 1.5 Mbaud).
- Panel over Bluetooth: status every 1.5 s, settings every 4 s and after an edit; the header names only OpenHDS.
- Web panel over Bluetooth (the ESP32-C3 bridge): meter, generator and the scope's screen view (about 11 a second; Record
  mode off there), Bode USB only; the bridge's `B64` lines decoded. Checked by the owner in Chrome.
- Meter screen: AUTO or MANUAL only for functions with ranges to choose (not diode, continuity, current, frequency).
- **Changed for scripts:** `:SAVe:SHOT:LIST?` and `:SAVe:SHOT:DATA?` are retired for OpenOSC's `MMEM:CAT?` and
  `MMEM:DATA?` (one dialect); the list no longer gives each shot's uptime and screen. Tools-Bench `oscm.py shots` uses them.
- Over BLE, `WAV:FRAM?` with both channels on came up 127 bytes short (the second channel did not fit behind the
  unsent rest); it is now whole and identical to USB's.

## 0.13 (2026-12-03)

- `MMEM:CAT?` and `MMEM:DATA?` (OpenOSC's file commands) list and fetch the Save key's screenshots, named as on the USB
  drive; `SYST:CAP?` lists `FILES`. The web panel's Files dialog shows them.
- Web panel: follows the scope's Mode key; Bode works on the HDS25S (both channels from one `WAV:FRAM?`); its hardware
  check changes every setting and reads it back.
- `WAV:VIEW?` (OpenOSC's live view): the screen's 300 columns as drawn, read without stopping the acquisition. A record
  read (`WAV:FRAM?`, `WAV:DATA?`, `WAV:MEAS?`) stops and restarts it, which blanks the trace on screen for a moment; a
  client streaming records left the screen blank. The web panel's live trace now comes from it. `SYST:CAP?` lists `VIEW`.
- The web panel (`panel/`, MIT): Fyfar's OpenOSC Panel, taught the HDS25S. Scope, meter and generator in the browser
  over USB, no app; features from `SYST:CAP?`, our board's ranges, queries we don't have never sent (`docs/panel.md`).
- The BLE bridge's firmware (`bridge/`, MIT, from Tools-Bench `hds25s/firmware/ble_bridge`), its update tool
  `tools/c3update.py`, `tools/oscupdate.py` and `docs/bridge-ota.md` moved into this repo: both ends of the link are
  changed, tested and released together. The bridge's flow and identity tests are ctest `bridge_flow` and `bridge_idn`;
  `tools/check_layout.py` compares the link rate on both sides and no longer needs Tools-Bench; the update tools still use
  Tools-Bench's `hds25s` library and venv. Nothing on the scope or the bridge changes.
- Replies to the BLE bridge (USART0) go out by DMA in chunks of up to 256 bytes, one interrupt a chunk instead of one a
  byte: the groundwork for a faster link (at 4 Mbaud an interrupt a byte would take 10-15 % of the CPU). At XOFF the chunk
  in flight finishes (256 bytes at most; the bridge keeps 3 KB or more spare). Before a jump into the loader the channel is
  stopped after the last byte.

## 0.12 (2026-12-03)

- OpenOSC's new SCPI (its 0.23 line, GitHub #333), and our own names for the same things retired (one dialect):
  `SYST:SET "path",value`, `SYST:SET?` and `SYST:SET:KEYS?` give the Settings rows by OpenOSC's `settings.json` paths
  (brightness in percent, 10-100, onto our ten levels; Dim after, Auto off, Wake on; the fixed ones read their one value);
  `<menu>:CONT`, `:CONT?` and `:CONT:OPT?` set and read menu rows by OpenOSC's tokens (`DISP` GRID and the cursors,
  `CHAN<n>` ENABLED, COUPLING, PROBE, SCALE, `MEAS` BASIS, `SYST:DMM` RELATIVE and RESETSTATISTICS); `ANAL:ACT` runs
  CENTERCHANNELS, RESETPAN, TRIGGERMIDPOINT and ARMSINGLE. Gone: `:SYSTem:DISPlay:BRIGhtness`, `SYST:POW:WAKE`,
  `:MEASure:SPAN`, `:CURSor:DISPlay`, `:DISPlay:GRID` (docs/scpi.md "Menu rows", "Settings paths").
- Self calibration's zero step and state are OpenOSC's `SYST:CAL:ZERO HARD|SOFT`, `SYST:CAL:ABOR` and `SYST:CAL:STAT?`
  (`kind,state,result,percent,run`), so zoyi_gui's calibration wizard runs it; `:SYSTem:TRIM:RUN ZERO`, `:ABORt` and
  `:STATe?` are gone. The image step stays `:SYSTem:TRIM:RUN IMAGe` (owner: OpenOSC's `SYST:CAL:INT` is another
  procedure). `SYST:CAL:GAIN` and `:INT` give `-241`.
- `SYST:CAP?` lists what is served (`CHAN=2,REC=8000,INTL=AUTO,...,DATA=WAVE;ENV;MEAS;DEC;CONT;MENU,CAL=ZERO`), so
  zoyi_gui shows its Menus panel and calibration wizard.
- The Mode key as OpenOSC's (#293): a tap switches between scope and meter (from the generator, to the scope) when the
  key is let go, and a 1 s hold opens the generator (from the generator, the meter). Scripts that pressed Mode twice
  for the generator hold it instead (`:SYSTem:KEY MODE,1200`) or send `SYST:MODE GEN`.
- No low-battery power-off while charging (OpenOSC 83cd207): a flat cell on precharge reads under the cut-out for
  minutes, so a plugged-in scope could switch itself off. Charging that starts ends a running count.

- Generator square from 10 kHz up is the pulse table at 50 % on the DDS, so its frequency is exact: stock's square engine
  rounds each half period to 8 ns, and read 992.1 kHz at 1 MHz and 4.808 MHz at 5 MHz (measured on a Keysight 4000X;
  now within 0.001 %, duty 50.0 %, edges 10-18 ns). Below 10 kHz it stays on stock's engine (25 ns edges, under 0.01 %).
- Square and pulse go to 10 MHz (was 5). Their edges are 20 ns, from 5 MHz 10 % of the period, never under 10 ns: the
  old 400-entry cap made edges shorter than a DAC clock above 6 MHz, which then jumped on its 8 ns grid (1.6 ns period
  jitter at 8 MHz). Measured: 89-241 ps jitter to 12.5 MHz, duty 49.8-50.2 %, overshoot at most 2.2 %. A short pulse at
  these frequencies is mostly edge: a 25 % pulse at 10 MHz still reaches its top, a 90 % one no longer reaches its
  base (the 10 ns low part is shorter than the two edges).
- A pulse at high duty and frequency (99 % at 5 MHz) no longer writes past the generator's 8192-entry table.
- Scope RMS is right at 200 ns/div and faster (one sample per column): it is now taken from the screen's values, as
  the FPGA's RMS sum there read a 1.24 V RMS sine as 0.73 or 1.77 V by where the wave fell (stock reads that sum too).
  Measured on a Keysight sine: 1.227 V at 200 ns/div, within 0.5 % with the trace moved off centre.
- A measurement right after a settings change waits at most 100 ms for the screen's values (was 1 s), so its reply
  arrives over BLE: the bridge gives up after 2 s.

## 0.11 (2026-12-02)

- Screens refresh up to 30 times a second (was 10): menus, keys, cursors and readouts respond sooner; the traces are the
  FPGA's and unchanged. Measured: the main loop 4 % slower, the meter and USB unchanged.
- Generator amplitudes of 10-19 mVpp come out as set (stock's calibration gave 20 mVpp below its first point). Checked
  with them: the frequency reads 998-1000 Hz for a 1 kHz sine of 10 mVpp at 10 mV/div.
- V/div while stopped rescales the stored record about its position (FPGA `6C`-`71`, as stock), and the measurements and
  waveform replies keep the V/div it was taken at; rolling, a V/div change restarts the acquisition 300 ms later.
- At -3.5 to -4 div the ground and trigger markers show over the soft keys instead of under them; with the cursors on, the
  measurement panels start below the time cursors' tags (tag 2 covered the panel's title).
- The trigger level's number editor steps at least one count (40 mV at 1 V/div at the tip), so every Up/Down press moves the
  level; before, 10 mV steps were rounded away.
- Force trigger (Trigger and Analyze menus, `TFOR`/`TRIG:FORC`): one frame now without a trigger, through FPGA register 30
  (stock's, now understood); a waiting Single capture completes.
- README and AGENTS.md tightened; `tools/loc_report.py` (lines per area).
- Meter: the AC Hz title is "AC Freq" (the longer one ran into the range); AC frequency confirmed on the unit.
- Auto Setup with no signal sets the trigger level to 0 V instead of keeping the old one, which could miss the next
  signal (V/div, timebase and sweep still come back).
- Measure > Source Both (`:MEAS:SOUR BOTH`): CH1 and CH2 panels side by side, the first 4 items each; kept in the
  settings record's former thermocouple byte (0 = one panel, so older records and builds are unaffected).
- Measurement panel: a space between value and unit (`250.0 Hz`); the counter (`Ctr`) at 5 digits (`1.0000 kHz`), as
  more would only show the scope's own clock error.
- Docs: the probe compensation terminal (3.3 V, 1 kHz, always on, needs no firmware) in `docs/hardware/README.md`.
- Auto Setup keeps each channel's position and picks a V/div at which the trace stays on the screen there (it used to
  fit the signal around 0 V, so a moved trace clipped).
- Timebases: 5 ns to 10 s/div, every one checked on the scope (Tools-Bench `tbcheck.py`), so the footer's `EMU` tag
  is gone; stock's 20 s-1000 s are dropped (a stored one loads as 10 s).
- `WAV:DATA`'s time axis: t = 0 is the trigger as measured (it was 32 samples off, up to 255 at 5-100 ns/div, and
  ignored the position's true samples per column at 500 ns); `TIM:OFFS` is in seconds at 25 columns a division (it
  moved the trace 1.2 times as far). `:DEBug:WINDow?` adds the capture's pre, post, fine delay and trigger sample.
- Reference waveforms R1-R4 (Settings > Reference, `:REFerence`): Save keeps a channel's screen trace in the data flash
  (kept over power-off and updates), drawn in violet where it was seen (Fixed) or at its channel's V/div and position now
  (Follow, `:REFerence<n>:FOLLow`); which ones show and follow is kept in the settings. The
  FPGA's own reference slots showed nothing when loaded as stock does, so the firmware draws them.

## 0.10 (2026-12-01)

- After an update or at power-on the screen stays dark until the main image's first frame, instead of showing the
  loader's last picture for about half a second (the fault screen lights itself).
- Code and docs trimmed: unused functions, historical plans and research (tag `v0.9` keeps them), one OpenOSC comparison
  (`docs/openosc-compare.md`), `docs/todo.md` with open items only.

## 0.9 (2026-12-01)

Review follow-ups, checked on the loopback:
- Freq, Period, Ctr and Duty keep the count taken with the trace when stopped (the gate counter counts on: they followed
  the live input).
- Measure items from Ctr on are stored in their own byte, so a downgrade to 0.6 keeps the settings and trims.
- Reg 29 with CH2 off carries CH1's coupling in both fields, as stock (no visible difference measured).
- The meter's Settings menu repeats a held key; Restore defaults ends the key beep before its save.

## 0.8 (2026-12-01)

- System > Wake on (Keys only, Meter, Scope, Both; `SYST:POW:WAKE`): activity on the screen on show restarts Dim after
  and Auto off, as OpenOSC #169. Meter: a tenth of the range, an autorange step, OL turning into a value.
- Number editor: leading zeros muted; on the frequency grid Left x10, Right /10, F2 edits digits.
- ZT703S generator nodes (`SOUR:LEV:PROF|LOW|HIGH|PATH`, `SOUR:SQU:DRIV`) answer NAN and -241, as OpenOSC.
- USB counts as attached only while the host sends frames: a pulled cable clears the top bar USB tag and no longer
  keeps the scope from Auto off.
- Measure Span Record follows every stop (a quick Single kept the previous record's values); the Restore defaults box
  closes on a mode change (it stayed armed behind the scope screen).
- On macOS a shot saved while the drive is mounted appears after Eject and replug (documented).

## 0.7 (2026-12-01)

**Renamed OpenHDS** (was OpenScopemeter; repo Hardware-OpenHDS). `*IDN?` now answers `OpenHDS,HDS25S,<serial>,<version>`,
the USB product is `OpenHDS HDS25S` and the drive is labelled `OPENHDS`. Tools-Bench and the BLE bridge accept both names.

Scope:
- Channel coupling DC, AC and GND, a 20 MHz bandwidth limit per channel, Grid on or off, a key beep.
- Timebase Mode Auto, Roll (from 20 ms/div) or Normal; Acquire Mode Peak (peak detect).
- The FPGA's gate counter is the frequency source wherever it has a count: 7-digit Counter and Duty in the panel.
- Measure Span Record: when stopped, max, min, pk-pk, mean and RMS come from the whole 8000-sample record.
- Rows with no hardware path were removed: Invert, Depth (always 8K), CH1 Display (always on), Persistence and Averages.

All screens:
- System opens Settings on the meter (Meter page: trend span, trend graph, auto hold, debug line) and the generator,
  with one System page shared by all three.
- Every menu setting has an SCPI command; OpenOSC's command set is the only dialect (stock's Owon forms are gone).
- Screenshots as PNG made on the device; the Save key keeps 20 in the data flash.
- USB is a composite device: SCPI, a read-only drive (screenshots, calibration, log, settings) and a serial port.

Meter:
- The thermocouple mode is removed: the MCU's sensor cannot serve as the cold junction (about 10 degrees off).
  Settings from 0.6 still load; one left in that mode starts in DC V.

Platform:
- Flash layout V2: the main image in zero-wait flash, settings in the SPI data flash, two loader slots updated by the
  main image (loader V12). Updates over USB or BLE with `oscupdate.py`; BLE flow control (XON/XOFF) at a fixed 460800.
- Review fixes from 2026-11-30 (fault screen, stalled updates end after 30 s, and others: docs/reviews/).
