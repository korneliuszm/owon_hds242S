# Internals

How the firmware does what the [user guide](user-guide.md) describes, with the measurements behind it. Research on
the stock firmware is in [re/](re/) (FPGA register map in [re/fpga-registers.md](re/fpga-registers.md), firmware
analysis, bring-up notes) and [hardware/](hardware/) (board, debug access, backups). Register names such as `1C` are
FPGA register numbers in hex.

## Mode switching versus stock

`src/modes.c` switches the screens: a Mode tap switches scope and meter (generator to scope) at the key's release, a hold
opens the generator (from it the meter), and `SYST:MODE SCOP|DMM|GEN` picks one (OpenOSC's names; stock's
`:MODe OSC|DMM|AG` is gone). It boots into the screen last shown (`BOOT_MODE` in `src/main.c`
without stored settings). Each switch leaves one screen, then enters the next. What stock does, from its `:MODe`
handler (`0801C3A8`, mode byte `20001C70`) and Mode-key paths (`0803515E`, `0803D74E`):

| Switch | Stock | Ours |
|---|---|---|
| Leaving the scope | Acquisition stopped (`0801050C(1)`): PB9 high, Play/Pause light off (red) | The same (`0x2D` = 1); the run state is kept for the return; the light then follows the new screen's pattern (`led.c`) |
| Entering the scope | Acquisition running (`0801050C(0)`), USART1 RX interrupt off | Both front ends, trigger and levels rewritten, then the run state it had (stock: always Run); stopped, the screen's window over the kept record |
| Entering the meter | RX interrupt on; U15 started (`0xAA` bit 0, 500 ms, `EE`, volts: `08019C08(1)`) only if its 300 s keep-alive (`200003C0`, set by `0803F5C4`) has run out | The same, then the last function used (current too if it was selected on leaving; never from the stored setting at boot); the trend restarts |
| Leaving the meter | Keep-alive reloaded (`0803516C`); nothing sent to U15 | Volts first (no shunt across the leads behind another screen), RX interrupt off, keep-alive from now |
| Outside the meter | `0xAA` bit 0 cleared once the keep-alive is over (`08035A78`, from the loop `0801834C`) | The same (`meter_poll` in every mode) |
| Generator | Output left as it is by every switch | The same |

## Scope setup and calibration

Owon's FPGA bitstream stays in place and does the work, as under the stock firmware: it acquires, draws the graticule
and the trace into the waveform area (x 10-311, y 19-220), which our frame leaves at pixel value 0. `scope_init()`
(`src/scope.c`, through `src/scope_hw_stock.c`) writes the FPGA setup the stock boot writes for CH1 at stock's saved
settings (1 ms/div, CH1 1 V/div DC, trigger CH1 rising 480 mV auto), in the same order and with the same 220 values
(`tools/scope_boot_check.py` compares them with the stock boot logged over SWD). It leaves out the generator's table
and DACs (output stays off), and does not touch U15 or the meter pins.

**The scope backend** (since 2026-12-18, [gateware-firmware.md](gateware-firmware.md) step 1). `scope.c` keeps what any
gateware shares: the settings and their limits, the run state, the horizontal position, trigger levels in microvolts,
and the front end's values from the calibration record (`scope_fe_*` in `scope_priv.h`, in stock's register units, which
our gateware takes as they are). Every FPGA access of the scope is a backend's: a `const struct scope_hw` of calls named
by what changed (`scope_hw.h`), chosen once in `scope_init` by `scope_hw_choose` (`scope_hw.c`), which reads `00`, `04`
and `49` first, in that order (`gateware.c` asks the same function). Owon's gateware gets `scope_hw_stock.c` (stock's
writes, the measurements, the screen readout and the record read, as before); ours (`FH`, `DS`, ready) gets
`scope_hw_fh.c` (step 3, below), so stock's backend never runs on ours, whose capture, readout, trace and scaling
registers take any write, locked or not. The table costs one indirection a call: 488 B of fast flash, regtrace's FPGA
traces unchanged.

**Our gateware's backend** (`scope_hw_fh.c`, [gateware-firmware.md](gateware-firmware.md) step 3; not yet run on a
unit). It unlocks the map's version, opens the ADC, front-end and attenuator groups (the generator's bit as it found
it), and writes the front end from the same `scope_fe_*` values. The record uses the whole memory
(gateware-firmware.md "Record length"), its limits the backend's; the FPGA draws the traces from it at the measured trigger (`ACQ_SUB`, `ACQ_FRAC`) on x 160 - h,
each record's pass drawn before the next capture starts. Peak detect from a divider of 2 up (at 1 every sample is
kept), one value pair (max, min) a point. Only an attenuator line that changes is written, the capture stopping until
it has moved and settled 100 ms; before a hand-over to the loader the lock is shut. Measurements and counters read 0
until step 5.

Calibration comes from the unit's own record in MCU flash (`0x0807D800`, read only): front-end trims, position DAC,
interleave offset and clip limits, `0xD0`. The trigger-delay shift (`22`/`24`) uses the values stock wrote on this
unit, because its lookup in the record is not decoded yet; the log says so at boot.

**Scope screen details** (`src/scope_ui.c` fills `src/ui/scope_screen.c`):

- Measurement strip: the Measure menu's items from the FPGA's registers through `oscfmt_measure_value` (the numbers the
  SCPI replies carry).
- Vertical position: +-4 div in counts (25 per division), written as stock's position change (`37`/`38`, `29`,
  `50`/`51` from the record's DAC line, `B2`-`B7`, trigger levels). Stopped, stock's stored record would not move with it
  (its display shift `6E`/`6F` is not decoded), so the item is muted; ours moves ([gateware-firmware.md](gateware-firmware.md#stopped-zoom-and-move)).
- Cursors: time cursors run from the grid's first line to its last (columns 0-300, 25 per division, 150 on the centre
  line at x 160; centre row 119, both read back on the scope); times use the timebase the trace is drawn at (under stock's gateware the record's own).
- Rise and fall time: the FPGA's 10-90 % counts with stock's levels (`F2`/`F3`), checked with the owner's
  bench script `loopcheck.py edges`.

## Vertical ranges and the attenuator relays

Stock's ten ranges, 10 mV to 10 V per division at the BNC (`CHAN1:SCAL` picks the nearest of them), for both
channels; with a probe 10X, 100X or 1000X only the names at the tip change. A step rewrites, in stock's order
(`scope_hw_stock.c` `fe_apply`, from `080235C8` and the sweeps in `out/firmware/sweep-vdiv.txt`): the trims `59`/`5A` from the record
(+0x280, +0x2A0), the attenuator and gain `2A`/`58`, the channel position `37`/`38`/`29`, the position DAC `50`/`51`
(two record points per range, +0x200 and +0x240) with `B2`-`B7`, and the trigger thresholds `33`-`36`.

`2A` bit 0 (CH1) or 1 (CH2) is set from 500 mV up. Stock brackets every change of it, and of nothing else we know,
with a pulse on `AE` and `7F` (`08015E1C`): both 1 right after the trims, 100 ms of waiting, then `2A` and `58`, and
both 0 again 400 ms after that from its main loop (501 ms after the first write, emulated: the same at every
range). Ours does the same only when `2A` changes (200 mV <-> 500 mV: 50 of the 90 ordered pairs of ranges), so the
other steps are as they were before the lower ranges existed: the call blocks the 100 ms (the watchdog fed), and
`scope_relay_poll`, called from `modes_poll` in every screen, ends the pulse. It is never left
on: one still running when the loader is requested is ended first. Stock rewrites the trims, `37`-`38`, `29`, `50` and the levels twice per change and does not write `59`
for a CH2 step in two-channel mode; ours writes each once and both trims, with the same values.

**Whether the relays latch is open; they follow the FPGA's line** (HDS242S, 2026-12-19: our gateware loaded at 500 mV/div with that line left low
read about ten times too much, and stock loaded again read right). So after every load of the FPGA the firmware must set the lines for the stored
ranges: stock's backend by writing `2A`, ours in `fh_settled`. What was seen before (2026-12-02, the owner's bench script `vdivcheck.py` on both channels and a power cycle): after a 200 mV <-> 500 mV
step both positions hold once `AE`/`7F` are back at 0 (seven steps each way, the amplitude right from 1 s on), and they click at
that step only (the owner, by ear). CH2 left at 200 mV/div with CH1 at 1 V/div (so `2A` = 1, what `scope_init` writes, and
no pulse at boot) read the same 1 Vpp before and after a power-off (4.96 and 4.92 div): its relay kept the low position with no
power. So the boot needs no pulse as long as the stored ranges are what the relays were left in, which the settings written at
power-off ensure; a different stored `2A` is pulsed at once when the settings are applied.
**This doesn't prove it:** stock's gateware traced on 2026-12-17 ([gateware-tracing.md](gateware-tracing.md)) gives `AE`/`7F` no
ball at the relays, and `2A` is a level that stays. A relay held by that level would have done the same in both checks, as CH2 was in the
low position. To settle it: read the relays' marking, or compare the supply current at 200 and 500 mV/div.

**A V/div change while stopped rescales the stored record**, as stock's `08023090` does: the stopped window is rewritten
(`scope_deep_restore`) with the display gain `6C`/`6D` = 0x400 x the V/div at the stop / the V/div now (0xFFFF at most),
`6E`/`6F` = the position and `70`/`71` = minus it, then `11` = 1. The FPGA draws (sample + `70`) x gain / 0x400 + `6E`, so
the trace scales about its position (checked 2026-12-02: a 1 Vpp sine at +1 div, 200 -> 500 mV/div, went from 5 to 2 div
and stayed at +1 div; without the shifts it scaled about the centre). The measurements, the record measurement, the
waveform replies and a reference save convert the stored counts with the V/div at the stop (`rec_range` in
`struct scope_channel`; the FPGA's measurement registers read the stored counts unscaled); the cursors measure the screen,
so they use the V/div now (`uv` there; under our gateware it may lie between the ranges, [gateware-firmware.md](gateware-firmware.md#fine-vdiv)). Run writes the gain back to 0x400. Rolling, a V/div change restarts the acquisition 300 ms
later, as stock (`080236B0`), so the screen holds no samples taken at the old V/div.

**The trigger level is kept in microvolts**, as stock keeps it (`20001C70` + 0x58: 480000 at boot, 2800 for 3 mV
asked at 10 mV/div): whole counts, so 0.4 mV a count at 10 mV/div, 2.80 mV for 7 counts. A range change converts it to
the new range's counts and clamps those at +-4 division, without touching the level, so going back restores it. Its
reply text is stock's three significant digits (`oscfmt_level`). `cal_trig` takes microvolts for that reason.

## Timebases

`src/timebase.c` (hardware-free, `tests/test_timebase.c`): stock's steps from 5 ns to 10 s per division (29; its
20 s-1000 s are dropped: a screen at 10 s/div already takes 2 minutes), with its names (`5.0ns`, `20us`, `1.0ms`,
`10s`) and sample-rate strings (`250MSa/s` ... `500KSa/s` ... `50Sa/s`). A settings record from 0.10 holding 20 s
or slower loads as 10 s with the position at 0. The divider (`12`/`13`) is stock's as logged; the window (`1C`,
`1E`, `20`, `25`) follows from the rate: 12 divisions over 300 columns, centred on the 8K record, which reproduces
stock's emulated sweep. 2 us/div and faster run at 250 MS/s (`14` = 2) with CH1 alone, 125 MS/s with two (500 ns with
two channels is 2.5 samples a column: `1E` = 3, as stock's emulated writes). From 100 ms the roll flag (`26`) is set
and `1C` = `7CF`, as stock's emulated sweep shows; the screen readout is unchanged there (stock reads the roll
position `3F`, not modelled). The trigger delay (`22`-`24`) comes from the record per timebase (`cal.c`); stock's
values on this unit are the fallback. On the scope, stock's window registers at 5 ns, 200 ns and 2 us differed from
the emulator in ways no screen could use (`1E` = `7FFFFFFF` at 5 ns); we use the emulator's.

**Checked on the scope, every timebase** (the owner's bench script `tbcheck.py`, Gen Out cabled to each channel, both channels
and CH1 alone, 2026-12-02): triggered (5 ns-50 ms), a sine's period on the screen within 2 % of 25 / (f x s/div)
columns and its frequency in the record within 0.5 %; a pulse's edge on the screen at the centre (at +2 and -3
divisions of `TIM:OFFS`, there) within 3 columns, or 0.3 samples where a column is less, and the record's t = 0
on it within 2 columns or 1.5 samples; rolling (100 ms-10 s), a square's period in columns, or at 10 s a timed
step's width. The footer's former `EMU` tag (values only from the emulator) is gone with that.

**The trigger's sample in the record** (`scope_window`, `WAV:PRE`'s x origin): `len - post` (`1A` less
`17`), less the trigger path's latency (28 ns; 45 ns at 250 MS/s), plus the fine delay `24` taken as 8 bits: when
`cal.c` makes it negative (5 ns-100 ns, depending on the position) the FPGA puts the trigger up to 255 samples later,
-6 giving 250 (fitted on 66 positions within half a sample). With `24` that large the record's first ~190 samples
are from before this capture (older samples, then a flat stretch); the screen and the rest of the record are right.
Stopped, it is the capture's position that counts, not a pan's. The position is `tref_col` (Timebase > Trig point: 120,
0 or -120 columns) plus a time: only the time is rescaled when the timebase changes (`hoff_recompute`), except in a stopped zoom of our gateware, which keeps the screen's middle: `scope_set_timebase` then moves the time by the reference's columns at the two timebases (owner, 2026-12-20). `TIM:OFFS` is in seconds at 25 columns a
division (0.10 used 30, which moved the trace 1.2 times as far).

**Fast timebases, screen readout and frequency** (checked on the scope with a 40 MHz sine, 2026-11-30). The display is
right at 5 ns to 100 ns: 4.8 periods in 12 divisions at 10 ns, 48 at 100 ns. At 100 ns/div and faster (`20` = 300) the
FPGA's screen readout is 300 values, one per column, and the other 300 reads repeat them; read as 300 (max, min) pairs
that shows half the columns, which is the "2x" seen with `deepcheck.screen` and a host taking 600 values over 12
divisions. `scope_read_screen` sends each value twice, so the reply is 300 pairs at every timebase. Column 0 is record
sample `1C` + `22` + 4 at 100 ns (exact; `1C` + `22` + 7 x `1E` - 5 from 200 ns); 50 ns and faster have no such rule, the trigger places them
([below](#deep-read-and-decode-alignment); the phase of column 0 mod one period was 3.5, 4.6, 0.6 and 1.6 samples at 50, 20, 10 and 5 ns, no simple rule). The
counter (`D4`, `DE`) counts the interpolated data at 100 ns and faster: the measurement's rate is the sample rate times
`25` (our box read 8 MHz for 40 MHz at 20 ns without it), and the pair read at 5-200 ns flickers between two values
(periods and span are read at different moments). So `scope_measure` also reads the screen's period (`screenfreq.c`:
rising crossings of the middle with hysteresis, streamed from the readout while running, up to 2 us/div, one value per
column from 4.5 columns a period, pairs from 8) and `oscfmt` shows the screen's frequency where the counter's differs
by more than 15 %. The counter was exact at 1 us and 5 us (40.00 MHz); stock's cap (30 MHz) is gone
(2026-12-12): the count comes from samples, so an alias reads low and no cap catches it. Only more than one period in two
samples is refused, which can't have been counted. The gate counter, shown whenever it counts, never had a cap.
At 200 ns/div the screen's period needs 8 columns (15 MHz): a crossing count under about 4 columns aliases (a 40 MHz
sine, 3.1 columns, read 4-5), so a signal above 25 MHz there is left to the counter, which flickers at 5-500 ns/div
(`freqrep.py`; 30 MHz at 200 ns/div was steady, at 500 ns/div 12 of 30 reads were off: see "Interleave correction", counter flicker).

## Horizontal position

`TIM:OFFS` and Timebase > Position (`src/timebase.c`, `src/scope.c`): the trigger point moves left
(positive) or right of the screen centre in columns, 25 per division, 0.04 div each. The formulas are stock's
(`re/horizontal-position.md`, from its app emulated) and `tests/test_timebase.c` checks them against its writes
(`tests/hpos_cases.h`, `tools/gen_hpos_cases.py`: running pre/post-trigger counts `15`/`17` and `22`/`24` at every
timebase from 5 ns to 50 ms, 8K and 4K, one and two channels, and the limits and stopped pans). Running, the offset
changes only `15`/`17` (and `24` at 5-50 ns, where a column is a fraction of a sample); the screen window stays.
Limits: half a record right of the centre (-8 div at 1 ms) to 5 M samples of trigger delay left of it; past one the
value is clamped and `TIM:OFFS` fails (`-222`), the limit kept. The offset is kept as a time: a
timebase change recomputes the columns (truncated, clamped), going back restores them. Stopped, it pans the stored
record at the timebase it was taken at: `1C`, `60`/`61` (the columns without data stay blank), then `11` = 1; this
needs a whole sample or more per column (100 ns and slower) and limits the centre to the record (+-8 div at 1 ms). At
5-50 ns, after a timebase change while stopped, and in roll the stored offset waits for Run. Rolling (100 ms/div and
slower: our `26` follows the timebase, stock's also needs Auto) the offset is ignored as stock: the query gives the
value last stored (50 columns on entering), keys and the menu do nothing, no trigger marker; the pre-roll offset
returns when the roll ends. Ours pans and zooms a stopped record at every timebase ([gateware-firmware.md](gateware-firmware.md#stopped-zoom-and-move)). *Not checked on the scope yet* (`re/horizontal-position.md`, "Checks on the scope");
nominal samples per column are used, as stock's own at 5 ns, 200 ns and 2 us read differently on the scope.

**The edge at 50 ns/div** (2026-12-19): under stock's gateware an HDS242S showed the trigger crossing 1.22, 1.22
and 1.27 columns early in `tools/viewcheck.py` (limit 1.0; a 1X probe on Gen Out), all other timebases passing; the HDS25S
stayed within 0.6 (2026-12-03, a cable). What the registers say:

- A column is 2 ns there and a sample 4 ns (250 MS/s), so this is 2.4-2.5 ns: 0.6 of a sample, 0.3 of the FPGA's 8 ns clock.
- Our registers leave no remainder: `15` x columns per sample + `24` + offset is the same number for every offset at
  5-50 ns/div, so the even rounding of `15` is made good in `24`. They are stock's own writes (`tests/hpos_cases.h`).
- `22`, from the unit's record, moves the window in whole samples (*likely*), 2 columns here, so a record can be up to a
  column out at best; only `24`'s part from the record is finer (0 at 20 and 50 ns on the HDS25S).
- Stock's trigger compares samples (*likely*). If it doesn't interpolate, the crossing lies 0-4 ns before the trigger's
  sample: 0-2 columns early, and the same in every run, as the generator runs on the ADC's clock. That gives the sign,
  the size and the steadiness, but not why 20 ns/div passed (under 0.8 ns) with the same edge: the two differ by 1.6-3.3 ns,
  less than a sample, so a delay of its own per timebase is in it too.
- A 1X probe's slow edge alone moves nothing: the trigger and the view see the same samples. It turns a level error into
  time (a count, 7.5 mV, is 0.3 ns on a 30 ns edge of 0.8 V), far too little for 2.5 ns.

**Measured** (`tools/viewcheck.py --edge`, HDS242S, 1X probe, stock's gateware, 2026-12-19): over the trigger level the crossing
moves from -3.6 to +0.2 ns at 50 ns/div, a span of 3.9 ns on the rising edge and 4.0 on the falling one; 1.7-1.9 ns
wide at 20 ns/div, centred on 0; over the position it stays within 0.25 ns. So stock's trigger is *likely* taken at a 4 ns
sample, and at 50 ns/div a crossing 0-2 columns early is stock's own: `viewcheck.py` allows 2.2 there, one column elsewhere.

**Under our gateware** the same runs (2026-12-19) showed two faults of the firmware's `WAV:VIEW?`, none of the trigger or of the
trace on the screen. Its time axis counted the trigger at column 150, while ours is drawn at the centre of column 148 (x 160):
2 columns early, 1.6 ns at 20 ns/div and 4 ns at 50; from 100 ns/div on up to a column and a half. And a view asked for before the new
record's pass was on the screen, which is most of the time while running, repeated each sample over its columns instead
of drawing the line between two: the crossing read 0-4 ns late, changing with the level and from one view to the next. Both are
fixed: the backend gives the trigger's column and the column's time (`struct scope_window`), and the record is read exactly as the
gateware spans its columns (in simulation, `test_gw_scpi` `view_axis`: equal byte for byte, the crossing within 0.3 column at 20-100 ns/div).
`viewcheck.py` allows ours one column everywhere. Rerun with `--edge` on an HDS242S (1X probe, 2026-12-21): over the position within
0.13 column at 20, 50 and 100 ns/div; over the level -0.58 to +1.16 at 20 ns/div (+1.16, 0.93 ns late, at one level, +148 mV, on the
rising edge), -0.24 to +0.59 at 50 and -0.21 to +0.30 at 100. The 1.2 columns early at 50 ns/div are gone.

## Key events

`src/keyev.c` (hardware-free, `tests/test_keyev.c`). `keys.c` scans the matrix every 20 ms and reports the key down at
every scan, idle in between, so a release is seen; `keyev` turns that into events:

| Event | When | Used by |
|---|---|---|
| Press | the first scan that shows the key | every key: a tap acts here, at once (no wait to tell it from a hold) |
| Hold | a key other than an arrow down 1 s | F1-F4 and Play: one more action after the tap, which it takes back |
| Repeat | an arrow down 0.4 s, then every 80 ms | the arrows: the same step again, doubling every 4 repeats (1, 2, 4, 8, 16, then 25 = a division) |
| Release | the key not seen for 30 ms (one missed scan is not a release), or another key | nothing yet; ends hold and repeat |

The hold takes back what its tap changed (F1 and F2's channel change, F3's sweep step, F4's cursor line, Play's
Run/Stop) before doing its own work (`scope_keys.c` `sk_hold`). `:SYSTem:KEY <name>[,<ms>]` and `:KEY <n>[,<ms>]` press
a key through this path (`-200` while the last injected press is still down).

## Auto Setup

`src/autoset.c`, host-tested on a synthetic signal (`tests/test_autoset.c`). It runs the sweep in Auto first (a Normal
or Single sweep without a trigger measures nothing), then rounds of: wait for a fresh acquisition (the window's time
twice over, 0.3-2.5 s), read max, min and frequency of each channel that is on, pick V/div, pick the timebase, apply. Where no channel shows a signal, it looks on at the user's V/div, through the survey below and then at the timebase the user had, but at least 1 ms/div (the owner's HDS242S missed 1 kHz from 5 ns/div, 2026-12-25; a square wave from 42 Hz up shows an edge there; a signal of a few mV found only then has its frequency from the counter at that timebase, so stock's image names 35 MHz and faster wrongly); then it drops the channels that are on to 50 mV and 10 mV/div at that timebase, and measures again after 1.8 s (a look at 1 ms/div still showed the old range's max and min after 300 ms; two extra rounds, at most one relay change per channel each); only then "no signal", restoring V/div, timebase and sweep (the trigger level goes to 0 V). A channel the search found empty goes back to the range it started on once another shows a signal.
For each channel the V/div is the smallest step (10 mV-10 V at the BNC, named at the probe tip) that shows the
peak-peak in at most 6.4 of the 8 divisions and its top and bottom, with the channel's position added, at most 3.8 divisions
from the centre (a trace moved within a division of the edge still gets a division of room); a clipped reading
steps at least one range up, and a fine V/div gives way to a step (a cancel or no signal brings it back). The timebase is the 1-2-5 step nearest to 2.5 periods in the 12 divisions of the lead
channel's frequency, kept if the current one is within 15 % as good. It starts with a survey at 100 ns and 2 us/div:
the first screen period seen there (`screenfreq.c`) fixes the frequency, since one counter value at 1 ms/div can be an
alias that looks consistent (a 40 MHz signal read 416 Hz); a later reading within 25 % refines it. With no frequency to measure (below 2 Hz, noise, a
DC level), or a signal seen before that this timebase doesn't show, it tries 1 ms, 100 us, 10 ms, 10 us, 100 ms, 1 us in turn, and puts the timebase back if none works. It ends
when a round changes nothing (usually the third), after 8 rounds or 15 s: the trigger stays on the channel that was the source when Auto Setup started if it shows a signal (OpenOSC #22; else the larger
one by peak-peak), at the middle of its signal (AC: 0 V), the trigger point to the centre. That channel also decides the timebase. With no signal (under 5 counts, 0.2
div) V/div, timebase and sweep come back and the trigger level goes to 0 V. Progress shows in the same box and bar as the power-off box. A step across 200 mV / 500 mV
pulses the attenuator relay (below), at most once per channel and round.

## Interleave correction

One channel at 2 us/div and faster runs `14` = 2: the two halves of the MXT2088 (dual 8-bit, clocked at 125 MHz each,
data-align mode, the clock phase between them `D0`) alternate in the record, 250 MS/s. With CH2 on there is no
interleaving (125 MS/s each, `B2`/`B3` = 0). (CH2 alone also interleaves in stock, with `B2` = +9, `B3` = 0 and `59` = `5A`
+ 15: the mirror. Our firmware cannot turn CH1 off and will not be given a CH2-alone mode: decided against by the owner,
2026-11-30, since stock can do it with its own interleave correction on CH2. The interleave trims and Self calibration's
image step are CH1 only, permanently.) The halves differ a little, so a sine shows an image at fs/2 - f
(the gain difference over two, plus pi f x the timing skew) and a line at fs/2 = 125 MHz (half the offset difference);
the datasheet allows +-1.5 % FS gain and +-15 mV offset match.

**What stock does** (static, `fpga-registers.md`): the factory sets three things per unit, which we copy. `B3` (CH1
alone; `B2` with CH2 alone) is an offset correction for the second half, computed by `08023338` from two record words
(+0x4B0 at -75 counts position, +0x4B8 at +75, linear between; -9 and -9 here): a function of position only, not of
V/div, whole counts, with the clip limits `B4`-`B7` symmetric around it. `5A` is the second half's trim: CH1's per-range
value (`59`) plus one record word (+0x668, -15 here), also not per range. `D0` is the "clock phase" item of the factory
menu (`08011C10`): a signed byte, +-64, record +0x1EA (+0x12 here), written with the `D1` strobe.

**What it leaves** (loopback, 8 records a case, the owner's bench notes, `results/interleave.md`): a gain difference of 1.2-1.5 % on every
range from 10 mV to 500 mV (0.9 % at 1 V, 2.2 % at 2 V), an image of -42 to -44 dB; and an offset difference of
0.25-0.5 count. (The "125 MHz line at -44 dB" first seen at 100 kHz was this image at 125 MHz - f, not an offset.)

**What we add** (`src/ilv.c`, hardware-free, `tests/test_ilv.c`, `test_scope_ilv.c`): per CH1 range (10 mV-10 V) `db3`
(counts added to `B3`) and `d5a` (added to `5A`), and globally `d0` (added to the record's clock phase, +-8), set with
`:DEBug:ILV <range 0-9>,<db3>,<d5a>`, `:DEBug:ILV:D0` and `:DEBug:ILV:CLEar` (`scpi.md`), stored with the settings (`ilv`
at the end of the record: 112 bytes; a 48-byte record from before reads as zero trims; Restore defaults leaves them
alone; the first install by probe loses them). All zero is stock's registers (`scope_boot_check.py` 0 differences).
Measured on this unit, one step of `5A` is 0.13-0.15 % of gain on the half it acts on, linear, with no offset change;
one step of `B3` is 0.9 count of offset (and 0.025 % gain); a step of `D0` was 2.5 ps with no measurable effect. The
gain trims in `results/interleave.md` (`d5a` 8-14, by range) brought the image from -42..-44 dB to -62..-70 dB at
0.2 MHz. Trimming a unit: by hand with the owner's bench script `ilvcheck.py measure`, `steps`, `set` (the docstring and results file say how), or
by the firmware's own Self calibration below.

Not done, and why:

- **A software correction of the deep record** (offset and gain of one half, rounded to 8 bits) was built, tested on
  synthetic records and removed. After the `5A` trim the offset difference is 0.25 count, and a fractional offset under
  half a count rounds away on integer samples (`x - 0.25` rounds to `x`); a gain left of 0.05-0.15 % is 0.1 count on a
  60-count sine. On the loopback data it would have changed nothing measurable. It also needs to know which half is
  which, and that changes from record to record (below), so it was a per-record guess. The settings record keeps the
  bytes it used; since Self calibration those four bytes of each range hold its zero trims (`int16` per channel).
- **`B3`** has the whole-count step only: its 0.9 count a step is more than the 0.25-0.45 count to remove, so `db3` stays
  zero on this unit.
- What no trim can reach: the timing skew (`D0` showed no effect in its +-2 steps) and what the FPGA computes from raw
  samples, which sees only the register trims.

**Which record sample is which converter is not fixed** (loopback, 2026-11-30): the record starts at the trigger sample,
which is either half's, so with the same signal and settings the odd samples are one converter in a record and the
other in the next. At 0.2 MHz (a slow edge, so the trigger sample jitters by +-2) the gain difference read +1.45 % in
most records and -1.45 % in others, with the offset and skew flipping with it; the sine's position in the record (an
even number of samples from the generator's phase) predicted the sign in every record from 10 mV to 2 V/div. At 10 MHz
the trigger sample is the same every time, so the sign was steady within a range but differed from range to range. The
register trims act on the converter itself and need no parity; anything that averages odd-minus-even over records must
align them first (`ilvcheck.py` does).

**Counter flicker.** The frequency counter's (periods, span) pair is read at two moments and is far off in some reads
at fast timebases (30 MHz at 500 ns/div: 12 of 30 reads, the lowest 5.2 MHz). `scope_measure` keeps the reads of the last
second at the same settings (at least three, taken 2 ms apart if need be, at most five) and gives the pair from the
largest group whose periods per sample agree within 3 % (`ctrfilter.c`, `tests/test_ctrfilter.c`, `test_scope_screen.c`).
It cannot help if the bad reads are the majority or if the pair stays wrong for a whole second; check with `freqrep.py`.

**The `~` mark** (OpenOSC's "not clean" mark, #25/#27). `scope_measure` also returns the reads' count and the winning group's size (`ctr_reads`, `ctr_group`); `oscfmt_freq_unsure` is true when the counter's frequency and the screen's period differ by more than 15 % (the screen's value is the one shown, `FREQ_AGREE`), or the group is at most half the reads (no majority) and the screen's period does not back the counter up. The Freq and Period readouts of the measurement strip then start with `~` (still four digits). It is a screen mark only: `:MEASure:CHANnel<n>:FREQuency?` and `PERiod?` give the plain number; `MEAS:FCNT:QUAL?` gives the doubt as OpenOSC's quality word. A readout from the screen's period alone (no counter value) is not marked. **Under our gateware the mark never shows:** the gate counter's value is never marked, and without one the counter's figure and `scr_hz` come from the same periods and span (`scope_hw_fh.c`), so they can't disagree. Seen on an HDS242S (2026-12-21, 1.0 and 1.2 MHz in turn): within some 10 ms of a step a reading may be the old frequency or one between the two, unmarked; every later one was right. Left so (owner, 2026-12-21).

## Self calibration

Written for stock's gateware; what differs under ours, whose trims are stored apart, is in
[gateware-firmware.md](gateware-firmware.md#self-calibration-under-ours).

`src/selfcal.c` (a stepped state machine, hardware-free over `struct selfcal_ops`, host-tested on a model of the unit in
`tests/test_selfcal.c`), `selfcal_hw.c` (the ops on `scope.c` and its backend, `deepread.c`, `gen.c`;
`tests/test_selfcal_hw.c` runs both on a fake FPGA with this unit's record), `selfcal_scpi.c` (`:SYSTem:TRIM`), the prompts and results in `scope_ui.c`.
`selfcal_poll` is called from the scope screen's poll; it never waits: each call makes one change (a range, a trim) and sets
a time to wait, or reads and analyses one record (about the deep read's time, blocking), and the record buffer is only
used when no reply is going out (`ready`). Back, a screen change, power-off and the loader's request cancel it; every end
that is not success puts the trims (`struct ilv_cal`, 64 bytes) and the scope's and generator's settings back (`hw_end`:
ranges, timebase, CH2, sweep, trigger source, positions, run state, the generator's shape, frequency, amplitude, offset,
duty, symmetry and output). Settings are not stored while it runs (`main.c` `quiet`), and auto-off waits.

**Zero.** CH2 on, positions 0, 10 ms/div (8000 samples at 50 kS/s: 160 ms; the timebase's rate and length are checked at the start, each record's own when it is read), Auto
sweep, the generator off, and every zero trim cleared first (measured from stock's registers: hardware test 2026-11-30, a
wrong earlier trim and a cabled Gen Out gave a bad first case). One record per call: a deep read stops and restarts the
acquisition, so a record read right after another, or after a range or DAC change, is partly stale (the first version read the
two channels back to back and saw 12 counts peak-peak on a quiet input). It waits 1 s after a range change (relay, first
records), 0.5 s after a trim, 0.4 s between records (over two 160 ms records), and judges every record alone. The reading is
the mean of its first 5000 samples, 100 ms, a whole number of periods of 50 and of 60 Hz. A clipped sample or more than 10
counts peak-peak refuses, except at 10-50 mV/div (an open BNC's hum, 12 counts at 10 mV), where up to 30 pass if three records,
each 0.4 s apart, agree on that mean within 0.3 count (a slow signal fails the spread; a small steady one at those ranges
cannot be told from hum); a mean beyond 20 counts is a level. Else the trim `t` (DAC units added to `50`/`51`, `scope.c`
`pos_dac`) becomes `t + round(m * s)` for a mean `m` in counts and `s` the DAC units a count is worth
(`scope_dac_per_count`: the record's two position points over 150 counts, 1.86 at 10 mV/div to 37.6 at 10 V/div here; after
the first correction `s` is the measured `step / change`, so a DAC unlike the record's still converges), then it reads again;
done within 0.3 count or when a DAC unit is more than the reading, at most 4 corrections, refused if more than 1 count is
left. The zero is always the DAC's: trace, measurements and trigger level (counts) all follow, nothing in the record is
rewritten. A DAC unit is 0.54 count at 10 mV/div and 0.027 at 10 V/div, so the trim is within 0.27 count. CH1 is measured
with CH2 on (125 MS/s, each ADC half its own channel); CH1 alone at 250 MS/s averages two halves whose offsets differ by
0.25-0.45 count, so check it there (hardware test plan, `todo.md`). The image step waits 0.1 s between records and after a
trim for the same reason (2 us/div refills fast, the Auto trigger's timeout is not known).

**Image.** CH2 off (250 MS/s), positions 0, 2 us/div, the generator's sine at 31.25 kHz = 1/8000 of the sample rate, so the
8000-sample record holds exactly one period (`SELFCAL_TONE_HZ`), 6 divisions peak-peak per range within the generator's
10 mV-5 Vpp. The tone is `T = sum x[n] e^(-j 2 pi n/8000)`; a gain difference `g` between the halves puts an image at
1/2 - 1/8000 cycles a sample (125 MHz - 31.25 kHz) of `I = sum (-1)^n x[n] e^(+j 2 pi n/8000)`, and `I / conj(T)` is
`-g/2` whichever half the record starts on (the sign flip seen between records; only `|I|^2 / |T|^2` is used, so it needs
no alignment). One period makes every other bin exactly orthogonal: the mean, the offset difference's line at 125 MHz and the
tone's own leakage fall in neither bin (a 200 kHz tone, 6.4 periods in the record, would leave a bias of about 0.2 step).
A low tone also keeps down the generator's DAC image (125 MHz - f, the same bin and the same look as a gain error;
AGENTS.md Learnings): f / (125 MHz - f) = 0.025 % of the tone here, at most 0.36 step, against 0.7 at 200 kHz. `|I|^2/|T|^2` is
quadratic in the `5A` trim `d` with its vertex at the best `d` (the quadrature part, from timing skew and the DAC image,
is its floor), so it is measured at -12, 0, +12 (2 records each, 4 below 40 counts of amplitude), a least-squares
quadratic gives the vertex, which is measured too, refitted once, and the measured `d` with the lowest power is kept
(within +-24; 6 points at most; a vertex beyond the limit gives the limit and the `*`). The first record of a range refuses a
clipped sample, and "no signal" when the tone is under 15 % of what was asked for at ranges where 30 counts or more were
asked; a tone under 20 counts has no usable image (5 V and 10 V from 5 Vpp; 2 V with a feed-through), and that range takes
the nearest measured one's trim. The model test (gain steps of 0.14 %, 0.07 % at 2 V, halves starting either way, 0.8 count
of noise, a half offset, a DAC image of 0.025 % at a fixed phase) lands within one step of the true vertex on every range.

**Unit tag.** The trims are one unit's: `struct ilv_cal`'s last three bytes hold a 24-bit FNV-1a of the calibration record
(`scope.c` `compute_unit_tag`; the record is per-unit calibration, and read anyway). `scope_set_ilv` stamps it whenever a trim
is non-zero, `scope_ilv_foreign` is true for trims with another non-zero tag, those are refused there and zeroed at boot in
`settings_init` (log: `trims of another unit ignored`), and all-zero or untagged trims pass (those set by hand before the tag
existed). A recalibrated record changes the tag, which is meant: its position DAC points moved. The MCU's unique ID was the
alternative; its address is not in our register file, and a wrong one would fault. What the zero trim cannot do: Vpp, Max and
Min include the ADC and front-end noise (a few counts at 10 mV/div), only Mean, RMS, the position and the trigger level are
centred by it. Checks never latch: a refused or cancelled run keeps only its message, and the next starts from the stored trims
(`tests/test_selfcal.c`). Not done: matching CH1 and CH2 gain by swapping a probe between the channels (OpenOSC's step; ours
are within 1 %).

**Results on this unit** (measured on the scope, 2026-11-30, after the fixes in the build the third hardware run used). Zero
step: 30 s, every range within 0.16 count afterwards and 0.09 / 0.21 count (CH1 / CH2) in the verifying pass. Image step:
22 s, 8 ranges measured and 2 copied (5 V and 10 V take 2 V's trim); an independent `ilvcheck.py` run gave a
gain difference of 0.02-0.12 % at 10 mV-2 V and an image of -64..-82 dB (stock: -42..-44 dB). The routine's `5A` trims
(12/15/16/16/14/15/13/12 for 10 mV-2 V, 12/12 copied at 5 V and 10 V) beat the hand values (13/13/13/12/14/10/8 and 24 at
2 V, 5 V, 10 V): at 2 V it reaches 0.09 % at 12, where the hand +24 left 0.53 % (that hand measurement was confounded, so
the hand values at 2 V and above are not a check). The Gen Out off-level finding that the zero step guards against: with
a cable on Gen Out (not 0 V when the generator is off: CH1 -8.7 counts at 10 mV/div) the step must not run, hence the
prompt and the refusal.

Limits and assumptions, to be checked on the scope: the model's timing (the real deep read and settle times), whether `5A`
moves the image linearly at 2 V and up, whether the real zero is independent of the position (the DAC's two record points
say so), and the noise at 10 mV/div with open inputs against the 10-count limit (each range's peak-peak is in `:SYSTem:TRIM:RESults?`).
Memory: 1.3 KB of static RAM (58,984 B, from 57,680) and 23.4 KB of flash (release text 249,868 B, from 226,424; the app is 253 KB of 354 KB).

## Flash speed

The Cortex-M4 has no cache. The GD32F303 flash has two areas: the first 256 KB (`0x08000000`-`0x0803FFFF`, "code area")
runs at CPU speed with no wait states, and everything above is a "data area" read with a long delay (User Manual Rev 3.4,
sections 2.1 and 2.2, PDF p. 43: "no waiting time within first 256K bytes when CPU executes instructions. A long
delay when CPU fetches the instructions out of the range"; datasheet Rev 3.5 sec. 3.2, PDF p. 46, and p. 8: the code flash is
accessed at CPU speed with zero wait states, "an extra data Flash is also included for storing data mainly"; table 4-21,
PDF p. 69: read time 1 hclk in the code area, 56 to 4176 hclks in the data area). The 512 KB part (GD32F303VE, table 2-2)
has 256 KB of each. Nothing here depends on the CPU clock: `FMC_WS` (wait-state count) takes effect only when `FMC_WSEN`
bit 0 is set (reset: 0, no wait states added; manual PDF pp. 53 and 61), neither stock nor we program them, and the
datasheet rates the code area at 120 MHz with zero wait states, so leaving them is right. There is no prefetch or
instruction-cache switch in the FMC. One bit is unexplained: `0x4002103C` bit 7, "CEE: code execution efficiency
enhancement" (0 = default; "System configuration registers", PDF p. 42), with no further text. Stock leaves it at 0
(no write to that address in its flash), and we do too: it is untested (a hardware experiment is in `docs/todo.md`).

Our layout (V2, and V3 since 2026-12-10): stage 0 ends at `0x0800CFFF` and the main image follows at `0x0800D000`, so the whole image was fast:
184 KB (`_image_end` `0x08039F2C`), 24 KB below `FLASH_ZERO_WAIT_END` (`0x08040000`, `layout.h`). With the logs (2026-12-03)
only 7 KB were left, so the rule changed (owner): the link asserts that the hot code and every constant are fast
(`_fast_end`), and the cold files come after them and may run past the boundary. Since 2026-12-24 the image is linked at
`0x0800D800`, behind the lead page (one link for both boards, `loader-and-updates.md`): 2 KB less, for which `sysmenu.c`, `shots_scpi.c`, `debug_scpi.c` and `slots.c`
went cold; 1.3 KB were left. On 2026-12-25 the fonts lost their repeats and blank rows (8.6 KB, code included; "UI toolkit", `fonts.c` and
`fonts_text.c`), the constants that only rare code reads (`COLD_RODATA`: log lines, the texts of faults, installs and self calibration,
`SETTINGS.TXT`'s names) went past the boundary (11.4 KB), and so did what runs once per deliberate action (`SLOW`: 9.7 KB): 31.0 KB free.
Since 2026-12-25 the constants that only rare code reads (`COLD_RODATA`, from FreeHDS) go past the boundary too: log lines,
the texts of faults, installs and self calibration, `SETTINGS.TXT`'s names, the diagnostic pages and menu tables.
The fonts are stored without their repeated and blank rows ("UI toolkit", `fonts.c` and `fonts_text.c`).
Only the loader slots A and B (`0x0806C800`-`0x0807C7FF`; V2's A' and B' started at `0x08064800`) and the commit and calibration pages lie in the slow area,
and stage 0 reads both slots at every boot. In layout V1 the image started at `0x08025000` and only its first 108 KB were
fast. The migration image measured the slow area on this unit: a word read costs about 19 cycles more beyond
`0x08040000`, and stage 0's scan of both slots takes 10.2 ms (`docs/todo.md` item 18). The hot/cold ordering below stays
as headroom for growth.
In layout V1 a flat link (`*(.text*) *(.rodata*)`) put all code first and every constant after it, so the
fonts (8.5 KB, read as glyph rows), the timebase table, the strings and the SCPI tables were all read from the slow area.
`ld/app.ld.in` now orders the image: vectors, hot code (everything except the cold files), the hot constants (fonts, the
UI files' own `.rodata` with their strings, timebase and V/div, calibration, CRC and decoder tables), the other constants,
but `COLD_RODATA`'s, then the cold code (settings, Auto Setup, meter SCPI, self calibration, the loader updater, storing the logs) and the
loader blobs (30 KB, read only when a loader slot is written) last (the cold code came before the other constants until
2026-12-03). `ASSERT(_fast_end <= FLASH_ZERO_WAIT_END)` fails the link when the hot part and the constants outgrow the
fast area (0.86 KB of room after the nine feature items of 2026-11-30, 3.7 KB before: new code that runs rarely goes in `COLD_FILES`); then make another file cold.
Until 2026-12-10 the app was built with `-fno-merge-constants` so that string literals stayed in their own file's
`.rodata` and could be placed by file; since every constant had to be fast that bought nothing, and merging saves 1.7 KB.
The cold part is an output section of its own (`.cold`, 2026-12-25): the linker merges strings only within one, so a `COLD_RODATA` file's strings go
past the boundary without that switch (one that a hot file has too is kept twice, 0.3 KB in all).
Single rarely run functions (command setters, menu actions) are marked `SLOW` (`src/hot.h`): each gets a section
`.slow.text.<line>` linked after the cold files (`-flto` would defeat the file-name placement; it isn't used). `tools/flash_zones.py
build/app.map` lists what is beyond the boundary. SRAM execution would not be faster than the code area, so no function
is copied there.
In the emulated `ui` scenario (`tools/zoneprof.py`, which counts what `regtrace.py` reads from flash) the code executed
beyond `0x08040000` fell from 9.86 million bytes to 1,020 (the soft-float routines of libgcc sat there) and the data words
read there from 309,000 to 6,400; in the `scope` scenario 612,000 code bytes to none (8,000 data reads remain: the unit's
calibration record at `0x0807D800`, which cannot move).

**Measured on the scope** (HDS242S, our gateware, 2026-12-25, `tools/buildbench.py`; one run a build): 0.25.0, the build with about 30 KB free, and the same with everything cold past
the boundary (`BENCH_COLD_SLOW`). A plain frame 6.47, 6.08 and 6.08 ms; with Source Both and the cursors 12.8, 11.1 and 11.0 ms; the meter's main loop 766, 826 and 826 passes a second; an arrow
held 900 in all three; `TIM:SCAL`, `CHAN1:SCAL`, `TRIG:EDGE:LEV`, `RUN` and `STOP` no slower (2.0 to 2.6 ms before, 1.95 to 2.2 after). A change of screen 9 to 11 ms, but once a median of 17 ms to the
scope screen in the second build and not in the third, whose cold code is the slower: *likely* chance, of five turns.

What this should speed up (not measured: no scope access when it was built): `ui: draw` (every glyph row came from the
slow area before), and anything walking the timebase table. It cannot slow code that was
fast before, except the cold files: their first 3 KB or so still fit the fast area and the rest runs from the slow one
(a state machine step per user action, settings and flash writes that stall the CPU anyway).
Code that loops over data in a hot path (readouts, USB copy, decoders, `DISP:DATA?`) was kept hot on purpose.

## Floating point

The core has a single-precision FPU (`-mfpu=fpv4-sp-d16 -mfloat-abi=hard`): a float add or multiply is one instruction, a
double one a call into libgcc (about 50 to 250 cycles, estimated, and 3.5 KB of soft-float code, which stays as long as any
file needs double). The code has no libm calls (no `sqrt`, `pow`, `exp`, `log`: `tc_exp`, `sqrt_d` and `selfcal_tenth_db`
are our own), no `printf` of floats, and `-std=c11` keeps `-ffp-contract=off`, so there are no fused multiply-adds to
disturb bit-exact steps. `-Wdouble-promotion` is on (no float is promoted by accident; the intended ones have a cast), and
`-fsingle-precision-constant` is not: it would turn `cal.c`'s, `gen.c`'s and `timebase.c`'s literals into float. `tools/
double_sites.py` counts the library calls per file and function: 684 call sites in 26 files before the UI conversion
below, 628 after.

Where double stays, and why (call sites after the conversion; "hot" = every frame, readout or frame from the meter):

| File | Double is used for | Runs | Why double |
|---|---|---|---|
| `selfcal.c` (122) | sums over the 8000-sample record, power ratios, 10 log10 | cold, user-started | the image is 1e-7 of the tone's power; float sums lose it |
| `oscfmt.c` (68), `scpi.c` (25), `osc_scpi.c` (26) | stock's four-digit text, `%.*e` output, unit parsing, setters | per SCPI command, 2 Hz measures | text is compared with stock's and with the host's libc; ties round the same way only in double |
| `gen.c` (52) | 48-bit DDS step, table rotation, levels | on a setting change | exact steps; the tables are what the DAC outputs |
| `cal.c` (51), `timebase.c` (44) | stock's calibration formulas, window start | setup, setting change | bit-exact with stock (`cal_cases.h`, `hpos_cases.h`) |
| `autoset.c` (44) | ratios, settle times | cold, a few times a second while running | cheap; it is a cold file |
| `meterfmt.c` (28) | counts times scale, digit formatting, session sum and average | hot: every U15 frame (30 a second) | a sum of thousands of readings and six digits need more than float |
| `meterclamp.c` | the same session's values by a current clamp's factor, only with it on | at each look at the reading (50 a second) | they are `meterfmt.c`'s doubles, formatted by it |
| `scope_hw_stock.c` (17), `scope_hw_fh.c` (8), `scope_keys.c` (7), `decode_scpi.c`, `debug_scpi.c`, `settings.c`, `selfcal_hw.c`, `meter_scpi.c`, `gen_ui.c`, `genuser.c`, `sertrig.c` (the idle time in seconds) | sample rate and frequency fields, trigger level in microvolts, the generator frequency and arbitrary sample rate; the trigger's place in `scope_window`, which a trigger delay puts past float's 2^24 | per measurement or key | the values come from, or feed, the double code above |

Converted to float (the screens' arithmetic, 56 call sites, 344 B): `ui_fmt_si`/`ui_fmt_si_short` (four digits), the
cursor strip, the generator screen's labels, `ui_meter_permille`, the per-column scales. Their results are checked by the
host tests, every `ui_preview` PNG and `tools/regtrace.py` (frame CRCs). Doubles that feed them are narrowed at the call.
Speed: the `ui` scenario of `regtrace.py` executes 0.2 % fewer instructions; the saving is a few hundred cycles per label
and small against a 6.5 ms redraw, so the size and the guard (`-Wdouble-promotion`) are the point, not speed. What cost
real time was soft-float code sitting in the slow flash (see "Flash speed"): `tools/zoneprof.py` counted 9.9 million
bytes of code executed beyond `0x08040000` in the `ui` scenario before the reorder and about a thousand after.

## Frame path

**Format.** The FPGA takes the picture as 19,200 half-words between `LCD_WRITE` (register 2) = 1 and 0, written to
register 1 (`0x60020000`): 320x240 at 4 bits a pixel, even column in the high nibble, top row first. The screens draw the
whole picture (`gfx_clear` to `UI_BG`, a transparent hole for the FPGA's graticule and traces, then widgets and text); the
MCU draws no trace.

**Bands** (`frame.c`, since 2026-12-03; 0.14 and before kept the whole 38,400-byte frame in RAM and sent it by DMA). The
main image keeps no whole picture: `frame_send(paint)` writes `LCD_WRITE` = 1, then for each of five bands of 48 rows
points gfx at one 7,680-byte buffer (`gfx_band`: coordinates stay the screen's, every clip is cut to the band), runs the
screen's paint function, draws the power-off box over it while one is up (`frame_overlay`), and sends the band by the CPU
(`lcd_frame_rows`, about 0.64 ms); then `LCD_WRITE` = 0. That freed 30.7 KB of static RAM. The paint is pure: it draws from
the screen's view struct and its menu, reads no FPGA register (the shown references come from the data flash, once per
band), and gives the same pixels each time. Glyph rows, scaled glyph rows, text lines and lines outside the band are
skipped, not drawn and clipped. `frame_send` blocks: nothing else runs during a frame except, between bands, USART0's
receive ring moved into the line queue (`uart_link_poll`: no FPGA access, no output; a frame can take about 10 ms and the
2 KB ring fills in 14 ms at the link's full rate). No interrupt touches the FPGA (SysTick, USB and the USARTs only), so
the stream to the FPGA has pauses between bands but no other register access inside it. The loaders keep the whole
frame (`lcd_frame()`, `lcd_flush()`): they have the RAM (58.7 KB of statics) and draw rarely.

The same pixels as before, checked three ways: `test_ui_bands` draws every `ui_preview` screen in bands and compares
each band with the whole frame (guard bytes around the band catch writes outside it); the full-frame previews are
byte-identical to 0.14's; and `tools/regtrace.py --fpga-only` gives the same 88,008 FPGA writes in its `ui` scenario as
0.14's image, every half-word of every frame included (its frame CRCs now come from the LCD stream, so images with and
without a frame buffer compare).

<a id="run-limit"></a>**Run limit: 8,192 colour runs a frame under stock's FPGA.** The firmware sends every pixel; stock's FPGA *likely* keeps
them as runs of one colour, 8,192 a frame, and shows the top of the frame again where they end. Seen on the scope
(2026-12-19): the status bar repeated from about row 206, over the cards, and not with a menu open. Counted on the host,
the dotted strips of then gave the default screen 9,100-9,900 runs, the 8,192nd ending in row 206; with the
probe compensation's readings, runs going on over a row's end and no longest run, at pixel 66051, as first worked out. So the coding
fits, but its rules are inferred. `ui_preview` (`tests/lcd_runs.h`) fails when a screen passes 8,192, with
a new run at each row's start to be safe (at most 239 more): all previews, every menu page, and `full-*`, the widest texts
with everything on (the Trigger page with our gateware's rows, up to 8,249, is only counted: stock's never shows it). The fullest are 8,126 (generator), 8,088 (meter with its debug line) and 8,081 (Meter menu). What keeps them there:

- The strips' texts stand on solid black patches, one an item, the trace showing all round them (since 2026-12-25; before, outlined text over panel colour on every other row, a loud stripe pattern over a dense
  trace, and past 5 rows' worth a solid panel). That costs at most about 700 runs a row, near the solid panel's. `strip_load` counts strips, decode strip, toast and, as one row, references the MCU draws (they show between the patches): past 7 rows' worth the measurements give way to the cursors'
  readout, the decode strip and the toast. None under a message box.
- A toast over a menu takes its cards' place. The trim results are in the 12 px font.
- The meter's trend is drawn as bars of 1-32 readings, the fewest that keep it under its share (`ui_trend`'s MOST).

**Not bounded:** lines that follow the signal. A saved reference drawn by the MCU takes two runs a row for each edge: a
square 4 divisions tall passes the limit from about 10 periods on the screen, 2 divisions tall between 15 and 30. The
generator's preview of a host's table passes it from about 8 to 64 cycles in the table. Our gateware stores all
19,200 words (`frame_store.v`), so it has no such limit.

**Redraw cadence.** The frame is redrawn only when what it shows changes (keys, menus, SCPI, the FPGA's state, the 2 Hz
measurements), checked every 10 ms and sent at most 20 times a second as a full frame (10 until 2026-12-02, 30 until 2026-12-10). The traces are
the FPGA's own and come faster (the owner's bench script `fpgarate.py`, 2026-12-02, Auto free-running, every screen read-back new): about
119 a second at 5 us and 100 us/div (the read-back waits about 7 ms for the next one), 61 at 1 ms/div, then one capture per
about 1.33 screen spans (16 divisions of time: 79 ms at 5 ms/div, 160 ms at 10 ms/div, 804 ms at 50 ms/div). Whether the
panel shows every one depends on its own refresh, not measured. The meter's N, which each of U15's 20 frames a second raises, is taken into the view at most
twice a second and not at all while its row has no room for it (`shown_count` in `meter_ui.c`; the big view mostly hasn't); to 0 and from it at once. So a steady
reading redraws nothing there; before 2026-12-25 it drew the same picture 20 times a second. The log reports the first frame of
each screen once (`ui: scope draw N us = clear a + fill b + text c + rest d`, `ui_time.c`: DWT cycles, split by `gfx.c`;
since the bands N covers painting all five bands and sending them, and rest includes the send);
`status.flush_us` (and `scope_ui_flush_us`) holds the last frame's whole time, painting and sending.

**Cost of the bands** (instructions in regtrace's `ui` scenario, `tools/drawprof.py`, first frame of each screen; the
whole frame of 0.14 in brackets): scope 232k (175k), meter 253k (193k), generator 420k (254k; 560k before its preview and rows were skipped outside their bands with `gfx_rows_visible`: the rest, 64-bit
divisions included, still runs once per band), plus the send by the CPU, 77k instructions and about 3.2 ms bound by the EXMC
write cycle, which DMA did in the background before. On the scope (2026-12-03, `tools/respcheck.py` over USB, 200
`*IDN?` each): a scope frame takes 6.0 ms (`ui: scope draw 6061 us`, against 0.14's 2.0 ms draw and 3.4 ms DMA send);
the main loop runs 1,001 passes a second on a still screen (0.14: 999) and 878 while the scope redraws at about 23 frames
a second (969); replies to a query that lands mid-frame wait for it: on the scope median 0.52 ms, worst 2.9 ms (0.14: 0.51,
1.5), on the generator screen median 0.53 ms, 90 % under 4.0 ms, worst 10.5 ms. Keys are scanned by SysTick, so none is lost.
After the footer keys and the measurement strips (2026-12-04, the same check, four measurements on): the scope's first
frame 283k instructions, 543k on average; a frame 5.8 ms (`ui: scope draw 5859 us`); the loop 1,307 passes a second
still and 866 redrawing at 24 frames a second; mid-frame replies median 0.59 ms, worst 3.3 ms. The strips' outlined
text (`gfx_text_halo`, two passes) and dots (`gfx_hdots`, four bytes a word; whole rows since 2026-12-19) keep that; nine passes doubled it. The
heaviest strips (`respcheck.py --heavy one|both`: eight measurements or Source Both, and the cursors): a frame 10.6 ms
(12.1 before the dots went by words and the outlines by 2-byte rows), mid-frame replies median 0.6 ms, 90 % under 6.3
ms, worst 10.7 ms, as the generator screen's. Light case after the same change: 5.6 ms, worst reply 6.3 ms.
Emulated with a cycle model (2026-12-25, not measured on a scope): without the unseen halo on solid strips a frame with eight measurements
and the cursors falls from 10.8 to 8.4 ms, with Source Both and the cursors from 10.8 to 8.5; `drawprof.py --heavy both`: the first draw 598k to 401k instructions.
The black patches of later that day, by `cyclemodel.py` (not measured on a scope): a plain frame 5.80 to 5.54 ms, eight measurements 7.94 to 6.59, but with the cursors, solid before, 8.04 to 8.12
and Source Both with them 8.09 to 8.17.

**Where the 6.6 ms went** (measured on the scope, 2026-11-30: draw 6.6 ms, flush 3.2 ms; found with `tools/drawprof.py`,
instructions per function in regtrace's `ui` scenario). newlib-nano's `memset` is a byte loop (`cmp, bne, strb, b`: about
6 cycles a byte). `gfx_clear` (38.4 KB) and the waveform area's fill (202 rows of 150 B) sent about 84k bytes through it:
334k of the first scope frame's 549k instructions, about 4.2 ms of the 6.6. Text (a clip test, a read-modify-write and a dirty
mark per pixel, 171k instructions) was most of the rest. That is why building the widgets at `-O3` changed nothing: the
time was in libc and in `gfx.c`'s per-pixel path, not in the compiler's code. Now: `fastmem.c` (word-wide `memset`, main
image only) takes the scope frame's memset to about 38k instructions, the fast text path to 75k; the whole first scope draw is
165k instructions, expected near 2 ms (6.6 ms before; instruction counts, not cycles: read `ui_time`'s line on the scope).
The meter and generator screens have more text (459k and 296k instructions, from 1.15M and 0.95M).

**Hardware assumptions of the bands** (the checks are in `todo.md`):

| Assumption | Basis |
|---|---|
| The FPGA takes a frame whose half-words come with pauses (up to a few ms between bands, `LCD_WRITE` held at 1) | checked 2026-12-03: screenshots of the scope, meter and generator screens read back right, and the owner saw them right on the panel (first by `tools/re/lcdtest.py` over SWD, ten pieces with the core halted, `re/bringup-notes.md` section 6) |
| Whether the panel shows rows as they arrive or the whole frame at `LCD_WRITE` = 0 (a frame now takes up to about 10 ms) | not known, but harmless: the owner saw no wipe or tearing while screens changed and the power-off box came and went (2026-12-03) |
| A fault inside a frame: `LCD_WRITE` = 0, then a new frame starts at the top row (`fault.c`) | not checked |

Before the bands (0.14 and earlier) the frame went to the FPGA by DMA0 channel 0, memory to memory, while the main loop
ran (`lcd_stream.c`, removed with the bands): with one buffer drawn and sent in turn there is nothing for DMA to overlap.
The loaders send their frame by the CPU as before (`lcd_flush()`); since loader V16 they no longer run the DMA self-test.
No partial frame exists: the dirty rows (`gfx_dirty_*`) are tracked but every frame is sent whole, and whether the FPGA
accepts a short frame is not known.

## Trigger coupling

Trigger coupling is stock's two-way choice (menu handler `08041C6C`, SCPI tokens `080464D4`): `2F` = 0 DC or 1 AC,
written with the trigger word after the levels; nothing else changes (no relay, no `AE`/`7F`). As in stock, each
channel keeps one level per coupling, so switching brings back that coupling's level (AC starts at 0 V), and the AC
level's thresholds leave out the channel position (`080212C0`, `08021454`; emulated: an AC level stayed put when the
position moved, the DC one moved with it). Checked on the loopback 2026-11-30 (1 kHz square, 0.5-1.5 V): DC triggers
at 1.0 V, not at 2.0 V; AC triggers at 0 V and 0.2 V, not at 1.0 V, so AC removes the signal's mean before the
comparator. With the position at -2 and +2 div too (2026-12-02, the owner's bench script `vdivcheck.py actrig`: a 1 Vpp sine at
+0.5 V, levels 0 and 0.2 V trigger at the mean plus the level, within 12 mV). Stock's menu offers no HF/LF reject or noise reject; our
gateware has [LF reject](gateware-firmware.md#trigger-coupling) and [noise reject](gateware-firmware.md#noise-reject).

## Meter

`src/meter.c` drives U15 on USART1 and the input-path lines; the frame protocol was measured on the
bench. On first entry it switches U15 off and on (500 ms each), sends U15's start byte, waits up to
10 s for its acknowledgement and then selects the last function used (`meter_set_resume`, `settings.c` `apply`).
`src/meterfmt.c` decodes the frames: function, unit, divisor and range label per function and range, from stock's
parser `080194E8`, unit table `080465E4` and range tables `08047540`-`0804762C` (host-tested with the frames measured
in `protocol.md`). Stock's `:DMM:HOLD` only sets its own flag (`08035DC0`) and its relative byte (`02`) did nothing over
SCPI, so hold, relative and the statistics are kept in the MCU (stock's Trig key does send `02`, U15's own relative,
whose "on" bit is frame byte 7 bit 6 = `chip_flag`; we never send it). The log (`log_printf`) records every function change,
every byte sent to U15, and once a second the raw frame with its decoded value. Range commands wait until U15 is idle
(500 ms after the last byte), so a key pressed while it switches still counts.

**Auto hold** (`meterfmt_session_feed_auto`, `meter.c` `feed`): per frame, in the session. A window begins at a number and holds while the next ones
stay within `METER_AH_STABLE_COUNTS` (3) display counts of its first; after `METER_AH_STABLE_MS` (1 s) it is taken if its value is more than
`METER_AH_ZERO_COUNTS` (10) counts from zero and, with a reading already held, more than `METER_AH_BAND_COUNTS` (10) from that one. A count is `scale / 10^decimals`
of the frame, so the bands follow the range and the function (a 2 V range count is 1 mV, 10 A is 10 mA). OL ends the window and is never
taken. While nothing is held the display follows the live reading without statistics; a capture counts once into Min, Max, Avg and n
and returns true, on which `meter.c` pulses the FPGA buzzer register `0xAB` for `BEEP_MS` (stock's beep routine `0802E084`: 1, a
delay, 0; the duration is ours and the effect on this unit not yet heard). `autohold` is a mode: `meterfmt_session_restart` (a new function) keeps it. The tap of Play in
the meter does what it did (the manual hold) and `meter_ui_hold` takes it back when the key is held, so the hold toggles the mode only; the trend stops while a reading is held.

**Trend** (`meterfmt_trend_*`, `meter_ui.c`): a ring of 240 columns, each the lowest and highest reading in its slice of the span
(42 ms, 250 ms, 2.5 s or 15 s for 10 s, 1 min, 10 min, 1 h), so the memory is the same for every span (1,960 bytes, in the record buffer's
top as before). `trend_tick` samples the reading shown every 20 ms (U15 converts about twice a second; the frames repeat the
conversion), and `meterfmt_trend_step` closes a column when its time is up: numbers give the bar, only OL an OL mark, only gaps a gap.
A hold stops the sampling, and the first sample after it closes one column and starts a fresh one (no catching up). A change of
span, function, relative, Back or Clear restarts the ring. The span is saved (settings block at offset 120).

**Range changes by U15 itself** (OpenOSC #151: the first frame after an autorange switch can be 0 or the old digits at the new
scale). `meterfmt_rangewatch` compares each frame's range index (and, for two numbers, its decimals) with the frame before and
leaves `METER_JUMP_SKIP` (1) frames out of the session, so hold, statistics and the trend never see the false one. It judges the
frame before, not the AUTO flag (the switching frame is sometimes flagged MANUAL), and an OL frame is compared by range index only.
Frames inside the 500 ms after our own requests were skipped already; the watch also takes one frame after them (it
did not see the change). The raw frame stays raw for `meter_latest` and the log, which prints `meter: range now N`. Not checked on
the scope: that one frame is enough (U15 repeats each conversion in about 15 frames), `docs/todo.md`.

**Frequency (`METER_FREQ`).** U15 command `05` toggles AC V between voltage and frequency (dbscrN's HDS2102S notes;
stock V8.8.0 never sends it and never reads the frame bit). Checked on this unit
2026-11-30 with open leads: `05` gave `30 00 00 20 04 ..` frames (0.00 Hz) and a second `05` returned to AC V. The
frames keep function nibble 3 but carry byte 5 bit 2 (no DC or AC bit), and the k/M prefix bits as for ohms, so
`meterfmt_decode` gives them `METER_FREQ` and Hz, kHz or MHz; a session never mixes them with AC V. In `meter.c`
`settle()` is the only place that sends `05`: once per switch, to reach frequency from AC V or to leave it, and it
waits 3 s for the frames before giving up (`05` toggles, so no retry). F2 cycles AC V, AC mV, AC Hz; no range, auto or
manual in frequency. The screen's resume function maps frequency to AC V. Real readings with a signal (and the k and M
prefixes) are untested. `-DMETER_FREQ=OFF` compiles it out: `meter_select(METER_FREQ)` is then refused.

## Static RAM

The GD32F303VE has 64 KB; `ld/app.ld.in` keeps 2 KB for the stack above the statics (the deepest call chain by
`tools/stack_depth.py` is 1,432 B plus 304 B of USB interrupt). On 2026-11-30 the statics ended 544 B above that
reservation; the scope's write trace then went (below), leaving 1,560 B, and later features took it to 588 B. Drawing in
bands (2026-12-03, "Frame path") took the statics from 62,880 to 32,152 B (`_edata` `0x20007D98`): 31,320 B are free above
the reservation. The meter log and waveform records (2026-12-03) took 1,208 B: `_edata` `0x20008400`, 29,680 B free (other work since took 432 B). RS-485's CH1 - CH2
(2026-12-10) took 8,000 B for the second channel's record (`decode_scpi.c`; since 2026-12-19 `bits`, 8,192 B, which also holds a whole 64K record thresholded; the levels' histogram, 1,024 B, is static too. `_edata` is `0x2000C714`: 14,572 B for the stack,
1,904 B of it used at most by the main loop). The other candidates stay listed, largest saving first within each risk (overnight run, item 5):

| Candidate | Saves | Risk | Status |
|---|---|---|---|
| The scope's write trace (`scope_hw_stock.c`): one word on the scope, 256 on the host | 1,016 B | None on screen or over SCPI: its contents were read only over SWD; `scope_boot_check.py` compares the boot setup on the host | Done |
| `log.c` ring, 2 to 1 KB | 1,024 B | Low: `:DEBug:LOG` and `swdlog.py` keep half the history; a boot's log may no longer fit | Owner's call (debug value) |
| `selfcal_ui.c` results text (420 B) built in the record buffer | 420 B | Medium: the buffer is lent to replies and decodes while the results box is up; needs a lock or a redraw from the report | Not done |
| One view for the scope, meter and generator screens (712, 360 and 88 B) | ~440 B | Medium: every cross-mode caller must refill the view on entry (toasts from SCPI, `modes_toast`); needs the preview and the scope | Not done |
| `uart_scpi.c` line ring, 1,028 to 516 B | 512 B | Medium: lines that arrive while a reply goes out wait there; needs a BLE check (`blelog.py`, `oscm.py --ble`) | Not done |
| `decode_scpi.c` results (1,200 B) and second channel's bits (1,000 B) in the record buffer | 2,200 B | High: `DEC:DATA?` reads them after the buffer is reused by a reply or the next capture | Not done |
| `uart_dma.c` receive ring, 2 to 1 KB | 1,024 B | High: the bridge's bursts at 1.5 Mbaud and its XOFF thresholds assume it | Not done |
| Drawing in bands instead of the 38.4 KB frame | 30,720 B | Medium: every screen draws five times a frame and the send by the CPU no longer overlaps the main loop; the screenshot reads the FPGA, not the frame | Done (`frame.c`) |

## Status block

Over SWD, or over USB with `:DEBug:STATus?` ([scpi.md](scpi.md#debug-commands)): the status block at `0x20000004`
(state, last `0x3E`/`0x3C` reads, CH1 max/min, settings, frames sent, screen readouts and their last wait for `0x3B` at
+0x6C-0x77, the last frame's transfer time in microseconds at +0x88, and at +0x8C the open menu: depth, editing (bit 7),
selected item's id from `menu_scope.h` in the high half) and, from `status.trace_addr`, the scope's first FPGA register
writes (`scope_hw_stock.c`'s trace: `status.trace_count` words, register in the high half, value in the low half). The
scope keeps one word since
2026-11-30 (1 KB of RAM): the boot setup's 220 writes are compared with stock's on the host (`tools/scope_boot_check.py`),
whose build keeps 256.

## Deep read and decode alignment

Stock has no decode and no deep-memory command over SCPI; its whole-record read serves only the CSV export
(`08023F00`). `src/deepread.c` (the buffer and the pause) and the stock backend (`scope_hw_stock.c` `stock_record`)
do that read the same way: deep-read mode (`39` = 1, wait for `4E`), a window of the
whole record (`22` = 0, `1C` = 0, `1E` = 1, `20` = 8000, `25` = 1, `11` = 1 when stopped or waiting), `3A` = 1 and wait
for `3B`, then two discarded reads and 8000 reads of `4B`/`4C`, then `39` = 0, `4D` = 1. Running, a full setup resumes
the acquisition (as stock); stopped, the screen's window is written back (stock's stopped redraw, `0804132C(1)`).
Two-channel decodes stop a running acquisition for the two reads, so both come from one record, and restart it.
Since 2026-12-11 that stop is a pause (`deep_hold`, `scope_pause`): Stop's and Run's FPGA writes (`2D` = 1, wait for
`3E`; `2D` = 0, a full setup) without either's run state, so the screen and `TRIG:STAT?` keep reading running and it is
no Stop (`scope_info.stops`). A host's waveform reads keep the pause between commands: OpenOSC's record lease
([scpi.md](scpi.md#one-record)). A setting that restarts the capture under a pause (a key while a host's reply still reads
the held record) ends the pause itself (`setup_current`; our backend's `begin` for an average or segments, held while
they run), and the reply sees it by `setup_ms`, `stops` and the pause (`zoyi_scpi.c` `lease_same`). Each full setup stamps `scope_info.setup_ms`, from which a fresh record is waited for.
Measured on the loopback (the owner's bench script `hds25s/tools/deepcheck.py`, 2026-11-30):

- The first two reads after `3B` are not samples (0 and a stale value); every later read is the next sample. Stock
  discards two more before each block of 600, which drops 2 samples per block (its CSV export likely has these gaps);
  ours discards only at the start, and one sine fits the whole record (0.4 counts residual).
- 8000 samples per channel at the header's rate, CH2 on or off (frequency within 0.01 %, 125 MS/s at 2 us).
- The screen's readout column 0 is record sample `1C` + `22` + 7 x `1E` - 5, exact at every timebase from 200 ns to 50
  ms/div (`1E` 2-25; `:DEBug:WINDow?`). The FPGA draws readout column c at x = 12 + c. At the interpolated timebases
  (a column under a sample: 5-50 ns/div, 100 with two channels) that rule doesn't hold, and until 2026-12-21 the decode strip used it all
  the same, a sample a column, so its boxes were too narrow and in the wrong place. Now the trigger places them (`start16`,
  `col16`): it is drawn at x 160 - h, column 148 - h, and its record sample is known to about half a sample (above). The same rule
  gives the measured starts at 100, 200 and 500 ns/div to 0.25 sample (3806.75 against 3807, 3658.75 against 3659, 3214.75
  against 3215; `test_scope_screen`). Expected error: half a sample (10 columns at 5 ns/div, 1 at 50) and the trigger's own up to 2 columns at
  50 ns/div; not yet checked on a scope. Our gateware's map was exact at every timebase already, fine ones too (`test_gw_zoom`: 50, 35 and 5 ns/div).
- Roll mode (100-500 ms/div, stopped): the record is in time order, without a seam, and the window is as above.
- Running, the record is not the one drawn. The window arithmetic is right in both states: a sawtooth's falling step
  sits at the same column (243-245) in the display, the screen readout and the record, running or stopped, and a sine
  matches the record to a sample. What differs is the trigger edge. Every record has its trigger at column 150, but
  the test pattern (`Op` + 12 idle bits) has five rising edges, and the acquisition an FPGA read or a stop leaves
  picks any of them (record phase 60.0, 29.6, 16.6, 12.2 or 68.7 columns for the 2nd frame's start in ten reads),
  while the running display always shows the same one (29.6; after timebase changes, stops and runs alike). 60.0 -
  29.6 = 30.4 columns, the 600 samples seen. A read while running (and every `deep_hold`) restarts the acquisition,
  so no read gets the drawn record; stopped, display and record are the same (all flat-low trace columns of six cases
  found in the record). A signal with one trigger edge per repeat aligns both ways; for the rest only a frozen display
  can. Not done: a decode cycle that keeps the display frozen on its record and refreshes it (about 2 Hz).

## Composite USB

The main image's USB device (`src/usb_comp.c`, which replaces `usb.c` there; the loaders keep `usb.c` and their binaries did not
change: SHA-256 of `loader_a.bin` and `loader_b.bin` the same before and after, `LOADER_VERSION` stays 10) has four interfaces
(below). It and the loader share our IDs 1209:0002 (pid.codes; `src/usb.h`), so a browser's WebUSB grant survives the
jump between them; the product string is `FreeHDS` (`FreeHDS HDS25S` up to 0.21.0). Loader V24 alone used 0483:572A (2026-12-11, reverted);
FreeHDS never takes OpenOSC's identity (owner, 2026-12-11; [panel.md](panel.md)).

| Interface | Endpoints | Use |
|---|---|---|
| 0 vendor (class 0xFF) | `0x81` IN 64, `0x01` OUT 64 | SCPI as before (`hds25s.py` opens interface 0 alt 0) |
| 1 mass storage (8/6/0x50) | `0x82` IN 64, `0x02` OUT 32 | a read-only FAT16 drive, below |
| 2 + 3 CDC-ACM (IAD, class 2/2/0 and 0x0A) | `0x83` IN 64, `0x03` OUT 32, `0x84` IN interrupt 8 (never used) | the same SCPI as a serial port |

*Packet memory.* The USBD buffers live in 512 bytes shared with CAN (User Manual 24.6.1, "total capacity 1 KB, but USBD uses
only 512 bytes"): 8 bytes a table entry for 5 endpoints, EP0 64 + 64, and the buffers of the table above: 496 bytes
(`usb_desc.h` asserts it; 16 spare). That is why the two new OUT endpoints carry 32 bytes (a command block is 31; a SCPI line
arrives in packets anyway), the IN endpoints stay at 64 for throughput, and no double buffering is used. The RX count word of a
32-byte buffer is `0x4000` (16 blocks of 2 bytes), of a 64-byte one the existing `0x8400`.

*One reply buffer.* RAM headroom was 600 bytes, so there is one 512-byte reply buffer for the USB links, USART0 and the drive's
sector (`uart_scpi_reply_buf()`; usb.c's own went): a reply, a USART0 reply or a drive command holds it, the others wait (`usb_tx_busy()`
includes the drive, and `usb_poll` runs a SCPI line only when no drive command is in flight). A CDC reply nobody reads for 1 s is
dropped, so a closed serial port cannot hold the buffer for ever. A drive transfer the host stops taking is dropped after 3 s.
RAM headroom above the 2 KB stack reservation is 180 bytes after this work (`_edata` 0x2000F73C): the next buffer needs a trade.

*Windows.* The device is class 0xEF/2/1 with an interface association, bcdUSB 2.01 with a BOS descriptor carrying the MS OS 2.0
platform capability (vendor code `0x4D`): a function subset for interface 0 with compatible ID `WINUSB` and the
`DeviceInterfaceGUIDs` property `{be32dab6-f05a-44b6-9884-cc6583ddb514}`, so libusb/pyusb find the vendor interface; the drive and
the serial port keep Windows' class drivers. bcdDevice is 0x0200 (the loader's 0x0100), so Windows treats the composite as a new
device. Untested on Windows.

*The drive* (`msc.c`, `vfat.c`, `usb_files.c`; host tests `test_msc`, `test_vfat` + `test_vfat.py`, `test_usb_files`). Bulk-only
transport with INQUIRY, TEST UNIT READY, REQUEST SENSE, READ CAPACITY(10), READ FORMAT CAPACITIES, READ(6) and READ(10), MODE SENSE
(6) and (10) (write protected), PREVENT ALLOW MEDIUM REMOVAL, START STOP UNIT; WRITE is refused with DATA PROTECT 07/27/00 and the
output pipe stalled. The volume is FAT16, 8 KB clusters, 638,481 sectors, about 327 MB (boot, two FATs of 156 sectors, 128
root entries, 39,885 clusters: between FAT12's 4,084 and FAT32's 65,525, since a host decides the type by the count; nearly all of
it the twenty meter logs' regions, each as large as the longest log; FAT12 with 512-byte clusters until the CSV files, 4 KB
clusters and one meter log until the twenty): the boot sector, FATs and directory are computed per sector from a snapshot of file sizes, the data is read
on demand, nothing is written anywhere. `fsck_msdos -n` is clean on its images and macOS mounts one read-only (checked on the
host, FAT16 on 2026-12-03 with the largest file set: 64 files, two full meter logs).
Files: `INFO.TXT` (firmware, serial, layout, loader slot versions and CRCs, data flash JEDEC), `SETTINGS.TXT` (the live settings as
`key=value`), `LOG.TXT` (the log ring as it is, whether or not a reader took it), `CAL.BIN` (the per-unit pages `0x0807D000`-
`0x0807FFFF`, on a 1 MB MCU `0x080FD000`-`0x080FFFFF`, so the record at the file's start instead of at `0x800`; read only), `SHOTnnnn.PNG` for each Save slot as stored (a shot is read through `shots_stream_*`, so its slot is
held while it is read and let go 200 ms after: a Save never waits for the drive for longer), `WAVnnnn.CSV` after its shot when it
has a [waveform record](#meter-log-and-waveform-records), and `METERnnn.CSV` for each stored meter log (up to 20, before the
shots in the directory). The CSV files are made from
the stored binary rows when read (`logcsv.c`): every data line of a file has one width (the meter's 40 bytes, the time right-aligned
with blanks; a record's 27 or 39), so a byte offset finds its line without an index; a header line of its own length comes first. The three text files have fixed sizes
(1,024, 2,048, 2,048 bytes, padded with spaces, a line feed at the end) and are made when read, windowed (`textwin.c`): they are live,
a host may show an old copy.

*A changing directory.* Files sit at fixed clusters (INFO 2, SETTINGS 3, LOG 4, CAL 5-6, meter log *i* at 7 + 1950 *i*, shot *i* at
39007 + 5 *i*, its CSV at 39107 + 39 *i*), so a new list never moves a cluster, but a host caches the directory, so none ever sees one change under
it: the list of one mount is a snapshot (a running meter log shows the rows it had then; rows only grow, so they stay right). When
a Save changes the list, a record is stored or a meter log starts or ends, and the host has been quiet for 500 ms the drive answers NOT READY / MEDIUM NOT PRESENT (02/3A/00) for at
least 1.5 s and until a command has seen it (4 s if none does), then UNIT ATTENTION 06/28/00 and a new snapshot. Hosts that poll may read that as an
eject and a new disk; macOS does not (measured 2026-12-01: no command while idle, and a read that meets it stalls and
keeps the old list), so there the new shot shows only after Eject and replug; a read of a file whose slot was recycled meanwhile is a MEDIUM
ERROR (03/11/00), never another picture's bytes (as is a read of meter log rows that a newer log has taken the space of since the mount). Eject (START STOP UNIT) keeps the medium away until a load or a bus reset.

*Reading a reply.* `reply_rd.c` gives a reply's bytes in order to both links of the main image (`usb_comp.c` in 64-byte
packets, `uart_scpi.c` a byte at a time into base64): the text, the binary part, the closing newline. A binary part longer
than RAM streams through `scpi_out_t.more`: below a threshold (USB: under a packet; USART0: `UART_REFILL_AT` bytes) the producer
moves the unsent rest to its buffer's start and adds the next piece, or returns the rest's length to end it; USB runs the
producer with interrupts on and applies its answer with them off. The loaders' `usb.c` keeps its own copy (byte-identical
loaders).

*Serial port.* `scpi_chan.c` cuts lines from the packets (the vendor interface and the CDC port each have a 320- and a 288-byte
buffer), runs them one reply at a time, round robin, and the reply goes to the link that sent the line. The line coding is stored
and ignored (the link has no rate); a host need not assert DTR.

## SCPI over USART0

The commands are in [scpi.md](scpi.md#over-ble-usart0); `src/uart_scpi.c` is hardware-free (`tests/test_uart_scpi.c`),
`src/uart_link.c` is the interrupt and the pins.

- *Line ring.* The RX interrupt feeds `line_rx.c` (the ring the loader's `update.c` used, now shared: 4 slots, 3 lines
  waiting in the main image, 32 in the loader; while the main image's are full, a line's `\n` and what follows wait
  in the DMA ring (`uart_rx.c` `room`, 2026-12-03: at 1.5 Mbaud the panel's batches lost lines, `-363`), up to `SCPI_LINE_MAX` = 256 characters). The main loop runs one line at a time through `scpi_execute()`.
- *RAM and the record buffer.* 1.8 KB of static RAM (line ring 1,028 B, reply buffer 512 B, TX ring 256 B, state),
  against the 0.1 KB the old `LOG?` handler held: headroom above the stack reservation is about 5.9 KB. Replies that
  point into the record buffer (`deep_buffer()`) are sent from it, so one link owns it at a time: a USART0 line waits
  while a USB reply is going out, `usb_poll()` is not run while a USART0 reply is (a screenshot over BLE holds USB off
  for its time, 0.3-1 s now), and no screen is drawn, deep read or decode started (`modes.c` `decode_allowed`) meanwhile.
- *Pacing.* DMA0 channel 3 sends a 1 KB ring (22 ms of line time) that the main loop fills, in chunks of at most 256 bytes,
  each ended by the USART's transmission-complete interrupt (one interrupt a chunk, not a byte; `uart_link.c`); a streamed reply (the
  screenshot's 3,840-byte blocks) reads its next block when 192 bytes of the last are left, 52 ms before the ring would
  run dry against a 20 ms read, because the bridge light-sleeps after 30 ms without UART data and drops what arrives
  then. The main loop sleeps (`WFI`) at most 1 ms, and the USART interrupt wakes it (about 1,000 passes a second idle).
- *Flow control.* The bridge's XOFF/XON stop new chunks (`uart_flow.c`, `uart_scpi_tx_peek`; the chunk in flight, 256 bytes at most,
  goes on); the flow bytes are removed by
  the DMA ring's reader (`uart_rx.c`, `ctl` callback) in the main loop, so the pause starts at the next main-loop pass (a few ms
  in a screenshot) and the 1 KB TX ring simply stays queued meanwhile. The state is two volatile flags written only in the main
  loop (`paused`, `resumed`) and a clock; the interrupt only reads `paused`. Before a jump into the loader `uart_link_stop_tx`
  waits for the last byte and turns the channel off (the loader sends by the CPU). `docs/scpi.md` "Flow control" has the numbers.
- *Flash stalls.* The settings write waits for a quiet moment (no USART0 line for 1 s, no reply going out); a
  loader-slot write only waits for no reply going out.
- *Screenshot over BLE.* Before the bridge fix, six tries lost the BLE link after 2 to 12 s even paced at 5 KB/s: the
  bridge read four low samples of its RX pin, 250 ms apart, as "scope off" and deep-slept, and a base64 stream is low
  about half the time. It now needs the line low for 1 ms (the fix went in with other bridge changes, so only the code
  and a simulation single it out).

## Decoder algorithm

`src/decode/` decodes the record, hardware-free (`tests/test_decode.c`): each channel is cut at mid-level (levels from
the extremes without the n/2000 outliers, hysteresis an eighth of the swing either side, at least 0.24 div of swing),
then UART (5-8 data bits, none/odd/even parity, 1-2 stop bits, idle high or inverted, baud set or detected from the
shortest pulses and snapped to a standard rate within 3 %), I2C (START, repeated START, STOP, address and R/W, ACK) or
SPI (mode 0-3, MSB or LSB first; no chip select, so words start after a clock gap of more than 2.5 periods). Minimum
samples: 4 per UART bit (set or detected), 4 per I2C or SPI clock period, with slow edges (40 % of a bit) and noise in
the tests; up to 200 frames per record (`dec_result.keep`: which, of a record past 8000 values). A longer record, our gateware's, is
thresholded in pieces, its levels from a histogram of the whole.

CAN's other polarity (`run_can`): the input's own way is decoded first and stands if one frame in it reads right to the end
(`dec_result.good`: CRC, delimiters and the 7 recessive bits of EOF). Only without one are the thresholded bits inverted in place, no
record read again, and decoded with a list of no items; if that has a good frame, the list is made from it. The rate found is
the same either way (`uart_bit_samples` takes pulses of both levels). Upside down a CAN signal hardly ever starts a frame: that takes 7
dominant bits, which only error flags have (`test_decode_fuzz`, a million random records, some 100,000 read as CAN, a tenth of
those another protocol's signal: 19,945 good frames, none upside down). The way found stays while neither has a good frame, for 20 running captures (10 s), so that a record without one doesn't
make the tag flicker. A pass over 65536 values is 0.4 to 1.9 million instructions for UART, up to 3.2 million for a busy bus at 4
samples a bit (emulated), against some 0.1 s for reading the record; running, a line that reads neither way gets the second pass
one capture in four, stopped always, as a long record is then decoded once.

For the screen, `decode_capture()` runs the chosen protocol and `decode_labels()` returns the last capture's frames in
the waveform's 300 columns (`src/decode_scpi.h`); `scope_ui.c` draws them as the strip above the soft keys. A frame that
starts under the tag is cut at its end (`ui_scope_dec_first`), the box open on that side; running, the list starts at
column 80 or there, whichever is further right.

## Settings storage

`src/settings.c` collects the modules' state into a 352-byte record in fifteen blocks (a record may hold `SLOG_MAX` = 1024 bytes since 2026-12-17, 256 up to 0.19.0, 128 before 2026-12-04): 48 bytes of settings, the trims' 64 (offset 48: `d0`, the unit tag and per range `db3`, `5A` and the two zero trims), at offset 112 the thermocouple's old eight bytes (until 2026-12-01): the first is Measure > Source Both since 2026-12-02 (0 or 1; more gives that block its defaults, one panel), the next two the generator's library shape (`settings_arb`, 2026-12-04: bits 0-6 the shape, bit 7 Arb chosen, a check byte `^ 0x5C`; `gen_shape` then holds sine, which older builds accept), then two of more switches (`settings_more`: bit 0 Trigger > Save on Single, bit 1 System > Colors High contrast, bit 2 Decode > View Table, all since 2026-12-03, bits 3-6 the meter's log interval, bit 7 the generator's 50 Ω load (2026-12-04), with a check byte `^ 0xC3`; old bytes, zeros or a failed check read as all off), then the references' three (below), any content accepted (a record whose meter function was the thermocouple starts in DC V) and at offset 120 the meter trend's span (1 byte, padded to 8; a record of 120 bytes or less gives the 1 min default), and at offset 128 the meter's voltage warning (2026-12-04: off, the DC and AC thresholds in volts, 0 the default, and the reading's colour; four spare bytes), at offset 136 Acquire's record length and Hi-res with a check, then Display > Persistence (2026-12-20: 1 Infinite, anything else Off), averaging (2026-12-20: bits 0-2 log2 of the number, 0 the default 8; bit 3 Average is the mode, which an older build shows as Sample; anything else reads as 0), Segments' number (2026-12-20: 0 the default 25, else 1 + its place in the list; whether they are on isn't kept) and since 2026-12-21 in its three spare bytes, which older builds write as zeros, each channel's Fine and fine V/div (`vdiv`, 12 bits a channel, `vdiv_code`: 0 off, 1-2700 a value, `FFF` on at a step; a value taken only where the core's `ch1_range` or `ch2_range` is its nearest step, which older builds load) (8 bytes, our gateware's: zeros are 8K, Sample and Off), and at offset 144 the trigger's type, condition, times, Nth edge, holdoff and second level with a check (24 bytes, `struct settings_trig`, our gateware's: zeros are Edge with OpenOSC's default times, holdoff off; since 2026-12-20 two of its spare bytes are switches, bit 0 Noise reject, bit 1 the edge Either (the core's edge byte then says rising), bit 2 the coupling LF reject (the core's then says AC), with a check byte `^ 0x39`, all off when it fails; since 2026-12-21 two more are the levels of a source at a fine V/div in counts of its range, as the nearest step's +-100 counts, which `trig_mv` and `level2` keep, may not reach them), and at offset 168 the trims found under our gateware with their unit tag and a check (64 bytes, `struct settings_own_trims`, 2026-12-19: zeros are none; `ilv` at 48 stays stock's, and the set of the gateware that isn't running is kept as stored, never applied), and at offset 232 the meter's 4-20 mA loop (16 bytes, 2026-12-20: its low value and its 20 mA value less 1000, both in tenths, unit and flags, so zeros are the default 0..100.0; `meterloop_valid` its check; six spare bytes), and at offset 248 two switches (2026-12-14: the triangle as the shape while `gen_shape` says ramp, which older builds play, and Decode > Format ASCII; each 0 or 1; then since 2026-12-21, in the first of its two spare bytes, which 0.20.0 to 0.21.1 write as zero and take with any content, Display > Interpolation: 1 Linear, anything else the default, Sinc; in the second, Decode > Show as Dec here), and at offset 252 the trigger point's place (2026-12-17: `tref`, 0 the centre, else 1 + `enum scope_tref`), then since 2026-12-21 in its three spare bytes, which older builds write as zeros, Timebase > Fine (`vernier`, 1 on) and a fine timebase (`tb_fine`, `timebase.h`'s 16 bits, 0 none; taken only where the core's `timebase` is its nearest step, which older builds load). At offset 256 is a block for later fields (32 bytes, `struct settings_ext`, 2026-12-21; owner: no more squeezing into spare bytes): the current clamp's factor (0 the default, 10 mV/A), the limit alarm's two limits in thousandths of its unit, mode and unit (all taken or, with any of them unknown, none: the alarm is off then), Dim after's 10 and 30 min (1 and 2, counting only while the core's `dim` is 3, 5 min, as 0.20.0 to 0.21.1 refuse a whole record with more there and dim after 5 min), since 2026-12-22 the two channels' vertical positions in counts from their defaults (CH1 0, CH2 -50; one off the screen: the default) and the trigger's two levels where they are past 4 div from 0 V, in counts of the source's range (the core and the trigger's block hold 4 div then, all an older build takes), 10 spare bytes written as zero and a check byte over all 31, 0 when they are all zero. A value a build doesn't know gives that field's default alone, so a later build puts new fields and choices in there without a new block. At offset 288 is the UART trigger's (24 bytes, `struct settings_serial`, 2026-12-23, under the same rules): whether it is the type (the trigger's block at 144 then says Edge, as older builds refuse a type they don't know), event, comparison, value, base, burst and idle time, zeros the defaults, 12 spare bytes and a check byte. At offset 312 is the generator's Timed shape (16 bytes, `struct settings_timed`, 2026-12-24): its high and low times, whether it is the shape (the core then says pulse) and a check byte, and in its first spare byte (offset 322) Display > Thin trace (1 on), which upstream keeps at offset 251. At offset 328 is the I2C trigger's (24 bytes, `struct settings_i2c`, 2026-12-25, the same way; upstream has it at 312): whether it is the type, `struct scope_i2c`'s values, SDA's channel, and the level of the channel that isn't the trigger's source in counts of its range; zeros the defaults, 4 spare bytes and a check byte. 0.20.0 to 0.21.1 load everything before offset 256, 0.22.0 and 0.23.0 before 288, 0.24.0 and 0.25.0 before 312, our 0.24.0 builds before 328, and drop the rest at their next save; downgrades matter back to 0.20.0 (owner). 0.19.0 reads 256 bytes at most and skips this record after a downgrade, as below (under stock's gateware the Acquire and trigger blocks, Interpolation and Thin trace are kept as stored too, [gateware-firmware.md](gateware-firmware.md)). 0.19.0 and older skip a record longer than they read (256 bytes; 128 before 2026-12-04) as damaged: after a downgrade they load the last short record still in the ring, or their defaults. A record of any length loads block by block (below), so trims set by hand before the tag (untagged) are adopted and tagged at the next save. At boot, after `scope_init`, `gen_init` and
`usb_start`, the modules' state is taken as the defaults; then the stored record, if valid, is applied through the same
setters the keys, menus and SCPI use, only where it differs (CH2 before its range and the trigger source, the source
and coupling before the level), and the meter's function is set before `modes_init` enters a screen. The horizontal
position (as columns at the saved timebase, so the time is exact) and the trigger coupling each took spare bytes of the
record (0 in older records), so the record version stayed 1.

Storage (since C1, 2026-11-30): the SPI0 data flash's **settings ring**, 16 sectors of 4 KB at `0x701000`-`0x710FFF`,
after a superblock at `0x700000` ("OSDF": magic, version, region table, FAT state 0 = stock's volume, CRC-32; written
once). Below it only the [meter logs and waveform records](#meter-log-and-waveform-records) (`0x200000`-`0x6FFFFF`) and the
FPGA image to install (`0x100000`-`0x1C4FFF`, `DF_GW_*`, only where stock's FAT marks the clusters free, [gateware.md](gateware.md#install-from-the-scope)) are written;
nothing below `0x100000` (stock's volume's boot sector, FAT, root and `SYSTEM/table.bin`), nothing else of stock's volume, and
nothing above the reference waveforms (`0x7EC000`) is ever written (`src/dataflash_policy.c`). It is the same append-only log as before (`src/settings_log.c`, hardware-free), now over
N units: each record is magic, sequence, version, length, the payload and a CRC-32, and the valid record with the
highest sequence wins. Records go to the unit of the newest one (each is programmed as header, payload and CRC, so none is built in RAM;
a cut between them leaves a torn record the CRC rejects and the scan skips by its header's length); when it cannot
hold another record the next unit is used, which was erased ahead of need (`slog_try_write` starts the erase of the
next unit right after the write that fills the current one and returns at once; a save that finds a unit still
erasing answers `SLOG_BUSY` and `settings_poll` tries again at its next pass, so the main loop never waits for a
sector erase; power-off and Restore defaults use the blocking `slog_write`). The ring is its own wear leveling:
a sector erases once per 12 saves (3 at the largest size), no unit is ever erased right after use. The boot scan reads the first 12 bytes of
every unit and walks only the two with the highest first sequence (about 5 ms at 15 MHz, half that at 30). A record is numbered past
every header the scan saw, torn ones too, or it could tie with an older unit's first record and fall out of those two.

*The data flash driver* (`src/dataflash.c`, hardware-free over `struct df_bus`; `src/spi_hw.c` is SPI0 as master,
mode 0, PCLK2/4 = 30 MHz with the clock tree the bootloader leaves (the datasheet allows 80 MHz for read, 104 MHz for the rest; `DATAFLASH_SCK_DIV=8` gives the earlier 15 MHz; signal integrity of PA5-PA7 at 30 MHz is a guess until checked), software NSS, polled): the commands it ever sends
are `9F`, `05`, `35`, `03`, `06` + `02`, `06` + `20`. Busy is read from the status register, never waited out by a
fixed delay; every wait feeds the watchdog and is bounded (program 20 ms, sector erase 2 s, against the datasheet's
4 ms and 800 ms), and the program is read back. `df_open` accepts the chip only as JEDEC `C8 40 17`, reads both
status registers, and finds or creates the superblock: a blank region (the superblock sector beyond its first 64 bytes
and the whole ring read as `FF`) gets one; a torn one of ours (bad CRC, damage inside its 64 bytes, ring blank) is
erased and written again; anything else leaves `DF_NOT_OURS`, and a program that does not read back (block protect
set) `DF_READ_ONLY`, with nothing written. `WRSR` is never sent, so the protection bits stay as stock left them.

*Where the settings come from* (`settings.c` `open_store`): at boot, if the chip passed the gate, the ring's newest record
is used; without the chip the settings are defaults at every boot and nothing is kept (layouts V2 and V3 have no
internal pages: the old ones at `0x0807B800`-`0x0807C7FF` lie inside loader slot B). The one-time copy of those pages into the
ring (C1) and the migration image's import were removed once the owner's unit had moved (tag `layout-v1-migration`).
`:DEBug:DFLASH?` ([scpi.md](scpi.md)) shows state, JEDEC, status registers, write times and the CRC of the newest record
in the ring. The ring has one more sector of ours past it: `0x711000`, erased, programmed and erased again by
`:DEBug:DFLASH:ETEST` (a quick check of the erase path), the only other address `dataflash_policy.c` allows.

A record of another version gives the defaults. The payload is a run of **blocks**, each
appended by a later build and never changed: the core (bytes 0-47: the scope, meter, generator, power and decode
settings), `ilv` (48-111), `tc` (112-119), the trend span (120), the voltage warning (128), Acquire (136), the trigger kinds (144), our gateware's trims (168), the 4-20 mA loop (232), the switches (248), the trigger point's place (252) and the fields since 2026-12-21 (256), `settings_blocks[]` in `settings_record.c`. A record of any length loads (`slog_read_any`,
`slog_merge`): the blocks lying whole inside it are copied over the boot defaults, the later ones keep the defaults
(an older record), the bytes past the struct are ignored (a newer build's record; the next save rewrites it at this
build's length), a block whose own check fails (`ilv_valid`) takes its defaults alone, and a bad
core refuses the whole record. This replaced exact-length reads, which dropped a 120-byte record's trims in a build that
knew 112 bytes. A record with a *foreign unit's* trims is handled after the load (`scope_ilv_foreign`, which
refuses trims tagged with another unit and passes untagged and all-zero ones), whatever its length. A ring sector holds 13 records (304 bytes with header and CRC).

Writing is lazy: the settings are compared every 250 ms, and written once nothing has changed for 3 s, no key is down,
no USB reply is going out, no command line has come over USB or USART0 for 1 s, and the power box is not up (these
conditions date from the internal flash, where an erase stalled the CPU for 45 ms typically and 800 ms at most; they
are kept). An append to the ring takes the scan (a few ms of SPI with interrupts running) and three or four page programs
(0.5 ms each typical, 4 ms at most); the internal fallback still stalls the CPU in an erase. Every way off (power key, auto
off, low battery) writes a pending change first. The log shows each write and its time (`settings: saved to data
flash, ... us`). The flash ranges each image may write are in `src/flash_policy.c` and `src/dataflash_policy.c`
([loader-and-updates.md](loader-and-updates.md)).

## Screenshots

*What `DISP:DATA? PNG` reads (checked in `debug_scpi.c`, 2026-11-30).* Not the MCU's frame buffer: the composed screen, read back from the FPGA
(regs `A0`-`A5`, 40 blocks of 1,920 RGB565 pixels), so it holds the MCU layer (the frame sent through the LCD data register, pixel value 0 transparent)
merged by the FPGA with its own layer: the graticule, the traces and anything else it draws, coloured from the same palette registers. Black is
the FPGA's background, white and the 13 UI colours (`C0`-`CC`) and `CD` (the grid) are the rest: 16 colours at most, *if* the FPGA draws only those
(a guess until the first shots say `inexact=0`; any other colour is given the nearest of the 16 and counted).

*The PNG.* `png_enc.c` (hardware-free; `tests/test_png_enc.c`, read back by `test_png_enc.py` with zlib: every chunk CRC, the Adler-32, the pixels):
320x240, colour type 3, bit depth 4, `PLTE` of the 16 colours (black, white, `C0`-`CC`, `CD`; RGB565 widened as `screenpng.py` did), filter 0,
one IDAT chunk per 6-row block (40; the length of a chunk is only known when its block is encoded), our own deflate: fixed Huffman codes, matches only of
distance 1 (a run) and of 161 (the scanline above, its filter byte included), each row its own block and stored instead when that is smaller
(noise). The previous scanline (161 bytes) is all the history. About 0.7 KB of code (`png_rows` 648 B, `tokens` 232 B in `-Os`), no zlib or miniz. Worst case
(every row stored): 40,431 bytes, which a slot of 10 sectors holds with 270 bytes to spare (`PNG_FILE_MAX` 40,600, asserted in `shots.c`; 400 random
images in the test stay under it). Sizes of the host build's preview screens (mock FPGA layer): scope 8.7 KB, menus 5.3-7.1 KB, meter 3.7-5.8 KB,
generator 4.6-5.4 KB, loader and power box 2.1-4.5 KB; flat images 1.6 KB (the 40 chunks and 240 copies).

*The job* (`scrpng.c`, hardware-free over `struct scrpng_hw`): `begin` (waits for the last DMA frame, `A5` = 1), 100 ms to settle, then one block a step:
trigger, 1,920 reads of `A3` in chunks of 80 (160 bytes of stack) mapped to indices (exact match in the 16, a cache of the last pixel, else the
nearest), 6 rows encoded, a piece of at most 1,280 bytes at the buffer's start (after a reserve the caller keeps, for `usb.c`'s unsent rest), `end` after the
last. All state is the first 3,200 bytes of the record buffer (the piece, the palette, `struct png_enc`, the 960 bytes of indices) and 40 bytes of statics,
so the record buffer must be free: `DISP:DATA? PNG` is refused during a save, and a save is refused (toast `Busy, try again`) while a reply streams or Self calibration runs.

*Save key* (`modes.c`, on every screen and state; `shots.c`, hardware-free over `dataflash.h` and `scrpng.h`, `tests/test_shots.c` on the fake chip and a fake
read-back). Map of our region:

| Range | Contents |
|---|---|
| `0x700000` | superblock (one sector) |
| `0x701000`-`0x710FFF` | settings ring (16 sectors) |
| `0x711000` | the test sector of `:DEBug:DFLASH:ETEST` |
| `0x712000`-`0x7E3FFF` | 21 screenshot slots of 10 sectors (`0xA000` each, `DF_SHOT_*`) |
| `0x7E4000`-`0x7EBFFF` | reference waveforms R1-R4, two sectors each (`DF_REF_*`, [below](#reference-waveforms)) |
| `0x7EC000`-`0x7FFFFF` | reserved, erased |

and below it, in clusters stock's FAT marks free: the meter logs `0x200000`-`0x606FFF` (`DF_MLOG_*`), the decode logs `0x607000`-`0x696FFF` (`DF_DLOG_*`) and the waveform records
`0x697000`-`0x6FFFFF` (`DF_WAVE_*`), [below](#meter-log-and-waveform-records).

A slot: page 0 is the 80-byte header, programmed last: magic `OSSH`, version 1, sequence number, uptime ms of the key press, screen name (8), the PNG's
length and CRC-32, the count of inexact pixels, a CRC-32 of the header; the PNG follows from `+0x100` as it is made, a piece (one block) at a time, two pages a
pass. A slot without a valid header is not a shot, so a power cut at any point leaves the old shots whole and the new slot invalid (sectors erased before the first
page, the header the commit; the test cuts at 637 points with both tear models). The readable shots are the newest 20 by sequence; slots are used round-robin and the
21st is always the one after the newest, erased ahead so that the next save has nothing to erase.

*No tearing, no stall.* The picture is read from the FPGA, so the frame buffer is not involved; what must not change is the FPGA's copy: `shots_request()` runs in the
key handler, before the same pass's draw, and from then `shots_busy()` keeps `modes_draw()` off (`main.c`) and the commands waiting (`usb_poll`, `uart_scpi_poll`: they
use the record buffer; the power box and power-off abort the save, they draw). Each main-loop pass does one thing: a settle poll, one block (about 1,920 reads and 6 rows
encoded), two pages of the file, a blank check of 2 KB, or an erase poll; the erase is never waited out (`df_erase_start`, `df_busy`), and a settings-ring erase running
makes the save wait a pass instead of blocking on it. Settings writes wait while a save or the erase after it runs (`shots_active()`). Expected: the screen is held for the
settle (100 ms) plus 40 blocks (the read-back is not timed on the scope: `DISP:DATA? PNG` took about 0.9 s over USB, mostly the transfer) plus the writes
(a 5 KB file is 10 passes): about 0.3-0.6 s, and the longest pass a block's read-back (several ms). If the slot is not yet blank (boot, a failed erase, a save right
after a save) the frame is held through the erase too, up to 0.3-0.5 s more.

*Readers.* `MMEM:DATA?` checks the file's CRC-32 (reads up to 40 KB, 11 ms at 30 MHz), then streams it as an IEEE block in 3,840-byte pieces; a reader pins its slot (found by
slot, not index): its erase and the save that needs it wait, a Clear is refused, and a reader that is silent for 60 s is dropped.

**Hardware assumptions** (checks: `todo.md`, "Screenshot checks"): the composed read-back holds only the 16 colours (guess: `inexact` in `:SAVe:SHOT:STATus?` counts the
rest); the FPGA keeps its picture still while `A5` = 1 and no frame is sent, running traces included (stock's own screenshot does the same); the read-back's 100 ms
settle (copied from the old query) is enough and no more is needed; 1,920 reads of `A3` take a few ms (not timed); sector erase 15-31 ms (measured by the owner, up to
800 ms by the datasheet); page program 0.5 ms typical, 4 ms at most (datasheet); SPI at 30 MHz: read 03h is allowed 80 MHz, every other command 104 MHz (GD25Q64E AC
table 8.6) while the signal integrity of PA5-PA7 at 30 MHz is a guess (a bad read shows as a failed read-back or a JEDEC mismatch; `-DDATAFLASH_SCK_DIV=8` is the way
back); a fixed-Huffman block per row with matches to the row above is a valid stream for every decoder (zlib reads the test files).

## Reference waveforms

R1-R4 (`src/refs.c`, hardware-free over `dataflash.h`, `tests/test_refs.c` on the fake chip; `src/refs_app.c` the scope's side and
`:REFerence`). A reference is a channel's **screen readout** as `:DEBug:WAVe:SCReen<n>?` gives it: 300 columns of a (max, min) pair of
int8 counts above the screen's centre, 25 a division, the channel's position included (checked on the scope: an idle input reads
+49.5 at +2 div, -25.2 at -1 div). So it is drawn where it was seen, whatever the V/div, position or timebase are now; it keeps the
settings it was taken at (channel, range, probe, timebase, position, horizontal position: `:REFerence<n>:SETup?`, the Save toast).
One taken at a fine V/div is magnified as it was then, by its range over that V/div (header bytes 26-27, `vdiv_code`).
*Follow* redraws a count c at `pos_now + (c - pos_then) * gain`, gain the V/div at the tip then over now (`refs_app_scale`,
`scope_screen.c` `ref_y`); a column the readout clipped at the save (127 or -128) is left out then. Checked on the scope
(`refcheck.py`): saved at 0.5 V/div +2 div, drawn at 1 V/div -1 div within 0.5 px.

*The FPGA's own slots don't draw.* Stock loads slots with `72` (slot), `73` (gate), `74` (column words) and shows them with mask `75`
([fpga-registers.md](re/fpga-registers.md#reference-waveforms)). Loaded as stock does, with `75` at 1, 15 or 255, `77` at 0 or
`0x400` and `03` at 7, nothing showed, on the screen or the read-back (2026-12-02). The firmware draws them instead, in violet
(`UI_VIOLET`, CB) on the MCU layer under the markers, panels and menus, each column joined to the one before, `Rn` at the right end.
Under our gateware the first two shown are loaded into its two reference slots as those columns and drawn there, in
the same place and colour; the MCU draws the rest and every tag ([gateware-firmware.md](gateware-firmware.md#references)).

*Storage.* Each reference has two sectors used in turn. A sector: a 32-byte header at +0 (magic `OREF`, sequence, kind 1 trace or
0 cleared, channel, range, probe, timebase, position, horizontal position, the points' CRC-32, a CRC-32 of the header), the 600
points from +0x100. A save programs the spare sector, points first and the header last, so a cut leaves the old reference (the
test cuts at 129 points with both tear models); the valid header with the higher sequence wins. Clear writes a cleared header the
same way. The old sector becomes the spare: `refs_poll` checks its first 856 bytes blank and erases it if not, one step a
main-loop pass, never waiting (`df_erase_start`, `df_busy`; not during a screenshot's writes; three failed erases leave that
reference read-only). A save while its spare is not ready yet (within about 30 ms of the last save to it) is refused (`R1: busy, try again`).
Settings writes wait while a spare is pending (`res_flash_may_write`).

*No RAM for the points.* Written when the statics ended about 680 B below the stack reservation (drawing in bands has freed
30 KB since), so nothing but the headers is kept (about 100 B): every redraw reads a shown reference back in 60-byte chunks (600 bytes at 30 MHz, about 0.2 ms), and a frame waits while
an erase runs on the chip and a reference is shown (`res_may_draw`). A save reads the screen into the record buffer: the menu's
Save checks it is free (`res_record_may_read`, else `R1: busy, try again`).

*Settings.* Which references show, which follow and the menu's source are kept in the settings record's `refs` (bits 0-3
shown, 4-7 follow) and `refs_more` (bit 0 source CH2) with `refs_check` (`refs ^ 0xA5`, also `^ 0x5A` with the source bit; all
zero for none): the last three bytes of the removed thermocouple's block, which 0.7-0.9 wrote with other content, so bytes
failing the check read as none shown (`settings_refs`, `test_record`). The record's length
did not change then (builds before 2026-12-04 refuse a record longer than 128 bytes).

## Clock

`src/clock.c` (hardware-free, `tests/test_clock.c`), its commands in `src/clock_scpi.c`. Nothing keeps time while the scope is
off: the RTC could run from the LSE crystal, but PC14/PC15, its only pins, are key-matrix lines (no crystal fitted;
`docs/re/bringup-notes.md`), and the internal 40 kHz oscillator is no clock (whether VBAT stays powered was not checked).
So the time is a UTC
base set over SCPI and carried on by the ms clock (the HSE crystal), rebased hourly so the ms clock's wrap never shows, with
the offset east of UTC in minutes and a *stamp*: the UTC at which a host set it. Set by
- host tools when they connect: `tools/host/hds25s.py` (`HDS25S.sync_clock`, by default on the links it opens, so `oscm.py`,
  `hds.py`, `oscupdate.py` and the others; our panel did too until 2026-12-11), each sending
  `:SYSTem:CLOCk:SYNC? <utc>,<offset>,<utc>`;
- the BLE bridge, whose clock runs on in deep sleep (the ESP32-C3's RTC timer, from its internal 136 kHz RC: drifts, so the
  newest host setting wins): 2 s after it starts (the scope's power-on wakes it), 2 s after a BLE host leaves, and every
  10 min with none connected, it sends its time with its stamp and takes the reply (`bridge/main/clocksync.h`,
  [bridge-ota.md](bridge-ota.md#clock));
- `:SYSTem:DATE`/`:TIME` by hand (the stamp is then the new time).
`clock_sync` keeps the newer stamp: a scope just switched on (no time) takes the bridge's; a time a host set over USB reaches
the bridge at its next sync. The time goes into each stored file's date and time (the drive's directory entries: the meter
log's start, the shot's key press, the record's Save; files from before a time was set keep 2026-11-30, the fixed files the
time of the drive's list), the meter log's CSV header, About (rebuilt each second while open: `sysmenu_about_tick`) and
`INFO.TXT` (`time=`). Not on the screens (owner). `tools/clockcheck.py` measures it against a computer to about 0.1 s.

## Decode log

`dlog.c` (hardware-free over the data-flash driver, host test `test_dlog.c`) and `dlog_app.c` (the glue). Region `0x607000`-`0x696FFF`
(144 sectors, between the meter logs and the waveform records; until the merge of FreeHDS 0.23.0 it was `0x170000`-`0x1FFFFF`, where the FPGA image is kept now). A ring of tagged 4 KB
sectors like `mlog.c` (tag: magic `OSDL`, session, index, start, protocol, format, CRC-32); records `len,type,flags,body,check`
never cross a sector and are protected by a 2-byte CRC, so a torn record ends the parse (no commit byte). Frames go into a 3 KB
RAM queue and are flushed in 256-byte chunks at 128 queued bytes or after 250 ms; the next sector is blank-checked and erased
ahead without waiting. The deep read's idle hook (`deep_set_idle`) programs flash during the FPGA wait. Timestamps: the µs clock
(`df_now_us`) stamps the end of each read, the record's start is that minus samples/rate; the stretch between a record's end and
the next one's start is a dead window, counted in the gap records. **Found on the bench (2026-12-20):** a read of a running
acquisition needs a whole record after the last restart, or the pause freezes new samples in front of the old record's tail
(the log saw the same frames again and again); `deep_set_fresh` makes the read wait for it (zoyi's lease already did). The
cycle is still about 1.6-2x the record, so coverage is 45-60 %. Against a counter sent every 20 ms, the logged times fit a line
within +-3 ms and no frame is repeated. The USB drive lists each log as `DLOGnnn.BIN` (`usb_files.c`, `vfat.c`: 9 regions of 72 clusters after the waveform CSVs, `dlog_read_bytes`; the FAT grew from 156 to 159 sectors). A bug found the same day: `dlog_list` had room for 8 logs but a running ninth makes
nine (`DLOG_VIEWS`), which smashed the stack of `DEC:LOG:STAT?`.

## Meter log and waveform records

*Where* (owner, 2026-12-03). Stock's FAT volume nominally spans the whole chip (MBR partition at `0x3F000`, 4 KB sectors, 1,985
of them) but holds 8 KB: the `SYSTEM` directory and `TABLE.BIN` (2,108 bytes), both below `0x48000`. Its free clusters up to
`0x16EFFF` still hold old bytes (deleted saves or an earlier format, *likely*); from `0x16F000` the chip was blank. The owner gave
`0x100000`-`0x6FFFFF` to logs; they start at `0x200000` so that not even those old bytes are erased. Stock is not coming back
without SWD, and a stock that did would find its FAT intact (it marks those clusters free and would write over them).

*Meter logs* (`src/mlog.c`, hardware-free over `dataflash.h`, `tests/test_mlog.c` on the fake chip; `src/logs_app.c` feeds them).
1,031 sectors (`0x200000`-`0x606FFF`) form a ring written in order and shared by up to 20 logs. Each sector starts with a 28-byte
tag (magic `OSML`, the log's session, the sector's index in the log with the interval index, the log's start in local seconds
(0: no time was set; the CSV header and the file's date), 8 spare bytes, a CRC-32 at 24; `OSMT` tags of 16 bytes, before the
start time, are ignored: never released), then 339 rows of 12 bytes:
the value (float, base units; `9.9e37` over range, `9.91e37` no reading), tenths of a second since the start (27 bits) with the
function (5 bits; 30 and 31 are a current clamp's amperes, DC and AC, which versions to 0.21.1 show as `?`), and a CRC-32 over both seeded with the session, programmed in a second step. A row whose check is blank was never
written; one whose check fails was torn by a power cut and ends the log. At boot every tag is read (1,031 reads of 28 bytes): the
newest 20 sessions are the logs, each the chain of its sectors in ring order from its lowest index, the rows of the last found by
a binary search; the next sector goes after the newest tag, and the next session after the highest (sessions are never reused). A
new log starts there; before a sector is used it is checked blank and erased if not (polled, two passes of 2 KB a sector;
`mlog_active()` holds settings writes), the one after the sector being filled as soon as that gets its first row (after the row:
the step may drop older logs). Erasing a sector of an older log (only when the erase starts, so a start given up earlier
changes nothing) takes that sector and the ones before it from the log (its first kept row moves on, `mlog_view.first`; the
drive's line numbers count from it, the times from the log's own start; a mounted copy gets a medium error for the lost rows,
and the drive keeps its list until the next change); a log with none left goes, and a 21st log drops the oldest at its first
row. The log's time is summed from the ms clock's steps each pass, so the clock's wrap at 49.7 days does not touch it. A row due while the next sector is not ready yet waits for it, and a late pass
writes one row, not a burst. A log holds 397,986 rows (every sector but one) and also ends when its time passes 155 days. The
value is the latest frame's, not the screen's (no relative or hold), with `have` only while U15's link is up and no switch runs.
The log stops when the meter screen is left (U15 is suspended there), and auto off waits while it runs. The interval is
`settings_more` bits 3-6 (0 = 1 s; 0.14 masks them off).

*Waveform records* (`src/waves.c`, hardware-free over `dataflash.h` and a record reader, `tests/test_waves.c`). A Save on the
scope screen while stopped (not roll) asks for the record beside the shot (`logs_app_saved`): its number and time (the shot
header's), the channels on, the record length, rate, trigger sample, V/div at the record's range with the probe, and positions.
Once the shot is stored (`shots_busy()` false) and it is still listed, the record buffer is lent (`res_wave_may_read`): each
channel is read with `deep_read` and programmed two pages a pass, then a 64-byte header (magic `OSWV`, version, its own
sequence, the shot's number and time, the metadata, the data's CRC-32, a CRC-32 of the header) last. Until then `waves_busy()`
holds the commands and a second Save off, as a shot does (`res.c`). Pressing Run, another capture ending (`scope_info.stops`
changed since the Save), leaving the scope screen (the meter's trend lives at the end of the record buffer), a read that fails
or a shot that failed drops it. 21 slots of 5 sectors used round-robin, the one after the newest erased ahead: 20 kept, as the shots. A record belongs to the
shot with the same number and time, so a cleared shot list (numbers from 1 again) never pairs with old records.

## UI toolkit

`src/ui/`: drawing, fonts, widgets and menus on the same 4-bpp frame the flush sends, all hardware-free and
host-tested. The layout and workflow follow [OpenOSC](https://github.com/bve/OpenOSC)'s closely (20-px status bar with
a state pill, four soft-key cards of 76 px over F1-F4, menu rows with the name left and the value right, the field
being edited shown in place); the code is our own.

| File | Contents |
|---|---|
| `gfx.c` | Pixels, lines (fast horizontal and vertical paths), rectangles, fills, a clip rectangle, text, the standard palette (the main image sends `src/scheme.c`'s live copy: Standard or High contrast, C2, C3 and C7 fixed as the FPGA uses them; `test_scheme` checks the text contrast), dirty-row tracking for a later partial flush, the draw timing hook (`gfx_prof_*`); glyph rows are blitted by masked word writes |
| `fonts_text.c` | Generated by `tools/ui_fonts.py`: the main image's two text fonts, Adobe Helvetica from X11's bitmaps (xorg/font/adobe-75dpi and adobe-100dpi 1.0.4; licence `src/ui/COPYING-AdobeHelvetica.txt`), hand-drawn, every stroke 1 px (Plex's hints mixed 1 and 2 px stems: `tools/font_stems.py`); Ω from Symbol, the arrows, triangles and icons ours: `font_small` (`helvR12` 75 dpi, 12 px, cap 9: titles, labels, the top bars, strips, a card value too wide at 14) and `font_medium` (`helvR10` 100 dpi, 14 px, cap 11: values, rows, boxes); one font per item, no bold (owner, 2026-12-05); `font_plex_unit`, Plex Medium 30 px for the meter's unit (the prefixes, V, A, Ω, F, Hz). `fonts.h` maps the names; the loader (`FLASH_FOR_LOADER`) keeps the X11 fonts. Stored without the blank rows above and below each glyph and in as many bytes a row as its width needs (`trim_rows`, 2026-12-25: 3.9 KB with widths and places, was 8.1), found through `place[]`: text takes about 20 % fewer instructions, no glyph more (emulated) |
| `fonts.c` | Generated by `tools/ui_fonts.py`: `font_fixed_small` (6x10) and `font_fixed_medium` (7x13 bold), the loader's, from X11 misc-fixed (public domain, [xorg/font/misc-misc](https://gitlab.freedesktop.org/xorg/font/misc-misc)), plus µ, Ω, °, ±, arrows, triangles and our trigger-edge glyphs; `font_large`, our own 36x64 seven-segment digits for the meter's reading (a narrower minus, so `-199.99 mV` fits), kept without its repeats since 2026-12-25 (762 bytes of rows and map instead of 5,760): the 46 different rows once, and a map (`share_rows`) from a glyph and a row to one of them; `glyph_zoom` fills a run of equal rows as one block, so the meter's first frame takes 198k instructions, not 289k (`drawprof.py`) |
| `widgets.c` | Status bar (its `U`, `B`, `G` pills: `ui_link_marks`), soft keys (OpenOSC's 32-row cards on every screen: filled when live, the selected one in the colour of what it moves with black text, a value too wide at 14 px in the 12: `ui_card_value_font`; one line below 26 rows), the meter's digits (one height for every reading; a leading 1 as a half digit) and trend graph, message box, toast, the progress bar and box (power-off, Auto Setup, loader), fixed-point number editor (digits, or for a `ui_num_t` with `grid` Up/Down on the 1-2-...-9 x 10^n grid, `ui_grid_step`: the generator frequency, OpenOSC #38; the menu and `gen_ui.c` re-read the applied value after each step, so a shape's limit shows) |
| `scope_screen.c` | The scope's whole screen from a plain view struct the application fills (the last drawn view is kept as a 64-bit hash, `gfx_view_hash`, so it redraws only on change) |
| `meter_screen.c` | The meter's whole screen the same way: status bar, state row, digits, the unit (under them at the right in the big view), Min/Avg/Max, trend; unit glyphs and a reading's share of its range (`modes.c`) |
| `gen_screen.c`, `loader_screen.c` | The generator screen and the loader's screen, the same way |
| `menu.c`, `menu_scope.c` | Menu engine over static tables; Settings (channels, trigger, timebase, acquire, measure, decode, display, generator, system) and the Analyze menu. A page may name rows for F1-F3 to jump to (Settings, Analyze). Values stay in the application, read and written through callbacks by id |

**Screen.** The FPGA draws the graticule at x 10-311, y 19-220, so the status bar takes rows 0-18 and the scope
readouts rows 221-239. Menus and card keys (30 px) are drawn over the waveform area: any non-zero pixel is opaque
there. Pixel value 0 leaves the FPGA layer visible. There is no blending (a 4-bit palette and one key colour), and
the FPGA can't take dense patterns in our layer: a checkerboard over a panel or the soft keys came back garbled
(2026-12-02: the read-back screen, BMP and PNG alike, repeated the top quarter in shifted bands), while alternate whole
rows read back clean: the [run limit](#run-limit). A see-through menu
built on alternate rows was removed again (owner, 2026-12-02: little gain for a second drawing path).

**Palette** (`gfx_palette`, regs `C0`-`CC` for values 3-15; 0 transparent, 1 white, 2 black are fixed). The FPGA colours
its own layer from the same registers: screenshots of the scope screen show the CH1 trace in `C2` (`FF20`) and the grid
in `C7` (`4A69`) and `CD` (`9CD3`), exact stock values, and `CD` cannot even be reached from a pixel. So `C2`, `C7`
and `CD` keep stock's colours, and `C3` too (stock's CH2 colour; the CH2 trace is *likely* drawn in it, not yet
seen). Every screen loads this palette.

| Value | Reg | Name | Colour | Use |
|---|---|---|---|---|
| 3 | `C0` | `UI_BG` | `#0B1120` | Bars, screen background |
| 4 | `C1` | `UI_PANEL` | `#18243A` | Menu and panel surface |
| 5 | `C2` | `UI_CH1` | `#FFE700` | Channel 1; the FPGA's CH1 trace (stock's) |
| 6 | `C3` | `UI_CH2` | `#6BC7F7` | Channel 2 (stock's; likely the CH2 trace) |
| 7 | `C4` | `UI_SELECT` | `#24507E` | Selected row, selected key |
| 8 | `C5` | `UI_TEXT` | `#E2E8F0` | Text |
| 9 | `C6` | `UI_MUTED` | `#8B9AB0` | Labels, secondary text |
| 10 | `C7` | `UI_FRAME` | `#4A4D4A` | Borders, inert keys; the FPGA's grid (stock's) |
| 11 | `C8` | `UI_ACCENT` | `#FB923C` | Focus (title, selected value, cursor digit), generator |
| 12 | `C9` | `UI_GREEN` | `#4ADE80` | RUN, ON |
| 13 | `CA` | `UI_RED` | `#EF4444` | STOP, errors, current mode |
| 14 | `CB` | `UI_VIOLET` | `#A78BFA` | Math, reference |
| 15 | `CC` | `UI_PINK` | `#F472B6` | Cursors |
| - | `CD` | - | `#9C9A9C` | The FPGA's grid only (stock's) |
