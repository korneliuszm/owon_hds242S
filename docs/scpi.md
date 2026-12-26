# SCPI reference

Commands the main image answers over USB (`1209:0002`, product string `FreeHDS`) and over USART0, the BLE
bridge's link. It keeps its own identity, never OpenOSC's (owner, 2026-12-11; `*IDN?` and `SYST:CAP?`
[below](#openoscs-desktop-commands)); Fyfar's OpenOSC Panel takes it through the owner's fork ([panel.md](panel.md)).
Since 2026-11-30 OpenOSC's command set is the only dialect (owner): stock's Owon forms are gone, never two
commands for one thing, and our own names only where OpenOSC has none (decode settings, debug, the image step and trims of self calibration, screenshots).
End every command with `\n`. The loader's commands and `:SYSTem:LOADer...` are in [loader-and-updates.md](loader-and-updates.md).
`tools/host/` (`hds.py`, `oscm.py`), zoyi_gui and Fyfar's OpenOSC Panel (the owner's fork) are the clients.

`MMEM:CAT?` and `MMEM:DATA?` list and fetch the screenshots of the Save key, `:SAVe:SHOT:CLEar`, `SINGle` and `STATus?` are ours
([below](#screenshots-in-flash)).

How this set compares with OpenOSC's (every command, what the hardware allows, what to add): [openosc-compare.md](openosc-compare.md), part 2.

Three interfaces carry the same parser over USB since 2026-11-30: the vendor interface 0 (`hds25s.py`), a CDC serial port (any
terminal or serial app; `ls /dev/cu.usbmodem*`) and USART0 (BLE). A reply goes back on the link its line came from.
[OpenOSC's desktop commands](#openoscs-desktop-commands) (zoyi_gui's) are in OpenOSC's names and reply forms on all of them.

A fixed setting accepts only its current value when set; anything else is refused (`:SYSTem:ERRor?` gives `-224`) and
changes nothing, where stock silently ignores what it cannot do.

## Scope

The scope's settings, trigger, record and measurements are OpenOSC's ([below](#openoscs-desktop-commands): `TIM:*`, `CHAN<n>:*`,
`TRIG:*`, `ACQ:*`, `WAV:*`, `RUN`, `STOP`, `SING`, `AUT`). Ours, where OpenOSC has none (`src/osc_scpi.c`):

| Command | Reply / effect |
|---|---|
| `:TRIGger:COUPling DC\|AC\|LFReject`, `?` | Trigger coupling, as the menu; reply `DC`, `AC`, `LFR`. `LFReject` (Keysight's word) takes what is slower than about 39 kHz out of the trigger: our gateware only, `-241` under stock's ([gateware-firmware.md](gateware-firmware.md#trigger-coupling)) |
| `:TRIGger:HOLDoff <time>`, `?` | Trigger > Holdoff (our gateware only; after Rigol's naming, OpenOSC has none: see the note below the table): a trigger counts only that long after the last that counted, 0 (off) to 1 s, in the trigger's samples (8 ns, interleaved 4, rounded up); reply in seconds, 10 significant digits. Past the range `-222`; other than 0 under stock's gateware `-241` |
| `:TRIGger:NEDGe:EDGE <n>`, `?` | Trigger > Count (our gateware only; after Rigol's naming, see the note below the table): the Nth edge's N, 1-65535 (default 2); outside `-222`, under stock `-241` |
| `:ACQuire:TYPE NORMal\|PEAK\|HRESolution\|AVERage`, `?` | Acquire > Mode: sample, peak detect or (our gateware only) high resolution or averaging (Rigol's and Keysight's names: OpenOSC has none; high resolution is a CIC2 filter where the FPGA image has it, else the mean: [gateware-cic.md](gateware-cic.md#the-firmwares-part); reply `NORM`, `PEAK`, `HRES` or `AVER`; the last two `-241` under a gateware without them; `src/menu_scpi.c`, as are the rows below) |
| `:ACQuire:COUNt <n>`, `?` | Acquire > Averages, Keysight's name: 2, 4, 8, 16 or 32 captures (8 at first), in any mode; another number `-222`, a gateware without averaging `-241`. After `SING` with `AVER` the scope stops with that many in |
| `:TRIGger:OUTPut OFF\|COMP\|GEN`, `?` | Trigger > Trigger out (our gateware with it only, else `-241`, but `OFF?`; our own names, as a 4000X has no choice of connector): the compensation terminal or Gen Out. `GEN` while the generator's output is on, or with `TRIG:EDGE:SOUR WGEN`: `-221`; without a generator or its calibration `-241`. It switches nothing on: `OUTP ON` then starts the pulse, up in 2 to 3.5 s and down in 0.7 s (`OUTP?` and `?` answer what was asked at once; until it is down `LEVel` and `POLarity` are refused, `-221`), and `SOUR:*` is kept for later |
| `:TRIGger:OUTPut:SIGNal TRIGgers\|WAVEgen`, `?` | What the terminal carries: a pulse a trigger, or the generator's cycle (`TRIG`, `WAVE`; Keysight's words) |
| `:TRIGger:OUTPut:WIDTh <time>`, `?` | The pulse, 8 ns to 500 us in steps of 8 ns (5 us at first), else `-222` |
| `:TRIGger:OUTPut:LEVel <V>`, `?` | Gen Out's high level, open-circuit: 1.8, 2.5 or 3.3, else `-222`; while the pulse is on there `-221` |
| `:TRIGger:OUTPut:POLarity POSitive\|NEGative`, `?` | Inverted (`NEG`), on either output; while the pulse is on at Gen Out `-221` |
| `:ACQuire:MODE RTIMe\|SEGMented`, `?` | Acquire > Segments on or off (this and the next five are Keysight's names; our gateware with segments only, else `-241`, but `RTIMe` and its query); reply `RTIM` or `SEGM` |
| `:ACQuire:SEGMented:COUNt <n>`, `?` | How many segments: 2, 5, 10, 25 (at first), 50, 100 or 200, as the menu; another number `-222` |
| `:ACQuire:SEGMented:INDex <n>`, `?` | Stopped: shows segment n, 1 the oldest held, alone (ends `ANALyze`); `WAV:*`, `MEAS:*` and `DEC:*` then answer for it. Running `-221`, past the last `-222`. The query: the one shown, running the newest |
| `:ACQuire:SEGMented:ANALyze` | Stopped: all held segments on the screen at once, Acquire > Show All; else `-221` |
| `:WAVeform:SEGMented:COUNt?` | Segments held, while running too |
| `:WAVeform:SEGMented:TTAG?` | The shown one's trigger time after the oldest held one's, in seconds to 1 ps (`0.000072010406`); running `-221`. Running, a record read takes the newest segment; when N - 1 more triggers come before it is read there is no data: stop first, or use more segments |
| `:TIMebase:REFerence LEFT\|CENTer\|RIGHt`, `?` | Timebase > Trig point: the trigger point at 10, 50 or 90 % of the screen (Keysight's name; reply `LEFT`, `CENT` or `RIGH`). Moves the trigger point there. `TIM:OFFS` and `TRIG:POS` still count from the centre and the left edge. A stopped zoom (our gateware) keeps drawing about the screen's middle; the place counts when running |
| `:TIMebase:VERNier ON\|OFF\|1\|0`, `?` | Timebase > Fine (Keysight's name; reply `1` or `0`): `TIM:SCAL` and the arrows take timebases between the list's steps, to three digits and whole ns ([gateware-firmware.md](gateware-firmware.md#fine-timebases)). OFF puts the nearest step back. Our gateware only: `ON` under stock's is `-241` |
| `:CHANnel<n>:VERNier ON\|OFF\|1\|0`, `?` | Channel > Fine (Keysight's name; reply `1` or `0`): `CHAN<n>:SCAL` and the arrows take V/div between the steps, to three digits ([gateware-firmware.md](gateware-firmware.md#fine-vdiv)). OFF puts the nearest step back. Our gateware only: `ON` under stock's is `-241` |
| `:MEASure:SOURce CHANnel1\|CHANnel2\|BOTH`, `?` | Measure > Source (BOTH: CH1 and CH2 panels, first 4 items, the screen's values). Span is OpenOSC's `MEAS:CONT BASIS` ([Menu rows](#menu-rows)) |
| `:MEASure:SHOW <item>[,<item>...]\|NONE`, `?` | Exactly these items in the panel: `COUNter`, `FREQuency`, `PERiod`, `VPP`, `VMAX`, `VMIN`, `VAVG`, `VRMS`, `RTIMe`, `FTIMe`, `PDUTy`, `VAMP` (amplitude, top minus base; 2026-12-04; under our gateware from a histogram: [gateware-firmware.md](gateware-firmware.md#measurements-and-the-features-only-ours-has-step-5)); the query lists them in that order, or `NONE` |
| `:MEASure:DISPlay ON\|OFF`, `?` | The measurement strip shown (`0`/`1`) |
| `:SYSTem:BEEPer ON\|OFF`, `?` | System > Key beep |
| `:MEASure:CHANnel<n>:<item>?` | The FPGA's measurement registers: `MAXimum`, `MINimum`, `PKPK`, `VAMP`, `AVERage`, `RMS` (at 200 ns/div and faster from the screen's values, the FPGA's sum being wrong there) (volts at the probe tip, `%.4e`; `>` or `<` before a value clipped at the screen's edge), `FREQuency` (` %.4e` Hz), `PERiod`, `PWIDth`, `NWIDth`, `RTIMe`, `FTIMe` (` %.4e` **picoseconds**, stock's scaling); `  ?` invalid, `OFF` channel off; a frequency the screen marks `~` is still a plain number. Was `:MEASurement:CHn:<item>?` (stock's) |
| `:DEBug:WAVe:SCReen<n>?` | Debug: the FPGA's screen readout as an IEEE block of 600 signed bytes, 300 (max, min) pairs (`0x3A`, `0x3B` up to 300 ms, `0x4B`/`0x4C`, `0x4D`; one value a column at 100 ns/div and faster, sent twice), for comparing with the record (the owner's bench script `deepcheck.py`). The record itself: `WAV:DATA?` |

**Rigol's names, unverified** (2026-12-19): where OpenOSC has no command, ours follow Rigol's naming as remembered
(`TRIG:MODE WIND|TIM|NEDG`, `:TRIGger:HOLDoff`, `:TRIGger:NEDGe:EDGE`, `ACQ:TYPE HRES`). No Rigol programming guide
(DS1000Z, MSO5000) is in this repository or OpenOSC's, so these spellings have not been checked against one; a client
written for a Rigol scope may need others (such as a long form `WINDows`).

## Menu rows

OpenOSC's generic menu commands (its GitHub #333, `docs/SCPI_DESKTOP.md`; `src/menu_scpi.c`) for the rows it has a token for;
our own commands stay for the rows it has none for ([Scope](#scope)). A row goes through the menu's own path, so SCPI and the
panel can't disagree.

| Command | Reply / effect |
|---|---|
| `<menu>:CONT? <row>` | A choice or switch: `index,"name"` (`1,"On"`); an action: `ACTION` |
| `<menu>:CONT:OPT? <row>[,<start>]` | `total,count,"name",...` from `start` (0); a row with no choices `NAN` and `-221` |
| `<menu>:CONT <row>,<index>` | Sets the choice by its index (`ON`/`OFF` for a switch); an action row takes no value |
| `ANAL:ACT CENTERCHANNELS\|RESETPAN\|TRIGGERMIDPOINT\|ARMSINGLE` | Both positions to 0 (refused stopped under stock's gateware), the trigger point back to its `TIM:REF` place, the centre by default (refused while rolling), trigger level at 50 %, a Single capture: Home view in its two halves, Trigger 50 % and Single. `SAVECSV`, `SAVERAW`: `-241` (no files here) |

The rows here:

| Menu | Row tokens |
|---|---|
| `DISP` | `POSITION1`, `POSITION2` (OpenOSC's shift of a channel's drawn trace beside `CHAN<n>:OFFS`, 1/1000 of the screen's height: none here, so always `500`, its "none"; another value `-222`), `GRID` (Off, On), `TIMECURSORS`, `VOLTAGECURSORS` (Off, On: the one Cursors row here shows both pairs, so setting either sets both), `PERSISTENCE` (`0` Off, `1` Infinite: an index is a place in this list, which `:OPT?` gives, as in every row here; OpenOSC's list has `1` to `5` for 250 ms to 10 s and `6` for Infinite, so those beyond ours are `-222`), `CLEAR` (an action, Clear display: persistence starts again and a picture kept after a Stop gives way to the last capture), `INTERPOLATION` (`0` Linear, `1` Sinc, the default: OpenOSC's order; its `2`, Spline, is `-222`), `THINTRACE` (Off, the default, On: a pen of one pixel instead of three; ours, OpenOSC has none). The last four need our FPGA image, `INTERPOLATION` the one after 0.21.1's (FEATURES bit 9), `THINTRACE` the one after 0.24.0's (bit 11): `-221` without |
| `CHAN<n>` | `ENABLED` (CH1 is always on: `0` is refused), `COUPLING` (DC, AC, GND), `PROBE` (1X ... 1000X), `SCALE` (V/div at the probe tip, 10mV ... 10kV as the menu; the probe allows ten of them, from 10 mV times its factor: others `-222`; at a fine V/div the query names the nearest step, and a write sets the step it names) |
| `ACQ` | none (OpenOSC's `TIMEBASE`, `ROLLING`, ... are `TIM:SCAL` and `ACQ:*` here): every row `-224` |
| `MEAS` | `BASIS` (Screen, Record: Measure > Span) |
| `SYST:DMM` | `RELATIVE` (Off, On; On needs a reading, `-221`), `RESETSTATISTICS` (an action), `LOGSTART` (an action: starts a new meter log, or stops the one running; `-221` without a data flash), `LOGINTERVAL` (1 s ... 10 min, OpenOSC's nine: the next log's; Settings > Meter's rows), the voltage warning (OpenOSC #327): `WARNING` (Off, On), `WARNDC` and `WARNAC` (whole volts 10-250, replied bare; defaults 60 and 30, as OpenOSC), `WARNCOLOR` (`0` Red, the default, then Orange, Yellow, Pink, Violet, Blue, Green, White (unchanged): the reading's colour while it warns), `DBM` (ours: `0` Off, the default, `1` 50, `2` 600, the reference in ohms of the dBm readout in AC V and AC mV), `DIODEBEEP` (ours: Off, the default, On; the diode test's beeps, OpenOSC's diode tones, which have no row there), the 4-20 mA loop's (OpenOSC 0.23.30, Settings > Meter > 4-20mA loop): `LOOPPRESET` (`0` Custom, then OpenOSC's eleven: `0..100%`, `0..60 Hz`, ... `0..500 kW`; a preset sets the two ends, the unit and the resolution), `LOOPLOW` and `LOOPHIGH` (the values at 4 mA, or 0 mA with a 0-20 mA input, and at 20 mA, in tenths, -1000000 to 1000000, replied bare; rounded to whole units with `LOOPRES` 1), `LOOPUNIT` (`0` Auto: `%` on 0..100, else none; then `%`, `°F`, `°C`, `psi`, `bar`, `Pa`, `kPa`, `"WC`, `CFM`, `GPM`, `ppm`, `%RH`, `Hz`, `A`, `kW`), `LOOPRES` (`0` 0.1, `1` whole units), `LOOPINPUT` (`0` 4-20 mA, `1` 0-20 mA), `LOOPXFER` (`0` Linear, `1` Square root), `LOOPNAMUR` (Off, On: NAMUR NE43's FAULT LO and FAULT HI), `LOOPDIGITS` (`0` mA, `1` Scaled: the value in the big digits), `LOOPRESET` (an action: every loop row back to its default), the current clamp's (ours, OpenOSC has none; Settings > Meter > Current clamp): `CLAMP` (Off, On; off at power-on: DC and AC mV and V in amperes on the screen and in the meter log, never in a reply, and no function is selected), `CLAMPPRESET` (`0` Custom, `1` 1mV/A, `2` 10mV/A, `3` 100mV/A), `CLAMPFACTOR` (hundredths of a mV per A, 10 to 1000000, replied bare; default 1000), the limit alarm's (ours too; Settings > Meter > Limit alarm): `ALARM` (`0` Off, `1` Above, `2` Below, `3` Outside), `ALARMUNIT` (`V`, `mV`, `A`, `mA`, `Ohm`, `kOhm`, `MOhm`, `nF`, `uF`, `Hz`, `kHz`, `Loop`: what the limits are in, and so the readings it watches), `ALARMHIGH` and `ALARMLOW` (thousandths of that unit, -99999999 to 99999999, replied bare); set the unit and the limits before switching it on. A warning is no proof that a circuit is dead |

Errors, as OpenOSC's: an unknown row `-224`, an index off the list or a fraction `-222`, a greyed row or a write while Auto
Setup or Self calibration runs `-221`, the scope's menus off the scope screen and the meter's off the meter screen `-113`. A
query that fails replies `NAN` (zoyi_gui hides such a row). Was `:DISPlay:GRID`, `:CURSor:DISPlay`, `:MEASure:SPAN` until
2026-12-03.

## Settings paths

`SYST:SET "path",value`, `SYST:SET? "path"`, `SYST:SET:KEYS? "path"[,start]` (OpenOSC #333; `src/power_scpi.c`): the Settings rows
by OpenOSC's `settings.json` paths, values as JSON (numbers bare, names quoted). `KEYS?` replies `total,count,item,...`: for `""`
every path, for a group (`"power"`) the paths under it, for a path its offered values (`0,0` for brightness's range).

| Path | Values here |
|---|---|
| `display.brightness` | 10-100 %: our ten levels, the nearest one taken (65 is level 7, read back as 70) |
| `display.backlight_timeout_s` | 0, 30, 60, 300, 600, 1800 (System > Dim after; OpenOSC has 120 as well since 0f89b14b) |
| `display.backlight_idle_percent` | 6 (fixed) |
| `display.swap_channels` | `false` (no swap here; zoyi_gui polls it) |
| `scope.keys.keep_offset` | `true` (Auto Setup never moves a channel's position: OpenOSC's "Keep 0 V") |
| `generator.reference_output` | `true` (the probe-compensation terminal is always on, apart from the generator) |
| `power_off_minutes` | 0, 10, 30, 60 (System > Auto off; OpenOSC offers 15, not 10) |
| `power.wake` | `"off"`, `"dmm"`, `"scope"`, `"both"` (System > Wake on) |
| `hold_ms` | 1000 (the power key's hold, fixed) |
| `generator.startup_output` | `"off"` (the output is always off at power-up) |
| `scope.appearance.scheme` | `"current"`, `"high_contrast"` (System > Colors; OpenOSC's daylight and amber `-224`) |
| `scope.decoder.view` | `"annotations"` (the strip), `"table"` (Decode > View; OpenOSC's split `-224`) |

Errors, as OpenOSC's: an unknown path or a name not offered `-224`, a number not offered `-222`, a value of the wrong kind
(a quoted number, a bare name) or a path without quotes `-104`; a failed query replies `NAN`. `SYST:POW:WAKE` became
`SYST:SET "power.wake"` and `:SYSTem:DISPlay:BRIGhtness` `SYST:SET "display.brightness"` on 2026-12-03.

## Generator

`src/gen_scpi.c`, OpenOSC's `SOURce` and `OUTPut` (its `generator.cpp`; Owon's `:FUNCtion:*` and `:CHANnel` are gone since
2026-11-30). Out of range: `-222`. Replies `%e` with six digits.

| Command | Reply / effect |
|---|---|
| `SOUR:FUNC SIN\|SQU\|RAMP\|PULS\|TRI\|ARB\|TIM`, `?` | The shape; it leaves the output as it is (stock's `:FUNCtion` turned it on). `PULS` is ours, and `TIM` (2026-12-24), the pulse of `SOUR:TIM:HIGH` and `LOW`; `TRI` (2026-12-14) is a triangle whatever `SOUR:RAMP:SYMM` says; `ARB` plays the host's table (`SOUR:ARB:DATA`) once one is loaded, else the library shape `SOUR:ARB:WAVE` picks; OpenOSC's `HALF`, `POS` are `-241` |
| `SOUR:ARB:DATA #<n><len><data>`, `?` | OpenOSC's arbitrary waveform ([below](#arbitrary-waveform)): 2-1024 points, each a little-endian int16 code 0-4095, over USB only. Taking it selects it for `ARB` (`SOUR:ARB:WAVE?` `USER`). `?` replies the table as a block, `#10` while none |
| `SOUR:ARB:SRAT <S/s>`, `?` | OpenOSC's: the table's sample rate, a whole number 1-20,000,000 (`-222` otherwise); 1,024,000 at power-up |
| `SOUR:ARB:POIN?` | OpenOSC's: the table's points, `0` while none |
| `SOUR:ARB:SOUR?` | OpenOSC's: where the table came from, `NONE` or `REM` (OpenOSC's `FILE`, a table from its drive, isn't built) |
| `SOUR:ARB:WAVE <name>\|USER`, `?` | Ours (OpenOSC has no library): the library shape `ARB` plays, `STAIRUP`, `STAIRDN`, `STAIRUD`, `EXPRISE`, `EXPFALL`, `LOG`, `SINC`, `GAUSS`, `LORENTZ`, `HSINE`, `AMPALT`, `ATTALT`, `BESSELJ`, `BESSELY` (stock's list; up to 25 MHz); kept in the settings (2026-12-04). `USER` plays the host's table again (`-221` while none); a library name leaves the table loaded |
| `SOUR:FREQ <Hz>`, `?` | Up to 25 MHz for every shape (stock: sine 10, square and pulse 5). `MHz` is mega here (SCPI's `MHZ`). While `ARB` plays the host's table, as OpenOSC: it sets `SOUR:ARB:SRAT` to round(f x points) (`-222` past its range) and `?` replies rate / points; the shapes' own frequency stays. While `TIM` is the shape `?` replies 1 / (high + low), and setting it is `-221` |
| `SOUR:VOLT <Vpp>`, `?` | Amplitude at the load (`2`, `500mV`; `OUTP:LOAD`), from the unit's calibration record |
| `SOUR:VOLT:OFFS <V>`, `?` | Ours: the offset, at the load |
| `SOUR:PULS:DCYC <%>`, `?` | The pulse's high time, 1-99 % (OpenOSC's duty, on its square) |
| `SOUR:TIM:HIGH <time>`, `SOUR:TIM:LOW <time>`, `?` | Ours: the timed pulse's high and low time in seconds (`1`, `29s`, `1ms`, `12.5us`), 1 us to 9999.999 s, else `-222`; kept to seven digits, played in steps of 8 ns. While it plays, a new time counts from the next edge; a shorter one in place of more than 1 s brings that edge at once |
| `SOUR:RAMP:SYMM <%>`, `?` | Ours: the ramp's rising part, 0-100 % (100 a rising sawtooth, 50 a triangle) |
| `SOUR:UART <baud>,"<text>"` | Ours: 8N1 frames of the text (1-64 bytes) plus 12 idle bits, a test source for serial decode |
| `OUTP 0\|1\|ON\|OFF`, `?` | The output; `?` `1`/`0` |
| `OUTP:STAR OFF`, `?` | The output at power-up: always off here (`REST` `-241`) |
| `OUTP:LOAD 50\|INF`, `?` | Ours (the usual SCPI form; OpenOSC has none): the load amplitude and offset are at, High-Z (`INF`) or 50 Ω. Gen Out is a 50 Ω source: at 50 Ω the open-circuit output is twice the figures and the limits halve (2.5 Vpp, +-1.25 V); the figures stay as set, cut to the new limits. Other numbers `-222`; a fallback record `-241`; kept in the settings (2026-12-04) |

### Arbitrary waveform

OpenOSC's AWG (its `docs/AWG.md`, `src/scpi/arbitrary.cpp`), so Fyfar's OpenOSC Panel's Arbitrary workspace works
(2026-12-11; `src/genuser.c`, the block reader in `src/scpi_chan.c`; `tests/test_genuser.c`, `test_gen_user.c`,
`test_gen_scpi.c`, `test_scpi_chan.c`). The panel sends, in one write: `*CLS`, `OUTP OFF`, `SOUR:ARB:SRAT <n>`,
`SOUR:ARB:DATA #<n><len><bytes>`, `SOUR:FUNC ARBitrary`, `SYST:ERR?`.

- *Limits (HDS25S).* 2-1024 points (OpenOSC's ZT703S; its ZT706S 20-255), codes 0-4095, 1 S/s to 20 MS/s. The DDS
  table has 8192 entries, so 1024 points hold 8 each; at 20 MS/s a point lasts 6.25 of the DAC's 125 MHz clocks and two
  points repeat at 10 MHz. The panel's model for the HDS25S should carry `minPts 2, maxPts 1024,
  maxRate 20e6`.
- *Levels.* Code 0 is the low level (offset - amplitude/2), 4095 the high one: `SOUR:VOLT` and `SOUR:VOLT:OFFS` scale
  the table as they do the other shapes, at the load (`OUTP:LOAD`). The table isn't stretched to its own range.
- *Playing.* Each point is held for its share of the table (step and hold, as OpenOSC's DAC), so a staircase stays
  square and the DDS repeats the table at rate / points, to its 48-bit step.
- *Errors* (OpenOSC's): `-223` an odd length or a count outside 2-1024; `-222` a code above 4095 (or negative) or a rate
  out of range; `-161` a block marked `#0`, a malformed length, a byte between the block and its line end, or 3 s
  without a byte mid-block; `-168` a block sent to another command, or `SOUR:ARB:DATA` over USART0; `-108` a block to
  the query; `-104` another argument beside it; `-200` while the other USB link is mid-block; `-221` `SOUR:ARB:WAVE
  USER` with no table. Any failure keeps the old table (a new one is staged whole, then swapped). Commands before the
  block on its line (`OUTP OFF;:SOUR:ARB:DATA #...`) run first; the line ends with LF after the block (CRs skipped).
- *Kept.* The table and rate live in RAM until power-off and are never saved; a stored `ARB` starts with its library
  shape, and the output starts off as always. Another shape and back plays the table again.
- *USB only.* Both USB links (vendor and CDC) take the block as it streams; it never passes the 256-byte line buffer.
  USART0 reads lines, so over BLE the block is refused: a short one gives `-168`, a longer one `-363` (dropped line)
  and its pieces `-113`. Every other AWG command (`SRAT`, `POIN?`, `SOUR?`, `DATA?`, `FUNC ARB`) works over BLE.

## OpenOSC's desktop commands

`src/zoyi_scpi.c`, `src/wav_calc.c` (`tests/test_zoyi_scpi.c`): what [zoyi_gui](https://github.com/fletto2/zoyi_gui) (MIT) sends to a
ZOYI ZT703S/ZT706S running OpenOSC, in OpenOSC's names and replies (behaviour from its `docs/SCPI_DESKTOP.md` and SCPI wiki page;
code ours). zoyi_gui lists only ZOYI's own USB IDs (`0483:572A`) in its port menu: with this firmware use **... > Show
all serial ports**.

| zoyi_gui sends | Here |
|---|---|
| `*IDN?` | ours, never OpenOSC's (owner, 2026-12-11): `FreeHDS,HDS25S,<serial>,<version>` (the unit's model, [models.md](models.md); the firmware version, CHANGELOG.md: `X.Y.Z` from 0.15.0, `X.Y` before); the loader's ends in `loader V<version> slot <A\|B>`. zoyi_gui only shows it. Main images built on 2026-12-11 answered `OpenOSC,DS1052\|XDM1041,<serial>,0.23.7+FreeHDS.<version>` for a few hours; our tools no longer take that form |
| `*CLS`, `SYST:ERR?` | ours as before |
| `*ESE <n>`, `*ESE?`, `*ESR?`, `*STB?`, `*OPC`, `*WAI` | IEEE 488.2: `*ESR?` the events since the last read (1 `*OPC`, 4 query error, 8 device error, 16 execution error, 32 command error; each queued error sets its class's bit), `*STB?` 4 while the error queue holds one, 32 when an event `*ESE` enables is set; `*CLS` clears both. Every command has finished when the next runs, so `*OPC` sets bit 1 at once |
| `SYST:CAP?` | `MODEL=HDS25S,FW=<version>,OPENOSC=0.23.7,CHAN=2,REC=8000,INTL=AUTO,PAR=0,UPL=0,INST=0,DATA=WAVE;ENV;VIEW;MEAS;DEC;CONT;MENU;FILES;CLOCK;VWARN;RSSI;REF;PROF,CAL=ZERO` (OpenOSC's fields, `DATA=` with `;SEGM` too where there are segments, `REC=` the longest record: 65536 under our gateware; `OPENOSC=` ours: the OpenOSC release whose commands we answer, `OPENOSC_LEVEL` in `src/scpi.h`, which the owner's panel fork gates features on in place of our version, so raising it is the owner's call ([panel.md](panel.md)); `VIEW`, `FILES`, `CLOCK`, `VWARN`, `RSSI` and `REF` our tokens for `WAV:VIEW?`, `MMEM:CAT?`/`MMEM:DATA?`, the [clock](#clock), the meter's voltage warning rows (`SYST:DMM:CONT? WARNING|WARNDC|WARNAC`), `SYST:WIRE:RSSI?` and the [reference waveforms](#reference-waveforms), the last two of which OpenOSC's panel reads by level; `GEN` and `DMM` left out, neither value fits; zoyi_gui shows its Menus panel for `CONT` and its calibration wizard for `CAL`) |
| `SYST:WIRE:RSSI?` | OpenOSC's `wifi,ble,apClients` in dBm: `NAN,<ble>,0`, no Wi-Fi. The BLE level is the bridge's: it appends it to the line (`SYST:WIRE:RSSI? -67`, the form this query takes a level in, -127 to 0; any other parameter gives `NAN` and `-108`), so over USB, with an older bridge or inside a `;` line it reads `NAN,NAN,0` ([bridge-ota.md](bridge-ota.md#signal-level-built-2026-12-06)) |
| `SYST:WIRE:BUZZ <Hz>,<ms>[,...]`, `?`, `SYST:WIRE:BUZZ:STOP` | OpenOSC's Wireless Module buzzer: none here (the beeper has one pitch), so `?` reads `0,0` (available, playing) as OpenOSC without a module. A melody is checked as OpenOSC checks it (up to 16 pairs, Hz `0` or 100-8000, ms 10-5000; `-109` empty, `-104` malformed, `-222` out of range), then refused `-221`; `:STOP` `-221` |
| `SYST:MODE?`, `SYST:MODE SCOP\|DMM\|GEN` | the screen (scope, meter, generator); `-221` when the switch is refused |
| `SYST:PROF?` | OpenOSC's command profile (OpenOSC 1a82c269): `XDM1041` on the meter screen, else `DS1052`. OpenOSC reads it apart from `*IDN?`, which can name its board; ours never names a profile, so this is the way to ask. Here it follows the screen, as OpenOSC's follows the measurement (no parallel mode); the meter's commands answer on the meter screen only ([Meter](#meter)). A parameter or a set form: `-108` (a query then replies `NAN`) |
| `SYST:POW:TIM`, `SYST:DISP:TIM`, `SYST:DISP:DIM` | the menu's Auto off in minutes (`0`, `10`, `30`, `60`), Dim after in seconds (`0`, `30`, `60`, `300`, `600`, `1800`; keys only restart it), and the dimmed level in percent (`6`, fixed); another value `-222` |
| `SYST:SET`, `SYST:SET?`, `SYST:SET:KEYS?` | the Settings rows by their `settings.json` paths: [Settings paths](#settings-paths) |
| `DISP:CONT`, `CHAN<n>:CONT`, `ACQ:CONT`, `MEAS:CONT`, `SYST:DMM:CONT` (`?`, `:OPT?`), `ANAL:ACT` | menu rows and Analyze actions: [Menu rows](#menu-rows) |
| `SYST:CAL:ZERO`, `:ABOR`, `:STAT?` | Self calibration's zero step: [Self calibration](#self-calibration) |
| `SOUR:LEV:PROF\|LOW\|HIGH\|PATH`, `SOUR:SQU:DRIV`, `SOUR:FUNC:MODE` | the ZT703S DAC's level and drive nodes and its sweep and burst program (`SOUR:FUNC:MODE?` answers `CONT`, `LIN`, `LOG` or `BURS` there; OpenOSC 3092742f): not this model's, so `-241` and, asked, `NAN` (as OpenOSC on its other model; zoyi_gui asks at connect). The generator here has no sweep or burst, so `SOUR:FREQ?` never answers a sweep's frequency (OpenOSC's other change in that commit) |
| `MEAS:FCNT?`, `CHAN<n>:FCNT?`, `MEAS:FCNT:QUAL?` | the hardware counter alone (no screen fallback) of the trigger source or of channel n, in Hz; the quality as `CLEAN\|FILTERED\|UNVERIFIED\|UNCERTAIN,<agreeing reads>` (all reads agreed, a majority did, one read, no majority or the screen's period disagrees); no count: `NAN` and `-230` Since 2026-12-01 the gate counter answers first (any timebase, `CLEAN,1`); the period counter only when it has no count (below about 4 Hz). |
| `SYST:PAR?`, `SYST:REM?`, `SYST:VERS?` | `0`, `0`, `1999.0`; `ON` for the first two is refused (`-221`) |
| `RUN`, `STOP`, `SING`, `AUT` | mapped: run state, sweep Single (starts it), the AUTO key. Under our gateware a `STOP` during a capture that writes over the record shown (64K one channel, 32K two) lets it finish and stops then, its record the stopped one; meanwhile `TRIG:STAT?` reads `WAIT`, and a second `STOP` stops at once, with no record if none was complete. It waits also for a capture still waiting for its trigger (Normal, Single), which the second `STOP` ends, and for one triggered after its own time |
| `TFOR`, `TRIG:FORC` | Force trigger: one frame now without a trigger (FPGA reg `30`); a waiting Single capture completes and stops. Refused `-221` while stopped |
| `TRIG:STAT?` | `STOP`, `AUTO`, `TD` (triggered), `WAIT` |
| `TRIG:SWE`, `TRIG:EDGE:SOUR\|SLOP\|LEV`, `TRIG:POS` | `AUTO\|NORM\|SING`, `CHAN1\|CHAN2\|WGEN` (the generator's cycle, Keysight's word: `-241` without it, `-221` with a type other than `EDGE` and `NTH` or with `TRIG:OUTP GEN`), `POS\|NEG\|EITHer` (reply `POS`, `NEG`, `EITH`), volts at the tip, percent (50 - h/3). Either edge is ours in Keysight's word (OpenOSC has none): our gateware's `EDGE` and `RUNT` types only, `-241` under stock's, `-221` with another type, whose choice makes it `POS`. A sweep sent while stopped leaves the stored record and acts at `RUN`, as OpenOSC's does (until 2026-12-20 it started the scope); running it acts at once. `SING` arms at any time |
| `TRIG:MODE EDGE\|PULSe\|RUNT\|SLOPe\|WINDow\|TIMeout\|NEDGe\|UART\|I2C`, `?` | the trigger type, reply `EDGE`, `PULS`, `RUNT`, `SLOP`, `WIND`, `TIM`, `NEDG`, `UART`, `I2C`. The last two are the [UART trigger](#uart-trigger) and the [I2C trigger](#i2c-trigger): `-241` with an FPGA image without it. OpenOSC's four; window, timeout and Nth edge (after Rigol's naming, OpenOSC has none: [unverified](#scope)), UART and I2C are ours. All but `EDGE` need our gateware (under stock `-241`, as is `VID` always); any other word `-224`. `RUNT` is taken whatever `TRIG:WHEN` holds: our runt has no width condition and ignores it (only `TRIG:WHEN` other than `ANY` while `RUNT` is set is `-221`, below) |
| `TRIG:POL POS\|NEG\|EITHer`, `?` | OpenOSC's polarity of the qualified types: the same setting as `TRIG:EDGE:SLOP`, `EITHer` with `RUNT` only (a pulse's or runt's polarity, the window's enter or exit, the slope's way, the level a timeout waits in) |
| `TRIG:WHEN GREater\|LESS\|INSide\|OUTSide\|ANY`, `?` | OpenOSC's time condition of a pulse width or slope, strict: longer than the lower time, shorter than the upper, between, outside, any; reply `GRE`, `LESS`, `INS`, `OUTS`, `ANY`. Our gateware only (`-241` under stock). Inside and Outside take the limits in either order, as OpenOSC. With `RUNT` set, any but `ANY` is `-221`: the runt has no width condition (provisional, 2026-12-19: chosen for the owner, to confirm), and the setting is ignored for it |
| `TRIG:TIME:LOW\|UPP <time>`, `?` | OpenOSC's lower and upper times, 1 ns to 1 s (else `-222`), default 1 us and 10 us, taken in the trigger's samples (8 ns, interleaved 4); reply in seconds, 10 significant digits (every ns up to 1 s). The lower is also the timeout's time and the Nth edge's idle time. In Auto the scope's own trigger waits that time more (and the holdoff), so a real one can come first. Our gateware only |
| `TRIG:LEV:LOW\|HIGH <V>`, `?` | OpenOSC's band of runt, window and slope: its lower and upper end, volts at the tip; the first of the two levels is `TRIG:EDGE:LEV`'s, the other the second level. A low above the high end or a high below the low end `-222`, judged in whole counts as the level is kept (OpenOSC compares the rounded codes). Setting needs our gateware (`-241` under stock); the queries answer either way |
| `TRIG:EDGE:NREJ ON\|OFF`, `?` | Trigger > Noise reject, reply `1\|0`: the signal has to move 24 counts (about a division) against the edge before the next one counts, not 12, so noise on a slow edge doesn't trigger. Of every trigger type (as Keysight's `:TRIGger:NREJect`; OpenOSC's is its edge's alone); near the ADC's ends the band is narrower ([gateware-firmware.md](gateware-firmware.md#noise-reject)). Our gateware only: `ON` is `-241` under stock's |
| `TIM:SCAL`, `TIM:OFFS` | the nearest of our 29 steps (5 ns-10 s), or with `TIM:VERN ON` (our gateware) the value itself to three digits and whole ns; seconds = columns x s/div / 25 (25 columns a division). Stopped, under our gateware `TIM:SCAL` zooms the stored record, the record `WAV:` reads unchanged; one it can't be drawn at, and a `TIM:OFFS` off the record but in a run's reach, wait for `RUN` or `SING` ([gateware-firmware.md](gateware-firmware.md#stopped-zoom-and-move)); under stock's it applies at `RUN` |
| `CHAN<n>:DISP\|SCAL\|OFFS\|PROB\|COUP` | on `1\|0`; V/div at the tip (the nearest step, or with `CHAN<n>:VERN ON` (our gateware) the value itself to three digits, within 10 mV to 10 V at the input); volts of the trace's rise (position / 25 x V/div; stopped, it moves the stored trace under our gateware, `-221` under stock's); 1, 10, 100, 1000; `DC\|AC\|GND` (OpenOSC has DC and AC; GND is the front end's third code) |
| `CHAN<n>:BWL ON\|OFF`, `?` | The bandwidth limit, about 20 MHz (FPGA reg `2E`); replies `1\|0`. OpenOSC accepts only OFF |
| `ACQ:SRAT?`, `ACQ:MDEP <n>`, `?`, `ACQ:ROLL ON\|OFF\|FORCe` | the record's rate; its length a channel (8000 or 4000 under stock's gateware, which takes `MDEP` only at its length; under ours the whole record memory by default (in high resolution 8000 values, for less noise), at the rate that fills it ([gateware-firmware.md](gateware-firmware.md) "Record length"): 65536 in a Single with one channel, 32768 with two, in peak half as many pairs, running half of it; in high resolution and averaging always 8000. `?` answers the length of the record a read gets, `WAV:PRE?`'s points: stopped the shown record's, else the next capture's. An `n` from a running record's length up is the whole memory again; a shorter one takes the shortest of 4000, 8000 and 16384 holding it, at the timebase's own rate, until the scope is off; more than a Single holds is `-222`. The length `?` just gave, sent back, neither shortens later records nor restarts a capture; so while a stopped record of `n` values is shown and later ones would be longer, `ACQ:MDEP n` does nothing, without an error: send `RUN` first to set that length); roll as OpenOSC's auto roll: `ON` rolls from 100 ms/div (the menu's Auto), `OFF` never (Normal), `FORCe` (ours) the menu's Roll from 20 ms/div, which reads `1` |
| `ACQ:STAT?`, `ACQ:SETT?` | OpenOSC's grouped reads: single queries' replies in one line, `\|` between them, a field without a value `NAN` with no error queued. `STAT`: `TRIG:STAT?`, `TRIG:SWE?`, `ACQ:SRAT?`, `ACQ:INT:STAT?`, `ACQ:PROG?`, `CHAN1:FCNT?`, `CHAN2:FCNT?`, `MEAS:FCNT:QUAL?`, `SYST:REM?`. `SETT`: `TIM:SCAL?`, `TIM:OFFS?`, `TRIG:EDGE:SOUR?`, `:SLOP?`, `:LEV?`, `:NREJ?`, `TRIG:POS?`, `ACQ:MDEP?`, `ACQ:ROLL?`, `ACQ:INT?`; `DISP?`, `COUP?`, `PROB?`, `SCAL?`, `OFFS?` of `CHAN1`, then of `CHAN2`; `TRIG:MODE?`, `TRIG:WHEN?`, `TRIG:TIME:LOW?`, `:UPP?`, `TRIG:LEV:LOW?`, `:HIGH?`. `ACQ:PROG?` is always `NAN` |
| `ACQ:INT?`, `ACQ:INT AUTO` | OpenOSC's interleave choice: always `AUTO` (as `INTL=AUTO` in `SYST:CAP?`), CH1 alone interleaves by the timebase. `ON`, `OFF`: `-224` |
| `ACQ:INT:STAT?` | OpenOSC's `<active>,<blockers>`: `1,0` at 250 MS/s, else `0,` and the sum of why not, in its bits: 4 the timebase, 8 CH2 is on, 16 rolling. Of the settings, so stopped it says what `RUN` would take. With CH2 on, 4 is given only while rolling: `0,8` doesn't say that CH1 alone would interleave |
| `ACQ:PROG?` | OpenOSC's capture progress: not answered, `NAN` and `-113` ([panel.md](panel.md)) |
| `WAV:SOUR\|MODE\|FORM\|STAR\|STOP\|POIN\|POIN:MODE` | the session, as OpenOSC: `RAW` and `BYTE` only; windows 1 to the longest record (8000; 65536 under our gateware), a `STOP` past the record read cut to its end; `POIN` 0 or 100 to it. A window past 8000 values goes out in pieces, read behind each other under the lease (a first piece that can't be read answers `NAN` and `-230`; a later one, or one whose record is gone meanwhile, goes out as 128s with `-230` queued, the block's length standing) |
| `WAV:POIN:MODE STR\|PEAK\|MEAN`, `?` | How `DATA?` and `FRAM?` reduce the window to `POIN` points (`POIN 0`: every sample, in any mode): `STR` every stride-th sample (preamble type 0), `PEAK` each bucket's min and max bytes (type 1), `MEAN` (OpenOSC 0.23.28) those and the bucket's mean as a signed 16-bit little-endian value, (byte - 128) x 256 averaged, truncated toward zero (type 2, 4 bytes a bucket). Unlike OpenOSC, a stride too short for the mode sends the next one down, and the preamble says which: `PEAK` needs 2 samples a bucket, `MEAN` 4 (its bytes are written over the record in place), so `MEAN` comes with `POIN` up to a quarter of the window (a whole record of 8000: `POIN 2000`) |
| `WAV:SNAP`, `WAV:SEQ?` | `SEQ?` the number of the record the reads get ([One record](#one-record)): it takes the newest record if none is held, so it moves only after `SNAP` (which lets the record go), a repeated `PRE?` or a setting, and only while the scope runs; stopped, a new Stop or finished Single is the next number. `NAN` and `-221` off the scope screen |
| `WAV:PRE?`, `WAV:DATA?` | ten-field preamble (the whole record with `POIN 0`, else the window); one channel as `#<d><n>` + bytes + LF. Both of the held record; `PRE?` again on a channel it already described takes a newer one |
| `WAV:FRAM?`, `WAV:ENV? [n]` | one `#9` block: `seq,channels`, a `CHANn,0,type,points,1,xinc,xorig,0,yinc,yorg,128` line each, then the bytes (type 1: min, max pairs; type 2: min, max, mean, see `POIN:MODE`; `ENV?` always type 1). Each takes a newer record (running) and holds it; the second channel is read behind the first (one record buffer), from the same record or, if that is gone, sent as 128s with `-230` queued ([One record](#one-record)). `ENV?` 100-4000 buckets |
| `WAV:VIEW? [n]` | A live view that lets the held record go and leaves the acquisition running: the screen readout's 300 columns in `WAV:FRAM?`'s block, for each displayed channel (type 1, (min, max) pairs, in volts by `yinc`, at the V/div and position on screen, for a stopped record of ours at those it was taken at; `seq` one more than the last while running). As OpenOSC's: `WAV:STAR..STOP` in at most `n` buckets (100-1024, else `-222`; 320 without), on the samples' own axis (`xinc` the sample interval x the bucket's samples), each bucket the extremes of the columns its samples fall in, so no finer than a column. The columns are the trace as drawn: at a sample a column or less that is the sin(x)/x curve (`DISP:CONT INTERPOLATION`, our gateware's), while `WAV:DATA?`, `FRAM?`, `ENV?` and `WAV:MEAS?` stay the samples. A window that reaches past the screen's 12 divisions, or a rolling trace, gets the 300 columns themselves, whatever `n`: that reply's time axis is the record's from 100 ns/div (the window's column map), faster the trigger at column 150 - h; under our gateware the trigger's own column, 148 - h, at every timebase. On the HDS25S's loopback the edge sits within 0.6 columns of t = 0 (an HDS242S: 1.2-1.3 early at 50 ns/div, open: [internals.md](internals.md#horizontal-position)) and the levels within 7 mV of the record's (`tools/viewcheck.py`, 2026-12-03). About 2-3 ms; it waits for the FPGA's next drawn trace. `NAN` and `-230` when the readout isn't ready |
| `WAV:MEAS? [SCR\|REC]` | 17 fields (15 readouts, clip, `EDGE\|NONE`) from the held record's window, however long, by a plain algorithm of ours (mid-level crossings with hysteresis, top and bottom the most common values of the upper and lower half, an extreme where none stands out); counter and reserved fields `NAN` |
| `SYST:STAL?`, `BOOT?`, `PERF?`, `MEM?`, `CLOC:MODE?`, `WAV:SPEC?`, `WAV:SPEC:DIST?` (OpenOSC 0.24.3's THD+N and SINAD), `BODE:STAT?` | unsupported on purpose: `NAN` and `-113`, so the app hides what depends on them |
| `DISP:DATA?` (Ctrl+P), `DISP:DATA? PNG` | the composed screen (grid and traces in, read back from the FPGA): bare, a 4-bit BMP of 38,518 bytes in a `#538518` block, top-down rows (negative height), as the app decodes it with `QImage::fromData(data, "BMP")`; with `PNG`, our PNG of 2-10 KB, raw (no block header, no newline: it ends at its IEND chunk), which our tools and BLE use. `-200` while a save or another read-back runs |
| `CONF:*`, `FUNC?`, `FUNC2`, `AUTO`, `RANG`, `MEAS?`, `READ?`, `SYST:DMM:*`, `SOUR:*`, `OUTP*` | the meter and generator: [Meter](#meter), [Generator](#generator) (the meter's table is registered first, as OpenOSC's DMM profile: `AUTO` is the meter's, `AUT` the autoscale) |

Samples: our record is signed counts, 25 to a division; the app takes 80/3 codes a division from `yinc` (V/div = `yinc` x 80/3), so
each count goes out as `round(count x 16/15) + 128`, `yinc` = V/div x 3/80 (of a fine V/div its range's, the next coarser step, which
the samples count in: `yinc` differs from `CHAN<n>:SCAL?` x 3/80 then), `yorg` = position x 16/15, `yref` 128: a byte is
`(byte - yorg - yref) x yinc` volts, within half a code. The time axis is `xinc` = 1/rate, `xorig` = -(record sample of the trigger) x
`xinc` with the trigger's sample as measured on the scope at every timebase and position (within 1.5 samples;
[internals.md](internals.md#timebases)). At 5-100 ns/div the first ~190 samples can predate the capture.
Every new record costs a restart of the acquisition ([internals.md](internals.md#deep-read-and-decode-alignment)), which
blanks the trace on screen for a moment: a client streaming records (20 a second) left the screen blank. Live views read
`WAV:VIEW?` instead.

Under our gateware the trigger falls up to 2 samples apart from record to record (its place in the record counts in 1/256
sample), where OpenOSC's and stock's stays. A live panel cuts its window by the trigger sample it was last told, and reads
everything again when that moves. So `WAV:PRE?` tells the trigger's sample, and while a newer record's lies within 3 samples of
it, `WAV:FRAM?`, and `WAV:DATA?` of the same held record, count `WAV:STAR` from there: the window moves with the trigger by those
samples, if it still fits the record. `xorig` is always that of the samples sent. `WAV:VIEW?` gives its origin by the same sample:
it has only the columns, drawn around the trigger. Sample numbers of two records were never the same moment; within one held record `STAR`
counts from the record's first sample again after `WAV:PRE?`.

### One record

As OpenOSC's lease (its `scpi/engine.cpp` `frame()`, `scpi/waveform.cpp`; since 2026-12-11): the first of `WAV:PRE?`,
`DATA?`, `SEQ?`, `MEAS?` takes the newest record, and every read after it, of either channel, is of that record until
it is let go: by `WAV:SNAP`; by `WAV:PRE?` asked again of a channel it already described; by `WAV:FRAM?`, `ENV?` (which
take a newer one) or `VIEW?`; by any set command but the `WAV:` session's and the common ones (`*CLS`, `*ESE`, ...), let
go before the setting acts; by a key; and after 2 s without a read (OpenOSC: 10 s), 10 s while a block is still going out. `STOP` and the Run/Stop key keep
the held record as the stopped one. A key while a reply's second channel or later pieces are still to be read lets the record go once they are (at most 2 s
after the last piece, if the host stalls), and acts at once: a menu, V/div, position or trigger setting leaves the reply one record's. What restarts the
capture (timebase, trigger point, sweep, acquire mode, record length, Force, Run), shows another segment, turns CH2 off or leaves the scope screen ends the
record there and then: what is still to come of the reply is 128s, with one `-230` queued, never another record's samples. So `WAV:SOUR CHAN1;WAV:PRE?`,
`WAV:DATA?`, `WAV:SOUR CHAN2;WAV:PRE?`, `WAV:DATA?` read both channels of one acquisition under one `WAV:SEQ?`.

While the scope runs, a held record keeps the acquisition paused (as OpenOSC's lease holds its capture): the trace on
screen stands still, the run state and `TRIG:STAT?` stay as they were (`scope_pause`, `src/scope.c`). A new record must
have begun after the acquisition's last restart (any full setup: a setting, Run, the end of a hold): the read waits for
its length and an eighth plus 5 ms from the restart (none while rolling), at most 1 s, as OpenOSC; further off it answers
`NAN` and `-230` at once, and a client asks again. Under our gateware a capture of more than half its memory (64K one
channel, 32K two, Hi-res 32K and 16K) writes over the record shown, so the read waits for the capture under way before
it pauses, within the same 1 s from the read (the screen keeps running meanwhile; after its trigger, the post-trigger
time left); one due later, or armed past its time (Normal with no trigger), answers `NAN` and `-230` at once, nothing
paused. A pause that finds no record at all (none
since the last capture over it, or since boot) lets the acquisition run on and answers `NAN` and `-230`: a lease is never
held without a record (review of 87afb7f9: one was, and kept the scope paused while a host polled). A key pressed during
a wait ends it, with `NAN` and `-230`. `WAV:SEQ?` counts the records taken while running (not every capture:
the FPGA reports none), so a host sees consecutive numbers; stopped, the record is one until the next Stop or finished
Single. No record is held while Auto Setup or Self calibration runs (`NAN`, `-221`): they read records of their own.

What cannot work: records of 512K points (ours are 4000 to 8000, to 65536 under our gateware), roll (read as off), peak decimation only from the
record (8000 samples with Owon's gateware) in buckets of two or more samples, the counter and quality readouts,
the meter and generator pages, FFT and Bode. Two-channel frames work over BLE as over USB since 2026-12-03 (USART0 refills
a streamed reply with 56 bytes unsent, which fit in front of the second channel's whole record).

## Meter

`src/meter_scpi.c`, OpenOSC's DMM commands (its `meter.cpp`; the Owon `:DMM:*` forms are gone since 2026-11-30).
Those below without `SYST:DMM` are also taken as `DMM:<command>` (`DMM:CONF:VOLT:DC`, `DMM:FUNC?`, `DMM:AUTO`, `DMM:RANG 2`), OpenOSC's
prefix: the same command, with the same refusals (OpenOSC refuses it off the meter with `-113`). Only `FUNC2` has no such form
(`-113`): the OpenOSC Panel sends `DMM:FUNC2 FREQ` by itself, and here that takes the volts off the screen. Range
commands wait until the meter chip (U15) is idle (500 ms after the last byte). Changes are refused with `-221` off the meter
screen. Readings are SI (V, A, Ω, F, Hz); overload is `1E+9`; no
reading (none yet, the link stalled) is `NAN` with `-230`.

| Command | Reply / effect |
|---|---|
| `CONF:VOLT:DC\|AC`, `CONF:MVOL:DC\|AC`, `CONF:CURR:DC\|AC`, `CONF:MCUR:DC\|AC`, `CONF:RES`, `CONF:CONT`, `CONF:DIOD`, `CONF:CAP` (`CONF:TEMP`: `-113`, the thermocouple was removed 2026-12-01) | Switch function; current is entered too (an explicit request, owner 2026-11-29). No parameter (`-108`) |
| `CONF:LOOP` | The 4-20 mA loop (OpenOSC 0.23.30): mA DC with the loop's view, as F4's third step in mA; `CONF:MCUR:DC` goes back to mA DC's own view without a switch. The reading stays the current in amperes; the screen adds the span's percentage, the value in units and the tags `OPEN` (under 1 mA), `LOW`, `HIGH` and, with `LOOPNAMUR`, `FAULT LO` (1-3.6 mA) and `FAULT HI` (21 mA on) |
| `CONF:BATT` | The battery test (ours): DC V with Settings > Battery test's view of a battery; `CONF:VOLT:DC` goes back to DC V's own view without a switch. Readings and `FUNC?` stay DC V's. `-221` off the meter screen, `-108` with a parameter |
| `FUNC?` | `"VOLT"`, `"VOLT AC"`, `"CURR"`, `"CURR AC"`, `"RES"`, `"CONT"`, `"DIOD"`, `"CAP"` (mV and mA are the volts and current functions), `"LOOP"` in the loop |
| `FUNC2 FREQ\|NONE`, `?` | U15's frequency on AC volts (`05`): `FREQ` from AC volts only (`-221` elsewhere); `?` `"FREQ"` or `"NONe"` |
| `AUTO [ON\|OFF]`, `?` | `06`; OFF: `03` if in autorange (manual at the present range); `?` `1`/`0` from the newest frame. `-221` without ranges (diode, continuity, current, temperature) |
| `RANG <n>`, `?` | The function's n-th range, 1-based (volts: 1 is 200 mV, then 2 V ... 1000 V or 750 V AC; ohms 200 Ω ... 100 MΩ; capacitance): `06`, then `03` until the frames show it in manual; `-222` past the list. `?` from the newest frame |
| `RATE F` | Accepted (the one rate); anything else `-224` |
| `MEAS?` (`MEAS1?`, `FETC?`) | The reading shown: frozen by hold, offset by relative; what the meter measures, in SI: amperes in the loop, volts with a current clamp (`SYST:DMM:RES?`, `STAT?` and `FUNC?` too). `NAN` and `-230` while AC volts read frequency |
| `MEAS2?` | The frequency with `FUNC2 FREQ`, else `NON` |
| `READ?` | The next frame's reading (up to 2 s; `NAN` and `-230` if none); `-221` while held |
| `SYST:DMM:RES?` | `function,primary,health,secondary,secondary quantity,range,auto,hold,relative,sequence,time` as OpenOSC: function its index (0 DC V, 1 AC V, 2 Ω, 3 continuity, 4 diode, 5 capacitance, 6 DC A, 7 AC A, 8 DC mV, 9 AC mV, 10 DC mA, 11 AC mA, 12 temperature, 14 the 4-20 mA loop), health 0 ok, 1 no data, 6 overload, 7 stale; secondary the frequency (quantity 5) with `FUNC2 FREQ`; auto -1 before a frame; time in us since power-up |
| `SYST:DMM:RANG:LIST?` | `<count>,<full scale 1>,...` of the present function's ranges, SI; `0` without ranges. mV, mA and A have one each (`1,2.000000e-01`; A `1,1.000000e+01`), as OpenOSC lists each function's own; `RANG 2` and up still go from mV to volts |
| `SYST:DMM:PACK?` | The newest U15 frame (bytes 1-9) in hex |
| `SYST:DMM:HOLD 0\|1`, `?`; `SYST:DMM:REL 0\|1`, `?` | MCU-side; `?` `1`/`0`. Hold reads `1` while auto hold holds a reading. Relative needs a reading (`-221`) |
| `SYST:DMM:HOLD:MODE MAN\|AUTO`, `?` | Manual hold, or auto hold (user guide, Meter; holds a reading steady for a second). OpenOSC's `DEL` and `STAB` are not built: `-221` |
| `SYST:DMM:STAT?`, `SYST:DMM:STAT:RES` | `count,min,max,average,quantity,sequence` (quantity 1 V, 2 A, 3 Ω, 4 F, 5 Hz); `NAN` when empty |
| `SYST:DMM:TREN:SPAN 10\|60\|600\|3600`, `?` | Ours: the trend graph's span in seconds (the screen's Up/Down); kept over power-off; `-222` for other values |
| `SYST:DMM:TREN:DISP ON\|OFF`, `SYST:DMM:DEB ON\|OFF`, `?` | Ours: Settings > Meter's Trend graph and Debug line (`0`/`1`) |

Current is never selected unasked: only by `CONF:CURR`, `CONF:MCUR` or `CONF:LOOP`, F3 (A) or F4 from a current function (mA).

## Serial decode

OpenOSC's `DEC` names (its `decode.cpp`, `decode_settings.cpp`) for what we decode, UART, I2C, SPI, RS-232, RS-485, LIN, CAN, Modbus RTU, 1-Wire, MDIO, IR remote codes and WS2812 LEDs (`src/decode_scpi.c`). The
scope screen decodes the record every 0.5 s while a protocol is on (and at once on Run/Stop); `DEC:DATA?` and `DEC:RES?` give that
last decode. Behaviour on the screen: [user guide](user-guide.md#serial-decode). A value out of range `-222`; one of OpenOSC's
that we have not built `-241`.

| Command | Reply / effect |
|---|---|
| `DEC:PROT OFF\|UART\|I2C\|SPI\|RS232\|RS485\|LIN\|CAN\|CANFD\|MODBUS\|ONEWIRE\|MDIO\|IR\|WS2812`, `?` | The protocol; RS232 decodes as UART, inverted whatever `DEC:UART:POL` says, with the `DEC:UART:*` framing and baud (no `DEC:RS232:THR`: the threshold is found from the signal); RS485 as UART too, see `DEC:RS485:*`; LIN see `DEC:LIN:*`; CAN see `DEC:CAN:*` (`CANFD` selects it too and `?` answers `CAN`, as OpenOSC: one decoder for both); MODBUS is UART's framing and baud on RS-485's input and polarity (`DEC:RS485:*`), its bytes grouped into frames by 3.5 characters of silence (1750 µs above 19200 baud): `DEC:DATA:RAW?` text `A11` the address, `F03` the function, the data, `CK8776` the CRC-16 as sent (low byte first; `?` wrong), `!` after a framing error or a silence over 1.5 characters inside a frame; a frame without the silence before it is dropped, one cut by the record's end has no CRC item; ONEWIRE reads the `DEC:UART:SOUR` channel at standard speed by its timing (a reset low at least 480 µs, a slot low up to 15 µs a 1, up to 120 µs a 0; 15 µs need 4 samples, else `SLOW`): `RST` a reset (`-` no presence pulse), `C33` the ROM command, data bytes LSB first, `CK5A` the CRC of a ROM code after Read ROM or Match ROM (`?` wrong), `!` a slot too long or under 60 µs after the last; MDIO reads MDC on the `DEC:UART:SOUR` channel and MDIO on the other (one record, as I2C), clause 22 frames read just before MDC's rising edge, after at least one idle 1: `R0C.01` a read of PHY 0Ch's register 01h (`W` a write, `X` a clause 45 frame by position, `:op` after it), then the 16 data bits `7849` (`-` a read no PHY answered in the turnaround, `!` a bad op code or write turnaround); a frame cut by the record's end is its header with `!`; `SLOW` when an MDC half period is under 2 samples; IR reads an IR receiver module's output (low during a burst) on the `DEC:UART:SOUR` channel: NEC, RC-5 and RC-6 told apart by the first burst after an idle line, each frame a header `NEC`, `RPT` (NEC's repeat), `RC5` or `RC6` (`RC6M6` another mode; `T` after it the toggle bit), then `00.45` address.command (NEC's 16-bit address `1234.45`; a short NEC frame or an RC-6 mode past 0 its bytes in hex), `?` a failed NEC command check, `!` timing outside 25 % or a short frame; `SLOW` when a 560 µs burst is under 4 samples; WS2812 reads DIN (idle low) on the `DEC:UART:SOUR` channel: a bit is a 1 when high 0.6 µs or more, 24 bits a LED, a low of 50 µs or more a reset (bits before the record's first are skipped): `3:FF8000` the LED's number in its cycle and its green, red, blue (the strip shows `FF8000`), `?` a high time between the codes (0.55-0.65 µs), `!` timing outside the datasheet's or a LED short of 24 bits; `SLOW` when 0.4 µs are under 2 samples (20 MSa/s or more separates the codes at any phase). OpenOSC's others, `-224`: DMX512, and since 0.23.20 MAVLINK, SBUS, CRSF, DSHOT, and later SDI12, DCF77, and since 0.23.30 SMBUS, SWD, and since 0.24.2 CJTAG, I3C; their nodes `DEC:SBUS:POL`, `DEC:DSHOT:MODE`, `DEC:SMB:PEC`, `DEC:SWD:TURN`, `DEC:SWD:DATA`, `DEC:CRSF:BAUD` (0.24.3) and the rest are undefined headers |
| `DEC:STAT 0\|1`, `?` | Decoding off, or on with the protocol it had (UART at first) |
| `DEC:DATA?` | The last decode as OpenOSC's CSV in a definite block (`#<d><n>`): a header, then a row a frame or transaction (UART and SPI: up to 16 bytes under a byte's time apart; WS2812: a LED), CRLF. Columns by name, only those the protocol fills: `start_s` (seconds from the trigger), `kind` (`modbus_frame`, `i2c_transaction`, ...), `flags` (`FRAMING`, `PARITY`, `CHECK_FAILED`, `NO_ACK`, `CUT`, `GAP`, `AMBIGUOUS`, joined by `\|`), then of `id_hex`, `rw`, `data_hex`, `data_ascii`, `crc_state`, `crc_received`, `ack`, `end_cond`, `can_*`, `reg_hex`, `toggle`. Rows past 8000 bytes are left out. Without a result since the last setting change `NAN` and `-230`, also with the protocol OFF |
| `DEC:DATA:RAW?` | Ours, was `DEC:DATA?`: the last decode as a definite block (`#<d><n>`), CSV, one line an item: `start,end,value,flags,text` (record samples, hex, `decode.h`'s `DEC_F_*`, the item as the table shows it: UART/SPI `48`, `!` framing error or cut-short word, `?` parity error; I2C `S50W+`, `12+`, `34-P`: S start, 7-bit address and R/W, + ACK, - NACK, P stop). An empty block when nothing decoded (`DEC:RES:RAW?` says why). `NAN` and `-230` until a decode has run since the last setting change (or it timed out, or the record buffer is lent to the meter); protocol OFF `-221`. Was `:DECode:UART?`, `:DECode:LIST?` |
| `DEC:RES?` | OpenOSC's 18 fields: `status,protocol,events,lost,dropped,overflows,clipped,processed,samples,generation,sequence,time,origin,fingerprint,settings hash,rate,1,revision`. Status `done` (also without a signal: no events) or `timing` (too few samples a bit); events the rows of `DEC:DATA?`; lost 1 when the list was full; origin the trigger's sample; the revision changes with every decode. Dropped, overflows, clipped, time and fingerprint are always 0. `NAN` and `-230` as `DEC:DATA?` |
| `DEC:RES:RAW?` | Ours, was `DEC:RES?`: `status,protocol,items`, then `rate Hz,baud,low,high,low2,high2,overflow,inverted` (levels in counts, overflow 1 past `DECODE_MAX` items, 200: the first, or of a record longer than 8000 values those from 8 divisions before its middle; inverted, last since 0.22.0, 1 when CAN was read with its input the other way round, see `DEC:CAN:SOUR`, else 0). Status `OK`, `NONE` (none since the last change), `NOSIGNAL`, `SLOW` (under 4 samples a bit), `TIMEOUT`, `BUSY`. Was `:DECode:STATus?` |
| `DEC:UART:BAUD <n>\|AUTO`, `?` | Baud (50-10M) or detection (default `AUTO`, ours) |
| `DEC:UART:BITS 5-8`, `DEC:UART:PAR NONE\|ODD\|EVEN`, `DEC:UART:STOP 1\|2` | The frame (default 8, NONE, 1; OpenOSC's 9 bits `-222`, MARK, SPACe and 1.5 stop bits `-241`). Was `:DECode:UART:FORMat 8N1` |
| `DEC:UART:POL NORM\|INV`, `DEC:UART:SOUR CHAN1\|CHAN2` | Idle high or low; the channel |
| `DEC:UART:RAD HEX\|ASC\|DEC`, `?` | How UART, RS-232 and RS-485 data show on the screen and in `DEC:DATA:RAW?`'s text column (the value column stays hex): hex (default), ASCII (printable bytes as characters, `SP`, `CR`, `LF`, `HT`, `NUL` by name, others and a comma in hex) or decimal. Ours: OpenOSC sets the decoder only on the device. Kept over power-off |
| `DEC:UART:FORM HEX\|ASC`, `?` | OpenOSC's name for the same setting as `DEC:UART:RAD` (Decode > Show as): `ASC` shows characters, `HEX` hex; `?` answers `HEX` while it is on decimal. In this version it changes `DEC:DATA?`'s text column too, where OpenOSC's stays hex. Until 2026-11-30's OpenOSC dialect this name set the frame (`8N1`) |
| `DEC:RS485:SOUR DIFF\|CHAN1\|CHAN2`, `DEC:RS485:POL NORM\|INV` | RS-485's and Modbus's input: `DIFF` (default) CH1 - CH2 from one record, in volts at each channel's V/div, probe and position, so the two may differ (both reads stop a running acquisition; `DEC:RES?` gives its levels in half counts of CH1); or a receiver's RO on one channel, which sets `DEC:UART:SOUR` too. Polarity `NORM` (default) idles high, A above B. No `DEC:RS485:THR`: the threshold is found from the signal. Not kept over power-off: the polarity, as UART's; kept: the input (System > Decode > Input) |
| `DEC:I2C:SDA CHAN1\|CHAN2` | SDA's channel; SCL is the other (default SDA on CHAN1) |
| `DEC:SPI:SCLK CHAN1\|CHAN2`, `DEC:SPI:MODE 0-3`, `DEC:SPI:BITO MSBF\|LSBF` | Clock's channel (data on the other), mode, bit order |
| `DEC:LIN:BAUD <n>\|AUTO`, `DEC:LIN:SOUR CHAN1\|CHAN2` | The same settings as `DEC:UART:BAUD` and `DEC:UART:SOUR` (OpenOSC's LIN baud defaults to 19200, ours is UART's `AUTO`): the nominal rate sets the break (11 bits low) and a 15 % window for each frame's SYNC, whose own bit time then reads the frame. The line idles high; `DEC:UART:POL` is not applied |
| `DEC:LIN:CHEC ENH\|CLAS`, `DEC:LIN:LENG <id>,<0-8>`, `DEC:LIN:LENG? <id>` | Checksum (default `ENH`; IDs 0x3C and 0x3D always classic); data bytes per ID 0-63 (default 0, unknown, but 8 for 0x3C and 0x3D). With 0, a response of 2-9 bytes followed by a break or idle ends in its checksum, which is checked; other responses are listed unchecked. Not kept over power-off. `DEC:DATA?` text: `ID12` the frame's 6-bit ID (`?` parity bits wrong, `!` SYNC out of the window), data `48` (`!` a stop bit low or the response short of its length), `CKBB` the checksum (`?` wrong) |
| `DEC:CAN:SOUR CHAN1\|CHAN2\|DIFF`, `DEC:CAN:BITR <5000-1000000>\|AUTO`, `DEC:CAN:SAMP <10-90>`, `?` | Classical CAN (ISO 11898-1): a transceiver's RXD on one channel (default; it sets `DEC:UART:SOUR` too), or `DIFF` CANH on CH1 minus CANL on CH2, as RS-485's. Bit rate (default `AUTO`: found from the shortest pulses, then the nearest usual rate within 3 %; its own setting, not UART's baud) and sample point in % (default 75). Either way round: where no frame reads right as the input has it (RXD or CANL dominant low, CANH - CANL dominant high), the signal is tried inverted, and kept so if a frame then has the right CRC, form and EOF; `DEC:RES?`'s last field says so (no setting; OpenOSC reads one way only). Each frame after 7 recessive bits is read from its SOF, resynchronised on every edge, destuffed and its CRC-15 checked. `DEC:DATA?` text: `ID123` or `ID1ABCDEF0` (29 bits), `R` a remote frame, `FD123` a CAN FD frame, `!` a stuff error, a recessive res bit or a data phase under 4 samples a bit (the frame ends there); data `48`; `CK1A2B` the CRC (`?` it, or FD's stuff count, wrong; `-` not acknowledged; `!` a form error). The data column holds the ID or CRC in hex, flags bit 7 a 29-bit ID, bit 8 an FD frame, bit 9 its BRS, bits 12-15 the DLC. Kept over power-off: the source and bit rate (System > Decode > Input, Bit rate); not kept: the sample point. No `DEC:CAN:THR` |
| `DEC:CAN:FD:BITR <5000-10000000>`, `DEC:CAN:FD:SAMP <10-90>`, `?` | CAN FD's data phase (frames with BRS, from BRS's sample point to the CRC delimiter's): rate (default 2000000) and sample point (default 75). As OpenOSC, a data rate below a set `DEC:CAN:BITR`, or a nominal rate above the data rate, is `-221`. FD frames are read whatever the setting: up to 64 bytes, the stuff count (Gray code and parity) and CRC-17 or CRC-21 checked. `BITR AUTO` finds Classical CAN's rate: on an FD bus the shortest pulses are data bits, so set the nominal rate. Not kept over power-off |

### UART trigger

`TRIG:MODE UART` triggers on a serial line's bytes: our gateware from the image with FEATURES bit 10 on, else every setting here is `-241`
(`src/sertrig.c`; since 2026-12-23, run on an HDS242S). OpenOSC has no such trigger. The names go with the
decoder's `DEC:UART`; what follows `UART:` is Keysight's (4000X), for one line. 0.24.0 and 0.25.0 had other names ([changelog](../CHANGELOG.md)).

| Command | Reply / effect |
|---|---|
| `:TRIGger:UART:TYPE RSTArt\|RSTOp\|RDATa\|PARityerror\|FRAMing`, `?` | The event: a start bit, a stop bit, a byte (default), a wrong parity bit, a stop bit that is low (`FRAMing` is ours). Reply `RSTA`, `RSTO`, `RDAT`, `PAR`, `FRAM`. Keysight's `T...` types, for a second line, and `RD0`, `RD1`, `RDX`, for a ninth bit, are `-224` |
| `:TRIGger:UART:QUALifier EQUal\|NOTequal\|GREaterthan\|LESSthan`, `?` | With `RDATa`: how the byte compares with `DATA` (default `EQU`). Reply `EQU`, `NOT`, `GRE`, `LESS` |
| `:TRIGger:UART:DATA <value>`, `?` | The value, 0-255 (default 0): decimal, `#H0D`, `#B1101`, or in quotes a character (`"A"`) or its name (`"CR"`; `NUL` to `US`, `SP`, `DEL`). Reply decimal. Past 255 `-222`, a name it doesn't know `-224` |
| `:TRIGger:UART:BURSt OFF\|<n>`, `?` | The event counts only in the Nth frame after a silence of `IDLE`, 1-4096 (default `OFF`: any frame) |
| `:TRIGger:UART:IDLE <time>`, `?` | That silence, 1 us to 10 s in whole us (default 1 ms), reply in seconds |
| `:TRIGger:UART:BASE ASCii\|HEX`, `?` | How the menu shows the value (default `HEX`, reply `ASC` or `HEX`) |
| `:TRIGger:UART:STATus?` | Ours: whether it can trigger, and the baud rate it uses. `OK,115200`; `NOBAUD,0` with `DEC:UART:BAUD AUTO` until a decode has found the rate; `TOOFAST,<baud>` above 15.6 Mbaud; `NOPARITY,<baud>` for `PARityerror` with `DEC:UART:PAR NONE`, which never triggers. With `NOBAUD` and `TOOFAST` the start bit's edge triggers in its place. With `AUTO` in `TRIG:SWE NORM` a rate that is no longer the line's stays until a record comes: `TRIG:FORC`, or `DEC:UART:BAUD AUTO` again |

The line's format has no commands here: baud rate, data bits, parity and polarity are the decoder's (`DEC:UART:*`), also while decoding is off or on
another protocol. With `DEC:PROT RS232` the line idles low whatever `DEC:UART:POL` says; `RS485` and `MODBUS` use `DEC:RS485:POL` (on CH1 - CH2,
a trigger on CH2 takes the inverse); `LIN` is 8N1. The channel and the level are the trigger's own (`TRIG:EDGE:SOUR`, not `WGEN`: `-221`, and `TRIG:EDGE:LEV`).
`TRIG:COUP` is kept but not used: the trigger is DC, with a level of its own beside the AC one. `TRIG:HOLD` and `TRIG:EDGE:NREJ` work as with the other types.

### I2C trigger

`TRIG:MODE I2C` triggers on an I2C bus: our gateware from the image with FEATURES bit 13 on, else every setting here is
`-241` (`src/sertrig.c`; checked on an HDS242S). OpenOSC has no such trigger. What follows `I2C:` is Keysight's (4000X)
where it has a name; the rest are ours. SDA is on the decoder's channel, SCL on the other.

| Command | Reply / effect |
|---|---|
| `:TRIGger:I2C:TYPE STARt\|STOP\|RESTart\|ADDRess\|DATA\|NACKnowledge`, `?` | The event: a START (default; repeated ones too), a STOP, a repeated START, an address, a data byte (`DATA` is ours), any byte, address or data, that nobody acknowledged. Reply `STAR`, `STOP`, `REST`, `ADDR`, `DATA`, `NACK`. Keysight's others are `-224`, see below |
| `:TRIGger:I2C:PATTern:ADDRess <value>`, `?` | The 7-bit address, 0-127, or `-1` any (default). For `ADDRess`, `DATA` and `NACKnowledge` |
| `:TRIGger:I2C:DIRection READ\|WRITe\|EITHer`, `?` | Ours: the address's read or write bit (default `EITH`), for the same three. Reply `READ`, `WRIT`, `EITH` |
| `:TRIGger:I2C:PATTern:DATA <value>`, `?` | With `DATA`: the byte's value, 0-255, or `-1` any (default) |
| `:TRIGger:I2C:PATTern:DATa2 <value>`, `?` | With `DATA`: the byte right after it, or `-1` none (default). The trigger is then at this second byte |
| `:TRIGger:I2C:QUALifier EQUal\|NOTequal\|GREaterthan\|LESSthan`, `?` | How the byte compares with its value (default `EQU`). With `DATa2` set it is `DATa2`'s, and `DATA` has to be equal. Reply `EQU`, `NOT`, `GRE`, `LESS` |
| `:TRIGger:I2C:PATTern:ADDRess\|DATA\|DATa2:MASK <mask>`, `?` | Ours: the bits compared, 0-127 or 0-255, reply decimal. A value sets all of them, `-1` none; send the mask after its value |
| `:TRIGger:I2C:BYTE ANY\|<n>`, `?` | Ours, with `DATA`: only the Nth byte after the address, 1-4096 (default `ANY`); with `DATa2` set, `DATA`'s place |
| `:TRIGger:I2C:ACKNowledge ANY\|ACK\|NACK`, `?` | Ours, with `ADDRess` and `DATA`: only acknowledged ones, or only ones that are not (default `ANY`) |
| `:TRIGger:I2C:STATus?` | Ours: whether it can trigger, and SDA's channel. `OK,CHAN1`; `ONECHAN,CHAN1` with a channel off: then the falling edge of the other one, by its own trigger level, triggers in its place |

**Values** are decimal, `#H50`, `#B1010000`, `0x50` or in quotes `"0x50"` (Keysight's form); its `0xFFFFFFFF` is `-1`. The reply is decimal, `-1` for any.
Past the range `-222`. **The trigger is at** SDA's edge of a START or STOP, and at SCL's rising edge of the acknowledge bit of an address or a byte.

Keysight's other types, and what gives them here:

| Keysight | Here |
|---|---|
| `ANACk`, `DNACk` | `ADDRess` or `DATA` with `ACKNowledge NACK` |
| `READ7`, `WRITe7` | `DATA` with `BYTE 1`, `DIRection READ` or `WRITe` |
| `R7Data2`, `W7Data2` | the same with `PATTern:DATa2` |
| `READEprom` | `DATA` with `DIRection READ` |
| `WRITe10` | none: `ADDRess` finds a 10-bit address's first byte only (`#H78` to `#H7B`, `WRITe`) |

SDA's channel is the decoder's `DEC:I2C:SDA`, also while decoding is off or on another protocol. `TRIG:MODE I2C` with a channel off is `-221`. As it
chooses I2C, each line with a signal gets its trigger level in the middle of its swing. After that the levels are `TRIG:EDGE:LEV`'s of the
channel `TRIG:EDGE:SOUR` names, which has no other meaning for this trigger. `TRIG:COUP` is kept but not used; `TRIG:HOLD` and `TRIG:EDGE:NREJ` work as with the other types.

## Decode log

Ours. Stores what the decoder reads in the data flash (`0x607000`-`0x696FFF`, 144 sectors of 4 KB, up to 8 logs in a ring;
format in `src/dlog.h`) for later analysis: Modbus RTU and UART as frames with a microsecond timestamp, the other protocols
item by item. Needs a protocol on (`-221` otherwise) and the scope screen. It runs while the acquisition runs (a stopped
record would be stored again and again), with the decoder reading back to back; a read waits until its record is whole, so
**the FPGA's records do not follow each other**: at 5 ms/div (100 kS/s, a 80 ms record) about 46 % of the time is
recorded, the rest is gaps, each stored as a gap record with the bytes lost in it. A frame cut by a record's edge is stored
with the `cut` flag. Pick a baud 5 samples a bit or more and the slowest timebase that allows it. A log ends when the area
is full (`end` 2; the oldest log is evicted when the next starts) or on a flash error; frames queued by then are lost.

| Command | Reply / effect |
|---|---|
| `DEC:LOG:STAT 0\|1`, `?` | Stop or start a log with the decoder's protocol and UART format (`-241` if no flash) |
| `DEC:LOG:STATus?` | `running,session,frames,items,bytes,windows,dead_us,dropped,sectors,captures,end` (end 0 none, 1 stopped, 2 full, 3 failed) |
| `DEC:LOG:LIST?` | `session,start,sectors,first,protocol,format;...` oldest first, or `NONE` |
| `DEC:LOG:SECT? session,k` | Sector k of a log as a 4096-byte definite block (`-222` if it is not stored) |

`tools/host/declog.py` wraps them: `start`, `stop`, `status`, `list`, `get SESSION [file]`, `csv`, `hex`. CSV columns: `t_s`,
`type` (FRAME, GAP, ITEM, END), `dur_us`, `addr`, `func`, `len`, `status` (ok, crc_bad, cut, short...), `hex`, `extra`.
Measured 2026-12-20 on a 9600 baud Modbus stream from a USB serial converter: timestamps within 3 ms of the sender's.

## FFT

Ours (OpenOSC's `WAV:SPEC?` stays unsupported): the scope's own spectrum view, HDS242S V12 builds only (`-113` elsewhere).
The record is read by `deep_read` while the view is shown; replies are `9.91e+37` until a spectrum exists.

| Command | Reply / effect |
|---|---|
| `:FFT:DISPlay ON\|OFF`, `?` | The view on the scope screen (Analyze > FFT > Show) |
| `:FFT:SOURce CHANnel1\|CHANnel2`, `:FFT:WINDow HANN\|BLACKMAN\|RECT`, `:FFT:UNIT DB\|LINEAR` | Channel, window, vertical unit |
| `:FFT:POINts 1024\|2048\|4096` | Record length used |
| `:FFT:REFerence AUTO\|<dBV>`, `:FFT:RANGe AUTO\|<V>` | The plot's top level in dB mode (+40...-40 dBV list) or linear mode (10 V...1 mV list) |
| `:FFT:MARKer PEAK\|MANUAL` | The frequency marker follows the peak, or stays where Left/Right put it |
| `:FFT:PEAK?` | `Hz,dBV,Vrms` of the strongest bin above DC, refined by a parabola |
| `:FFT:MARKer:DATA?` | `Hz,dBV,Vrms` at the marker |
| `:FFT:INFO?` | `state,points,sample rate` (state `OK`, `NONE`, `SLOW` for timebases of 20 ms/div and slower, `CHOFF`, `FAILED`) |

## X-Y and component tester

Ours (OpenOSC has none), HDS242S V12 builds only.

| Command | Reply / effect |
|---|---|
| `:XY:DISPlay OFF\|XY\|COMPonent`, `?` | Analyze > X-Y > Show. `COMPonent` is `-221` off the scope screen, during Auto Setup or Self calibration, or while the trigger's pulse holds Gen Out |
| `:XY:FREQuency 50\|500\|5000`, `?` | The tester's test frequency |
| `:XY:RESistor 100\|1000\|2000\|10000\|100000`, `?` | The series resistor fitted, ohms |

## Self calibration

`src/selfcal_scpi.c`: the two steps of Settings > System > Self calibration (user guide), without their prompts. The caller
does what the step asks (zero: both inputs open or grounded; image: Gen Out on CH1 by a BNC cable, a 50 ohm feed-through
is fine), runs the step, polls the state and reads the trims. The zero step and the state are OpenOSC's `SYST:CAL` commands
(its `docs/SCPI_DESKTOP.md`, zoyi_gui's calibration wizard); the image step and the trims are ours (OpenOSC's `SYST:CAL:INT`
is another procedure, owner 2026-12-03). Neither shares anything with stock's factory calibration commands, which are never
sent. Only on the scope screen; nothing needs a terminator.
Under FreeHDS's gateware the same commands work on trims of its own, stored apart from those found under stock's; there `5A` is
the gain of ADC half B in 1/1024 and a `D0` trim is refused (2026-12-19).

| Command | Reply / effect |
|---|---|
| `SYST:CAL:ZERO HARDware\|SOFTware` | Starts the zero step (inputs grounded or open; ours takes either): `-221` if a step runs, a prompt or Auto Setup is up, another screen is shown, or the step cannot start (`:SYSTem:TRIM:MESSage?` says why) |
| `:SYSTem:TRIM:RUN IMAGe` | Starts the image step (about 30 s each by the model's waits, not timed on the scope): `-200` where `ZERO` gives `-221`, e.g. the generator's amplitude is fixed by a fallback record |
| `SYST:CAL:STAT?` | `kind,state,result,percent,run` as OpenOSC: kind `NONE` (no run since power-on), `HZERO`, `SZERO` (also the menu's zero), `IMAGE` (ours); state `RUN` or `IDLE`; result `RUN`, `COMPLETE`, `CANCELLED`, `BUSY` (refused at the start), `INPUT` (a signal on a zero input, or no tone or a clipped one on the image), `TIMEOUT` (no record), `HARDWARE` (a range change, the trims or the offset would not do it); percent of the step; run counts the starts since power-on (the menu's and refused ones included). `*OPC?` answers at once: poll this |
| `SYST:CAL:ABORt` | Cancels a running step: the trims and every setting back as before |
| `SYST:CAL:ZERO?` | OpenOSC's `HARD`, `SOFT` or `FACT`, the zero in force (0.23.28): `HARD` while any zero trim is in use (our zero is the position DAC's, a hardware zero), else `FACT`; never `SOFT`, there is no software zero. `NAN` and `-108` with a parameter |
| `SYST:CAL:GAIN? <ch>,<V/div>` | OpenOSC's stored gain, `factor,enabled` (0.23.28): we keep no gain profile, so `1.00000000,0` (OpenOSC's unmeasured range, factory gain in use) for channel 1 or 2 at any of this model's ranges (10 mV to 10 V/div at the input, `500mV` or `0.5`). Another channel or range (OpenOSC's 40 mV and 2.5 V are not here): `NAN` and `-222`; a missing field `-109`, an extra one (the reference of a start) `-108`, a field that is no number `-104` |
| `SYST:CAL:GAIN`, `:GAIN:PROCeed`, `:GAIN:SAVE`, `:INTerleave` | `-241`: no gain calibration (we never write calibration) and no ZT703S interleave offset |
| `:SYSTem:TRIM:MESSage?` | Why the last run stopped (`CH2 500mV: signal on the input; (12 counts peak-peak); Disconnect it and retry`, `CH1 10mV: no signal; Connect Gen Out to CH1`) or what it did (`Zero offsets stored; largest reading left 0.21 counts`); lines joined with `; ` |
| `:SYSTem:TRIM:CLEar` | The zero and `5A` trims to zero (stock's registers); `B3` and `D0` trims are left; `-200` while a step runs |
| `:SYSTem:TRIM:UNIT?` | This unit's trim tag, six hex digits (FNV-1a of its calibration record at `0x0807D800`, on a 1 MB MCU `0x080FD000`): trims carry it; trims tagged with another unit are not applied at boot and `:DEBug:ILV` and the steps refuse them. Untagged trims (set before the tag existed) are accepted and tagged |
| `:SYSTem:TRIM:RESults?` | Ten entries joined with `;`, 10 mV first, each `<zero CH1>,<zero CH2>,<5A>,<offset CH1>,<offset CH2>,<noise CH1>,<noise CH2>,<image before>,<image after>,<flags>`: the stored zero trims (position DAC units) and `5A` trims, the offsets they remove (tenths of a millivolt at the BNC, from the DAC's size in the unit's record), then from the runs since power-on the peak-peak noise of each quiet input in counts (0: not measured), the image at `5A` 0 and at the trim in tenths of a dB below the tone (`32767`: not measured) and flags 1 zero measured, 2 image measured, 4 `5A` copied from a neighbour, 8 at its limit |

A step ends with the scope's settings, the generator and the trims as they were (a refusal, `SYST:CAL:ABOR`, a screen change or
power-off included), apart from the trims it found. While one runs the settings are not stored and keys other than Back are
ignored. `:SYSTem:TRIM:RUN ZERO`, `:ABORt` and `:STATe?` became OpenOSC's `SYST:CAL:ZERO`, `:ABOR` and `:STAT?` on 2026-12-03.

## Debug commands

`src/debug_scpi.c`; over USB or BLE, so day-to-day testing needs no probe. `tools/host/oscm.py` wraps
them.

| Command | Does |
|---|---|
| `:KEY <n>[,<ms>]`, `:SYSTem:KEY <name>[,<ms>]` | A press of key n (1-18, `keys.h`) or its name (OpenOSC's, `keyev.h`: F1..F4, MODE, CH12, HOR, BACK, SYSTEM or MENU, SAVE, UP, DOWN, LEFT, RIGHT, MEASURE, AUTO, TRIG or REL, PLAY or HOLD) held `ms` (default 100, 30-10000) through the real key path: 1 s or more is a hold, an arrow held 0.4 s repeats ([user guide](user-guide.md#scope-keys)). The same as the SWD write to `status.inject_key` (key in the low byte, ms << 8); `-200` while the last press is still pending |
| `:DEBug:DFLASH?` | The data flash and where the settings are, as `key=value` pairs: `jedec` (`C84017` GigaDevice or `C22017` Macronix), `state` (`ready`, `absent`, `wrong id`, `region not ours`, `read only`, `fault`), `sr` (status registers 1 and 2, hex), `store` (where the settings came from: `data flash ring`, `data flash ring (empty)`, or `none` and why), `sck` (Hz), `prog_us` and `erase_us` (last/longest page program and sector erase; an erase is timed to the poll that saw it end, about a millisecond), `progs`, `erases`, `errors`, `refused` (writes the policy refused), `ring` (`v<version>:<length>:<CRC-32 of the payload>` of the newest valid record in the ring, or `none`). Reads only the status registers and, for `ring`, the record |
| `:DEBug:DFLASH:ETEST` and `?` | A soak of the data flash's erase on one spare sector (`0x711000`, just past the ring): the set form starts it (error if the chip is not ready or a run or an erase is going), `?` gives `state=idle\|running\|done\|failed`, `why` (when failed), `erase_us=<first>/<second>` (each erase, start to the poll that saw it end), `prog_us` (one 256-byte page), `verify` (read back equals the pattern), `blank=<after the first erase>/<after the second>`, `polls` (main-loop polls while an erase ran), `max_gap_us` (the longest time between two polls of the test) and `loop=ok\|stalled` (a gap over 10 ms). The erases are started and polled like the ring's, never waited out; a run takes about 0.2 s. The sector is left erased. Do not change a setting during a run: a ring save would wait for the erase |
| `:DEBug:FAULT` | Runs an undefined instruction, to check the fault screen: a red box with PC, LR, CFSR, HFSR and BFAR, then the watchdog resets after about 19 s and the scope powers off (`src/fault.c`; every fault shows it) |
| `:DEBug:STATus?` | The status block (`main.c` `struct status`) as an IEEE block, `#3160` + 160 bytes |
| `:DEBug:LOG?` | The waiting log lines, then `LOG END <bytes> <dropped lines>`: the same ring as `LOG?` on USART0 ([development.md](development.md#debug-log)) |
| `DISP:DATA? PNG` | The composed screen (MCU layer plus the FPGA's grid and traces) read back through FPGA `A0`-`A5` and returned as a **PNG file**, raw: no block header, no newline, it ends at its IEND chunk. 320x240, 4-bit indexed, 16 colours (black, white, the UI palette `C0`-`CC` and `CD`), made on the fly by `png_enc.c`; 2-10 KB for real screens, 40.4 KB at the very worst. The read-back takes about 0.3-0.9 s (the settle time is 100 ms; not timed on the scope); the screen isn't redrawn and no command is taken meanwhile. `-200` while a save holds the record buffer. Was `:DEBug:SCReen?` until the OpenOSC switch (2026-11-30); bare `DISP:DATA?` is the BMP (system table) |
| `:DEBug:GEN:FREQuency <Hz>`, `?` | The sine above the normal 25 MHz limit, up to 50 MHz, for finding where the DDS and the scope's input stop following it: needs the sine loaded, is not in the menus or the settings record, ends with any frequency or shape change and at power-up; `?` replies the override in Hz, 0 when none |
| `:DEBug:ILV <range>,<db3>,<d5a>`, `:DEBug:ILV? <range>` | The interleave trims of the 250 MS/s mode for CH1 range 0-9 (10 mV-10 V/div), applied at once and kept with the settings ([internals.md](internals.md#interleave-correction)): counts added to `B3` (the second ADC half's offset), steps added to `5A` (its gain trim, about 0.14 % a step). `-224` outside the limits (`ilv.h`) |
| `:DEBug:ILV:D0 <n>`, `?` | Steps added to the ADC clock phase `D0` (+-8; the unit's own is the record's +0x12) |
| `:DEBug:ILV:CLEar` | All trims to zero, Self calibration's zero trims included: stock's registers and an untouched record |
| `:DEBug:CHIP?` | What the MCU says it is: `<flash KB>,<SRAM KB>,<device ID>,<debug>`, the first two from `0x1FFFF7E0`, the ID from `0xE0042000` in hex; the last is 1 when a probe has enabled debugging since power-on (DHCSR C_DEBUGEN), as some chips show the ID to the CPU only then |
| `:DEBug:PC3?` | PC3's average as `<counts>,<mV>` (12-bit, mV on a 3.3 V VDDA): the board temperature stock shows raw as "tempertur": it rises about 25 °C *likely* above the room as the board warms, so it is no cold junction (`docs/re/bringup-notes.md` section 9) |
| `:DEBug:TEMPerature?` | The MCU's own temperature sensor as `<degC>,<counts>`, e.g. `41.3,1653`: the average of 64 readings over a third of a second, taken beside the battery and PC3 (which read as before); `-200` in the first third of a second after a start. It shows the MCU's die, **not the FPGA**, whose heat reaches it only through the board. **Compare differences, not the figure:** the zero differs from chip to chip by up to 45 °C (User Manual Rev 3.5, 12.4.11), and the typical values used (1405 mV at 25 °C, 4.5 mV/°C: datasheet Rev 3.5, table 4-30) take VDDA as 3.3 V. Whether it can be compared across a power cycle, as PC3 can't ([gateware-bench.md](gateware-bench.md), log 1.8), is to be seen. Not yet read on a scope |
| `:DEBug:WINDow?` | The screen's window as the scope backend gives it (stock's `1C`-`26` are write-only; ours: its trace view, shift and fine delay 0): `<start>,<22>,<1E>,<columns>,<length>,<roll>,<pre>,<post>,<24>,<trigger x 10>` (the last four: the capture's `15`, `17`, fine delay and the trigger's record sample in tenths), start being readout column 0's sample in the deep record |
| `:DEBug:FPGA? <reg>`, `:DEBug:FPGA <reg>,<value>` | Read any FPGA register (hex with `0x`, or decimal: a bare `41` is register 41 = `0x29`, not `0x41`; `tools/host/oscm.py fpga` takes hex and converts); writes are refused (`-224`) for the input relays and attenuator (`2A`, `7F`, `AE`), U15's power (`AA`), the generator output (`90`, `B8`), the panel driver (`FC`), the read-back (`A0`-`A5`), and a backlight (`AD`) above 1000; under FreeHDS's gateware also its reload, lock and reset (`0B`-`0E`), ADC clock and phase (`50`, `53`), the generator's 0 V code (`57`), front end (`60`-`63`) and panel reset (`F8`); the ADC's phase, edges and positions only through `:DEBug:ADC:*` below |
| `:DEBug:FPGA:BUS? <accesses>[,<seed>]` | FreeHDS's bus-only image (VERSION `8001`), or its full one with no hardware group open (else `-200`), for the bench's stage 2 ([gateware-bench.md](gateware-bench.md)): 1 to 2,000,000 bus accesses at full speed in rounds of four (rounded up) (SCRATCH `09` written with the pattern's complement, then the pattern; `00` or `04` read; SCRATCH read), walking ones and zeros, then xorshift32 from `<seed>` (0: a fixed one). SCRATCH is put back. Reply `<accesses>,<errors>,<ms>,<first>,<reg>,<expected>,<read>`, decimal: `<first>` the failing access's number from 0 (-1 none), then its register and values (`src/fpga_bench.c`) |
| `:DEBug:ADC:PHASe <0-63>`, `:DEBug:ADC:PHASe?` | FreeHDS's full image (VERSION `0001`) only (`-200`), given back before a hand-over to the loader, for stage 4: holds the ADC clock's phase (`53`); `?` gives `<phase>,<moving>,<held>`. Like the next two, a hold logs itself and its give-back, and is given back at `:DEBug:ADC:END`, after 60 s with no `:DEBug:ADC` command, or when the scope writes the register itself (it never writes `53`); under another gateware (a reload since) a hold is dropped, nothing written |
| `:DEBug:ADC:EDGE <A>,<B>`, `:DEBug:ADC:EDGE?` | Holds the clock edge each ADC half samples on (`50` bits 2, 3: 0 rising, 1 falling; bits 1:0 kept); `?` gives `<A>,<B>,<held>`. Given back also when a setup writes `50` (interleave on or off) |
| `:DEBug:ADC:POSition <ch>,<0-30000>`, `:DEBug:ADC:POSition? <ch>` | Holds a channel's position DAC (`62`/`63`); `?` gives `<now>,<the scope's value>,<held>`. Given back also before the scope writes it (position, range, CH2, trims, a return to the scope screen) |
| `:DEBug:GATEware:FAULt RESet\|LOCK`, `:DEBug:GATEware:FAULt?` | FreeHDS's gateware only, unlocked and of this build's map (`-200`; RESet also with an image that has no reset by command): resets it as a lost PLL lock does, or locks it, to see the firmware set everything up again, the generator's output off ([gateware-firmware.md](gateware-firmware.md#fault-recovery)). `?` gives `<ok\|down\|failed>,<recoveries since power-on>`, under any gateware |
| `:DEBug:ADC:END` | Every `:DEBug:ADC` hold given back; works under any gateware |

The screenshot is made as it is sent: 40 blocks of 6 rows, each read back into the record buffer, mapped to the 16 colours, encoded
and sent as one IDAT chunk while the last goes out (`scpi_out_t.more`, `usb.c` `stream_refill`). The reply's length is not known at its start, so it has
no block header: a host reads to the IEND chunk (`oscm.py` does, over USB and BLE).

## Gateware

`src/gateware_scpi.c`: the FPGA's configuration flash, the pin mapping and the FPGA's reload, for `tools/gateware.py`, and the scope's own install for `tools/oscupdate.py`
([gateware.md](gateware.md#gateware-store-loading-without-jtag)). CRCs are zlib's CRC-32 in 8 hex digits, numbers decimal.
`STORe`, `INSTall` and `AUTO` are not yet run on a scope (2026-12-19).

| Command | Does |
|---|---|
| `:SYSTem:GATEware:INFO?` | `<flash ID>,<none\|stock\|freehds>,<primary>,<golden>,<slot length>,<bytes a PUT? takes>` |
| `:SYSTem:GATEware:STATe?` | The last job: `<idle\|busy\|receiving\|done\|failed>,<none\|crc\|keep\|restore\|write>,<done>,<total>,<CRC>,<next offset>,<why it failed, or ->` |
| `:SYSTem:GATEware:CRC <addr>,<n>` | Starts a sum over a range; the result is in `STATe?` |
| `:SYSTem:GATEware:READ? <addr>,<n>` | Up to 2048 bytes as an IEEE block |
| `:SYSTem:GATEware:KEEP <CRC>` | Copies the primary slot (stock's image, with this CRC) to the golden one, once |
| `:SYSTem:GATEware:REStore <CRC>` | Copies the golden slot, with this CRC, back to the primary one |
| `:SYSTem:GATEware:BEGin <n>,<CRC>,<golden CRC>` | Checks golden, empties the primary slot, then takes an image (`receiving`) |
| `:SYSTem:GATEware:PUT? <offset>,<base64>,<CRC>` | The next bytes: from `0x1000` up, then `0x80` to `0x1000`, then the first 128 in one line. The reply is the offset wanted next, the same one again after a damaged line, the image's length at the end |
| `:SYSTem:GATEware:END` | Checks the whole image; a wrong CRC empties the slot's start again |
| `:SYSTem:GATEware:MAP?` | Runs the pin mapping (up to 2 s) and gives its result as a block; refused unless `INFO?` says `none` |
| `:SYSTem:GATEware:RELoad PRIMary\|GOLDen` | The FPGA loads that image and the firmware starts over at once: once taken, nothing more is answered, not even `SYST:ERR?` on the same link; refused with stock's gateware, which can't |

| `:SYSTem:GATEware:STORe:BEGin <n>,<CRC>,<BUILD>,<VERSION>` | Empties the data flash's place for an FPGA image, then takes one. First stock's FAT is read: with files of stock's there it fails (`STATe?` says why) and a stored image stays; else a stored one is gone |
| `:SYSTem:GATEware:STORe:PUT[?] <offset>,<base64>,<CRC>` | The next bytes, in order, up to 192; a damaged line or one out of order changes nothing. `PUT` has no reply, so several can follow each other; `PUT?` (also alone) answers with the bytes received. 60 s without a piece and the transfer has failed |
| `:SYSTem:GATEware:STORe:END` | Checks the whole image, then writes its header |
| `:SYSTem:GATEware:STORe:STATe?` | `<idle\|busy\|receiving\|done\|failed>,<done>,<total>,<next offset>,<why it failed, or ->` |
| `:SYSTem:GATEware:STORe?` | The stored image: `<n>,<CRC>,<BUILD>,<VERSION>`, or `none` |
| `:SYSTem:GATEware:INSTall STOCk\|FREEhds` | Settings > System > FPGA image without its question: installs the stored image, or puts stock's back ([gateware.md](gateware.md#install-from-the-scope)) |
| `:SYSTem:GATEware:INSTall?` | `<idle\|busy\|done\|failed>,<stock\|freehds>,<percent>,<message, or why none can start now, or ->` |
| `:SYSTem:GATEware:AUTO ON\|OFF` | Whether a stored image is installed without being asked for ([gateware.md](gateware.md#by-itself)); kept in the data flash at once, `-200` if it couldn't be written. `INST STOC` and `KEEP`, `REStore`, `BEGin` turn it off, `INST FREE` and storing another image on |
| `:SYSTem:GATEware:AUTO?` | `<1\|0>,<what it waits for or ended with, or ->` |

While an install runs the other writing commands here, `CRC` and `RELoad` are refused.

Jobs run in the main loop while the scope works on; one at a time. `KEEP`, `REStore` and `BEGin` need USB or a cell above 3750 mV.

## Screenshots in flash

`src/shots_scpi.c`: the shots the Save key stored (user guide, [Screenshots](user-guide.md#screenshots); format and map:
[internals.md](internals.md#screenshots)). A key press is `:SYSTem:KEY SAVE` (or `:KEY 10`). The picture is the same as `DISP:DATA? PNG` gives (grid and traces in), taken at the key press;
Binary replies cross the UART as base64 and reach a BLE host decoded ([Over BLE](#over-ble-usart0)).

| Command | Reply / effect |
|---|---|
| `:SAVe:SHOT:CLEar` | Erases every slot, polled (about 5 s, no stall); `-200` while a save or a read is going |
| `:SAVe:SHOT:SINGle ON\|OFF`, `?` | Trigger > Save on Single: a shot of each Single capture that completes, 0.7 s after it ([user guide](user-guide.md#screenshots)); kept over power-off |
| `MMEM:CAT? "<folder>"[,<start>]` | OpenOSC's listing (replaces `:SAVe:SHOT:LIST?` and `DATA?`, retired 2026-12-03: one dialect): `total,count,"SHOTnnnn.PNG",bytes,...` oldest first, 10 a page from `start`, named as on the USB drive (`nnnn` the sequence number). SCREENSHOTS holds the shots; LOGS, CAPTURES, DECODE and FRA are empty; another name `-257` |
| `MMEM:DATA? "SCREENSHOTS/<name>"` | That shot's PNG as an IEEE block, after its CRC-32 is checked against the slot's header (`-200`, reply `error`, when it fails or a save or Clear holds the slot); `-256` for a name not in the list, `-257` for another folder |
| `:SAVe:SHOT:STATus?` | `state=idle\|erasing\|saving\|clearing\|nochip,count,keep=20,slots=21,next,ready,seq,last=none\|ok\|failed,hold_ms` (the last frozen time), `prep_ms`, `max_poll_us` (the longest save step), `saves`, `fails` |

## Reference waveforms

`src/refs_app.c`: R1-R4 of Settings > Reference (user guide, [Reference waveforms](user-guide.md#reference-waveforms); storage:
[internals.md](internals.md#reference-waveforms)). OpenOSC has none, so the names are ours, after Rigol's `:REFerence`. `<n>` is
1-4 (1 when left out); `-221` for what the state doesn't allow, `-200` when the data flash refuses.

| Command | Reply / effect |
|---|---|
| `:REFerence:SOURce CHANnel1\|CHANnel2` | The channel the menu's Save and `SAVE` without a channel take; query `CHAN1`/`CHAN2` (kept in the settings) |
| `:REFerence:STATe?` | `<signature>,<held>,<shown>,<follow>`: the signature changes with every save or clear (a host keeping copies re-reads `DATA?` and `SETup?` only then); the others are masks, bit n-1 for R`<n>` (held: holds a trace; shown: as `DISPlay?`), e.g. `7,3,1,2` |
| `:REFerence<n>:SAVE [CHANnel1\|CHANnel2]` | Stores the channel's screen trace as it is now in R`<n>` and shows it; `-221` with the channel off or while the slot's spare sector is still being erased (within about 30 ms of the last save to it) |
| `:REFerence<n>:FOLLow ON\|OFF\|1\|0` | Follow (drawn at its channel's V/div and position now) or Fixed (where it was seen); kept in the settings |
| `:REFerence<n>:CLEar` | Empties it (and hides it) |
| `:REFerence<n>:DISPlay ON\|OFF\|1\|0` | Shows or hides it (kept in the settings); `ON` on an empty one is `-221`. Query: `1` when shown and holding a trace |
| `:REFerence<n>:DATA?` | The 600 points as a block, as `:DEBug:WAVe:SCReen<n>?`: 300 columns of (max, min) int8 counts above the screen's centre, 25 a division, the position included; `-221` when empty |
| `:REFerence<n>:SETup?` | `CHAN1,<V/div at the tip>,<s/div>,<position, div>,<horizontal position, div>` as taken, e.g. `CHAN1,5.000e-01,2.000e-04,2.000e+00,0.000e+00`; `NONE` when empty. For one taken at a fine V/div its range's, the next coarser step: `DATA?`'s counts are 25 to a division of that |

## Clock

`src/clock_scpi.c` (`tests/test_clocksync.c`; how the time is kept: [internals.md](internals.md#clock)). OpenOSC has none:
SCPI-99's `:SYSTem:DATE`, `:TIME` and `:TZONe`, plus one of ours for the BLE bridge and host tools. Local time is UTC plus the
offset; changing the offset keeps UTC (set `:TZONe` before `:DATE` and `:TIME` by hand). Nothing is kept over power-off: the
host tools set it when they connect, and the bridge brings it back when the scope starts.

| Command | Reply / effect |
|---|---|
| `:SYSTem:DATE <year>,<month>,<day>`, `?` | The local date (2026-2105), the time of day kept (midnight when none was set); query `2026,12,3`, `0,0,0` while none is set |
| `:SYSTem:TIME <hour>,<minute>,<second>`, `?` | The local time of day; `-200` while no date is set; query `21,3,35` |
| `:SYSTem:TZONe <hours>[,<minutes>]`, `?` | The offset east of UTC, up to 14 h, the minutes with the hours' sign (`-5,0`, `5,30`, `-3,-30`); query alike |
| `:SYSTem:CLOCk:SYNC? [<utc>,<offset min>,<stamp>]` | The sync: the given time (UTC seconds, the offset in minutes east, and the UTC at which a host set it) is taken if its stamp is newer than the scope's; replies the scope's time after it, `<utc>,<offset min>,<stamp>` (`0,0,0` while none). Host tools send their time with now as the stamp; the bridge its own with its stamp ([bridge-ota.md](bridge-ota.md#clock)) |

## Over BLE (USART0)

Every command the main image accepts over USB works on USART0 too, so with the cable unplugged `tools/host/oscm.py
--ble ...` and `hds.py --ble ...` do what they do over USB (`src/uart_scpi.c`, `tests/test_uart_scpi.c`).

- *Lines.* `\n` ends a line, `\r` is ignored, up to 256 characters. The main loop runs one line at a time through the
  same tables as USB and sends the reply before taking the next. A line that is too long, arrives with the ring full
  or after a receive error is dropped whole and queues `-363` (`:SYSTem:ERRor?`); its reply never comes. So binary
  data toward the scope (`SOUR:ARB:DATA`'s block) is USB only ([Arbitrary waveform](#arbitrary-waveform)).
- *Replies.* Text replies end in `\r\n`, as the loader and stock's UART. `LOG?` (exactly that line: the log's waiting
  lines, then `LOG END`) and `:SYSTem:LOADer` alone on a line (no reply, into the loader over UART) are caught before
  the tables. A `:SYSTem:LOADer` joined to other commands with `;` is not supported.
- *Binary replies.* On the UART a reply with a binary block, a part sent by pointer (screenshot, waveform and header,
  `:DEBug:LOG?`), a streamed one, or a control character other than CR, LF and TAB (`:DEBug:STATus?`) goes out as one
  line `B64 <base64>\r\n`: standard padded base64 of exactly the bytes USB would carry, including the `\n` after a block.
  So every reply is one line whatever its bytes, which the bridge's line-end logic needs. **A BLE host sees the raw
  bytes, as over USB**: the bridge decodes the line since 2026-12-11 ([bridge-ota.md](bridge-ota.md#binary-replies-built-2026-12-11-host-tested-not-yet-run-on-the-scope)),
  so `#<d><len><data>\n` and `DISP:DATA? PNG`'s bare PNG arrive as USB gives them. An older bridge passes the line on, and
  `tools/host/hds25s_ble.py` decodes it. Bytes lost on the way end the decoded reply early (the host reading a block
  times out); the next reply is whole. UTF-8 text such as `2kΩ` stays text, and text replies keep their `\r\n`.
- *Link rate* (`src/uart_baud.h`, `uart_rx.c`, `uart_dma.c`). One fixed rate, `UART_LINK_BAUD` = 1,500,000 8N1 (460800 until 2026-12-03, loader V13), set at start-up by the
  main image and the loader, the same as the bridge's (`bridge/main/link_baud.h`; `tools/check_layout.py` compares
  the two). No negotiation, no fall-back: the pair is built and updated together (before 2026-11-30 it was 115200; a scope and a
  bridge of different generations do not talk). BAUD register at PCLK2 = 120 MHz: `0x50` (exact); the C3 side divides its 40 MHz XTAL
  (-0.08 %, ESP-IDF knowledge). Its 128-byte hardware FIFO interrupts at 32 bytes, not ESP-IDF's 120 (0.64 ms before an overrun). Reception is DMA0 channel 4 (USART0_RX, User Manual 10.3), circular, at the highest software
  priority so the LCD flush on channel 0 cannot starve it, into a 2 KB RAM ring (13.6 ms at 1.5 Mbaud; the bridge sends at the radio's pace) that the
  main loop drains by reading the channel's remaining-count register: no interrupt per byte, so the USART's one-byte buffer
  never waits on the CPU (a byte is 6.7 us). 2 KB covers a frame drawn (about 7 ms) or an
  Auto Setup step. It does not cover a flash erase in the loader (45 ms typical, 800 ms worst) nor the loader-slot write after boot
  (1-2 s): the host sends nothing then, and a line lost to it is sent again. Transmit is DMA0 channel 3 (USART0_TX) from a 1,024-byte ring
  (6.8 ms), in chunks of at most 256 bytes, one transmission-complete interrupt a chunk (2026-12-03; before, an interrupt a byte,
  which at 4 Mbaud would take 10-15 % of the CPU). `:SYSTem:UART:BAUD?` (this link only, alone on its line) answers
  `<rate>,<bytes received>,<framing or noise events>,<overrun events or ring laps suspected>,<XOFF pauses>,<longest pause ms>,<pauses ended
  by the timeout>`: a damaged byte drops its line whole, and the counters say whether the rate is too high. The error flags are sticky
  (cleared by reading STAT0 and then DATA, GD32F30x User Manual Rev 3.4 p. 457, and DATA is read by the DMA), so an event is counted
  once, not at every poll that still sees the flag: the poll reads STAT0 before the DMA count, and a flag seen again with no byte
  stored in between is the same event (`uart_rx.h`; before 2026-11-30's fix 192 received bytes showed 41,771 flags). `cmake
  -DUART_BAUD=<rate>` builds another rate (both ends, with the bridge built `-DLINK_BAUD=` the same).
- *Flow control (bridge to scope).* The bridge's radio carries less than the line (150 kB/s at 1.5 Mbaud; the radio about 20-45 kB/s), so the bridge holds the scope back with in-band XON/XOFF: **XOFF (0x13) when its UART FIFO passes a high-water mark,
  XON (0x11) below a low one** (`bridge/main/flow.h`: high = FIFO size minus the larger of 6 KB and 1/8, low = a quarter of high, at least 1 KB; 128 KB:
  114,688 and 28,672 bytes; 16 KB: 10,240 and 2,560). Neither byte is ever part of a command or of base64 or text replies (the replies are
  printable or CR LF, `LOG?`'s lines too; binary goes as base64), so the receive path takes them out of the stream before the line ring sees
  them (`uart_rx.c`, in the loader too); they work anywhere in a line. At XOFF no new transmit chunk starts (`uart_scpi.c`
  `uart_scpi_tx_peek`: the 1,024-byte TX ring stays queued, the chunk in flight goes on: 256 bytes at most, inside the bridge's
  6 KB or more of headroom), at XON the main loop starts it again. The bridge repeats XOFF every 250 ms while it holds the scope, and after 20 ms if its FIFO rose 1 KB past the last XOFF (one not heard: 250 ms are 37 KB at 1.5 Mbaud), and XON twice, 250 ms
  apart, after it lets go, and **a pause that gets no XOFF for 1 s ends by itself** (`UART_FLOW_TIMEOUT_MS`, counted in the last field of
  `:SYSTem:UART:BAUD?`), so a lost XON, or a bridge that reset, cannot hang the scope. The bridge sends flow bytes only after its FIFO
  first passed the high mark: a short reply (the bridge's own `*IDN?` self-test, every ordinary command) never meets one, so a
  scope or bridge image that doesn't know them is not disturbed by them. What can still arrive after XOFF is the scope's main-loop
  pass before it sees the byte (a screenshot's passes are a few ms; 10 ms is 1.5 KB) plus whatever the bridge's own TX had queued
  ahead of the XOFF (0.25 KB), which the 6 KB of headroom and the bridge's 8 KB driver ring cover many times over. The loader sends
  replies of at most 130 bytes, one per command and only after the host's command, so it neither pauses nor needs to: it only drops the
  bytes. Host-tested against the bridge's real `flow.h`/`fifo.h` on a model of the wire and a slow radio: `tests/test_flow_link.c`.
- *Timing.* `DISP:DATA? PNG` is a PNG of 2-10 KB now (13,000 base64 characters at most: 0.09 s of line at 1.5 Mbaud, about 0.9 s over BLE (radio-bound; measured with base64 over the radio, which the bridge has decoded since 2026-12-11);
  it took 18 s as 153,608 bytes of RGB565 at 115200) and holds USB and screen redraws off meanwhile; `:DEBug:STATus?` 0.2 s; a two-channel record (16 KB) 0.34-0.42 s over BLE, `WAV:VIEW?` 39 ms (CH1) or 64 ms (both) (2026-12-03, 1.5 Mbaud).
- *Flash stalls.* Settings writes and loader-slot writes stall the CPU up to 800 ms and the scope has no flow control toward
  the bridge (only the bridge can pause the scope), so bytes arriving meanwhile are lost (a command goes unanswered, and the host asks again). Send nothing for
  about 12 s after `:SYSTem:LOADer:UPDate` or the 5 s after boot at which the loader update runs.

Checked on the scope on battery: `*IDN?`, `:SYSTem:LOADer:SLOTs?`, scope queries, `LOG?`, `:KEY`, `:DEBug:STATus?`,
the deep record, and (at 115200 baud, as RGB565) five `DISP:DATA? PNG` in a row (18.0-18.1 s each, no loss) with the fixed bridge image (the
scope-off check needs the line low for 1 ms: `docs/bridge-ota.md`). How the link is built (rings,
RAM, pacing): [internals.md](internals.md#scpi-over-usart0).

## Modbus diagnostics (HDS242S V12)

FreeHDS extension `:DECode:MODBus:DIAGnostic:`, abbreviated `DEC:MODB:DIAG:`. Use the same commands
over USB and USART/BLE. Select `DEC:PROT MODBUS` first. Diagnostics shares the normal decoder's records.
No new capture is made by a query. Times are active session time unless marked as durations.

| Suffix | Function or response, fields in wire order |
|---|---|
| `STAT 1`, `STAT 0`, `STAT?` | Start/resume, stop retaining results, or query OFF/RUN/WAIT/HOLD/CONFIG/STOPPED |
| `HOLD 0\|1`, `HOLD?` | Resume or freeze statistics, query 0/1 |
| `SHOW 0\|1`, `SHOW?` | Close/open Diagnostics on the scope as from the menu, query 0/1 |
| `RES`, `BASE` | Reset and start, or snapshot current readings for comparison |
| `SUMM?` | frames,valid,crc,uart,exceptions,cut,devices,pairs |
| `LIST?` | Comma-separated confirmed device IDs, or NONE |
| `DEV? id` | id,frames,valid,crc,checked,exceptions,requests,replies,uncertain,first_ms,last_ms |
| `TIM? id` | pairs,min_us,avg_us,max_us,last_us. No pairs gives NA for times |
| `ERR? first,count` | Newest first, ms,flags,length,received_crc,calculated_crc,offset,quantity,b0,...,b7. Byte preview zero-padded. CRC unavailable for cut/short/overflow, quantity 0 if no request range |
| `MAP? id,HOLD\|INPUT,first,count` | id,input,offset,value,previous,min,max,reads,changes,last_read_us,source,write,baseline,write_source. Input 0 holding, 1 input. NA for absent reads/baseline. Ignore write when write_source is - |
| `TYPE`, `FORM`, `CHANG` | Display settings 0/1 holding/input, 0/1/2 unsigned/signed/hex, 0/1 all/changed. Each accepts an integer or a query |

Page start is a zero-based row index after selecting the device and register type. Request 1–8 rows.
Replies use decimal numbers, commas between fields and semicolons between rows, or NONE. Advance by
the number actually received. Pages may be short to fit the shared 512-byte buffer. HOLD before paging
for a stable snapshot. Display settings do not affect exported data.

Error flags are additive. 1 CRC mismatch, 2 cut, 4 framing, 8 parity, 16 internal gap, 32 short, 64
length/address, 128 exception, 256 unknown function, 512 overflow. CRC and UART flags can coexist.
A short frame can also carry the decoder's synthetic framing marker. CRC failures do not confirm IDs.
