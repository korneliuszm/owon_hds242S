# Firmware for FreeHDS's gateware (package F)

How the main image drives our gateware ([gateware-plan.md](gateware-plan.md) row F) while it keeps driving stock's
exactly as today. Written 2026-12-18; steps 1 (the cut), 2 (the host harness) and 3 (our backend) are built, the rest
not yet. Released since 0.21.0; stock's FPGA image runs as before.

## One image, chosen at boot

- **Our ID registers decide:** after `fpga_wait_ready`, `00`, `04` and `49` read `FH`, `DS` and 1, in that order,
  only under our gateware ([gateware-registers.md](gateware-registers.md)). Anything else is stock's, driven as today.
- **Under stock nothing changes:** the register trace of every `tools/regtrace.py` scenario stays identical, and
  `tools/scope_boot_check.py` still reports 0 differences.
- **No second build:** a unit switches gateware with a flash write and a reload (stage 3 onwards), and its main image
  must follow without a firmware update, or a failed gateware update would leave a firmware that can't drive the
  gateware the FPGA fell back to.

## Where the cut goes

Most of stock's indexes stay ours: the display (`01`-`03`, `49`, `A0`-`A5`, palette, `FC`), the buzzer and backlight
(`AB`, `AD`) and the generator (`54`, `56`, `5B`, `80`-`90`, `B8`). So `lcd.c`, `beep.c`, the screenshot code and
`gen.c` stay one copy; ours needs only UNLOCK and OPEN first (and OPEN bit 4 around the generator).

The rest is the scope's register-level code: `scope.c`'s writes, `scope_meas.c` and `deepread.c` before the cut.
`scope.h` stays the interface the UI, SCPI and settings use. Behind it:

| File | What |
|---|---|
| `scope.c` | the policy, shared: settings, ranges, timebases, trigger levels in volts, run/stop/single state, what the UI asks |
| `scope_hw_stock.c` | today's register writes and reads, moved unchanged, behind a small backend interface (built) |
| `scope_hw_fh.c` | the same interface on our registers: acquisition, trigger, record, trace view, measurements, counters |

The backend is a `const` table of functions chosen once at boot (one indirection a call, no branches spread through
`scope.c`). What only our gateware has (64K points, segments, more trigger kinds) is asked through capability calls,
so the UI and SCPI offer it only when present.

### The interface as built (step 1)

`src/scope_hw.h`: `struct scope_hw`, and `scope_hw`, the one in use. `scope.c` owns the state (`struct scope_core sc`
in `scope_priv.h`: channels, trigger, timebase set and applied, run, pause, display layers, the window's position, the
capture and the stopped pan, `scope_info`); it changes the state, then tells the backend what changed. It also keeps
the front end's values from the calibration record and the trims (`scope_fe_*`: trims, position DAC, ADC phase,
couplings, gain codes, attenuators, interleave offset and clip), in stock's units, which ours takes as they are
(VRT_TRIM, FE_POS, FE_LINES, FE_ATT, VRT_OFFSET, VRT_CLIP).

| Call | What it does |
|---|---|
| `depth` | record points per channel: the most a capture of the format holds (stock 8000; ours up to 64K), the stored record's while stopped |
| `hlimits`, `rate_hz`, `trig_step_ns` | ours only (NULL under stock): the horizontal position's limits, the next capture's rate and its trigger's time step, which follow the record length |
| `zooms(tb)` | ours (NULL in stock's): whether the stored record can be drawn at a timebase; `view` then draws a stopped one at the timebase and positions set |
| `init` | the boot setup after `fpga_wait_ready`; stock's calls back `scope_priv_setup` for the full setups in its order |
| `poll` | every main-loop pass: stopped, triggered, CH1's max and min; and what the gateware needs each pass |
| `relay_poll`, `relay_release` | end an attenuator relay pulse when due, or now |
| `channel(ch)` | a channel's whole front end and its trigger levels (range, gain, attenuator, coupling, position) |
| `position(ch)` | a channel's position, then its levels |
| `ch2(on)` | CH2 switched on or off: the front end for the new channel set |
| `input`, `bwl` | the couplings; the bandwidth limits |
| `trims(d0, z1, z2)` | the interleave and zero trims, with what moved |
| `levels(ch)`, `trigger` | a channel's trigger levels; source, edge, sweep and coupling |
| `can_persist`, `persist(on)`, `clear` | ours (NULL in stock's): persistence, and dropping what has added up on the screen |
| `can_sinc`, `sinc(on)` | ours (NULL in stock's): the sin(x)/x curve or straight lines ([Interpolation](#interpolation)) |
| `can_thin`, `thin(on)` | ours (NULL in stock's): the pen of one pixel ([Thin trace](#thin-trace)) |
| `force`, `run(on)`, `peak(on)` | a trigger now; start or stop, the setup kept (never waits); peak detect or sample |
| `stop_soon`, `busy_ms`, `has_record` | ours (NULL in stock's): a Stop that lets a capture writing over the shown record finish; that capture's time left; a record to show |
| `capture` | a full acquisition setup at the timebase, position and layers set, started |
| `layers` | the display layers (`03`, the same register in ours) |
| `view` | stopped or paused: the screen's window over the stored record |
| `window`, `measure`, `screen` | `scope_window`, `scope_measure`, `scope_read_screen` |
| `record`, `wait_stop` | the whole record of a channel (`deep_read`); after a pause, until the acquisition has stopped |
| `trace` | `scope_trace`: the first register writes, for SWD and the boot check |

`scope_hw_choose` (`scope_hw.c`) reads `00`, `04` and `49` at the start of `scope_init` (`scope_hw_read_ours`, which
`gateware.c` uses too): ours for `FH`, `DS`, 1, stock's for anything else. Until step 3 ours also got stock's backend,
which was wrong to call harmless: only the ADC, front-end and generator groups obey the lock, while the capture,
readout, trace view and vertical scaling take any write. With step 3 stock's backend never runs on ours.
`tests/test_scope_hw.c` holds the choice. Under stock the cut changed nothing: regtrace's FPGA writes and the results
of its scope scenario are identical in every scenario, blank or plausible record (regtrace hooks writes, not reads:
the reads differ by the ID reads, now three); the full trace differs only in the USART0 receive buffer's RAM address
(DMA0 channel 4), as the scope's state moved from `.bss` to `.data`.

## Fast flash

19.3 KB of the zero-wait flash was free before the cut (`_fast_end` `0x0803B478`, 2026-12-18), 18.8 KB after it
(`0x0803B660`: the table, its calls and the shared values cost 488 B), 14.3 KB after step 3 (`0x0803C6E8`: our backend
is 4,232 B, all hot), 13.4 KB with the trigger delay, the finer step, the counters' levels and the review's fixes
(`0x0803CA98`; Auto Setup's and self calibration's checks are in other files), 11.6 KB after step 4 (`0x0803D280`;
`0x0803D2B0` with the bench fixes), 7.8 KB after step 5 (`0x0803E0C8`: the measurements, high resolution, record lengths
and their streaming over SCPI, 3,608 B), 7.0 KB with its review's fixes and the references (`0x0803E410`), 6.4 KB with
the review of 87afb7f9 and 1ae19d28 (`0x0803E650`: the waiting Stop, the lease's wait), 3.8 KB with the trigger kinds
and holdoff (`0x0803F0A0`: 2,640 B, mostly the Trigger page's rows, the kinds' registers and the screen's glyphs; the
SCPI setters, their queries and the settings code are `SLOW` or cold; `0x0803F130` with the review of 316c12f7), 4.1 KB
with the review of 3b7d0776 (`0x0803EF90`: the kinds' register writes, the trigger step, `TRIG:MODE?` and half the
Trigger page's row rebuild moved to `SLOW`, 416 B), 4.0 KB with the review of c322ef60 (`0x0803F028`: the decoder's wait
for a fresh record and the waiting Stop's message, 152 B). Stock's register-level code is about 16 KB of `scope.c`,
`scope_meas.c` and `deepread.c` together with their policy. Ours goes in hot; if the two no longer fit, stock's backend
joins `COLD_FILES` (only a unit still on stock's gateware runs it), judged by the bytes executed past `0x08040000` in
regtrace's `ui` scenario ([internals.md](internals.md)), not by guess.

## Tests

- **Stock's side:** `tools/regtrace.py old.elf new.elf` after each step: identical.
- **Ours:** the gateware's core, built by Verilator as a C++ model without pads, linked into a host test whose
  `fpga_read`/`fpga_write` run the model's bus a clock at a time. The host tests drive `scope_hw_fh.c` through
  `scope.h` with a known ADC stream: boot, every range, captures and triggers, the trace view, 600 points,
  measurements and counters, the generator; the results are checked against the gateware's own Python models.

## The host harness (step 2)

`gateware/sim/host/`: `fh_host.v` is `fh_core` with the panel's timing (`panel.v`) and a stand-in for the PLL's phase
step, in one 125 MHz clock, without pads, PLL or vendor cells; `tests/gw_model.cmake` has Verilator make it the C++
library `gw_model`, and `gw_model.h` is its C face (building, the skip and the second, quick model with a shorter frame:
[development.md](development.md#tests)).
One model a process:

| Call | What it does |
|---|---|
| `gw_open(cfg)`, `gw_close()` | start (reset held fh_top's 65,538 clocks, registers random from a seed) and end |
| `gw_write(i, v)`, `gw_read(i)` | one bus access, pin by pin; a test's `fpga_write` and `fpga_read` call them |
| `gw_run_clocks(n)`, `gw_run_us(us)` | time passes; `gw_clocks()`, `gw_time_ns()` since the start |
| `gw_millis()`, `gw_ms_ns()` | the MCU's milliseconds since the start, for `board_millis`, and the model's ns in each: 1,000,000, in the quick model 289,000 |
| `gw_adc_source(fn, user)` | `fn` gives each clock's four ADC bytes, as the pads' DDR registers take them (else 0) |
| `gw_get_pins(&p)` | the pins: ADC clock and phase steps, front end, DAC, generator, backlight, buzzer, reloads asked |
| `gw_panel_frames()`, `gw_panel_frame()` | complete frames, and the last (320 x 240 RGB565) from the panel's pins |
| `gw_bus_errors()` | reads whose answer moved after the moment the MCU may take it |

**Timing:** each access is `sim/tb/mcu_bus.v`'s, from `fpga.c`'s registers at 120 MHz with the datasheet's worst hold
and data setup: a write 41.7 ns address to NWE, 75 ns NWE low, 7.3 ns hold, 16.7 ns NE high (140.7 ns, 17.6 clocks);
a read NE and NOE low 141.7 ns, then 16.7 ns (158.4 ns, 19.8 clocks). The MCU's clock is not the FPGA's, so every
phase between the two comes round. A read returns the core's pad register 47.2 ns before NOE rises (the MCU's 32.2 ns
setup and the 15 ns to the pads) and counts a bus error if it moves after that. Time passes only with accesses and
`gw_run_*`: the CPU's own time between accesses is not counted, so the model's time is a lower bound and a loop
waiting on `board_millis` moves on by its own polling reads. A read cut to 80 ns fails `test_gw_harness` with stale
answers and bus errors.

**Not modelled:** the PLL and its lock (always locked), a reload (`REBOOT_KEY` counted in the pins, not done), the ADC
itself (its clock, phase and lanes: the test gives the bytes the pads would take). `gen.c`'s table port goes through
`fpga_write` since step 4, so the model sees it. About 2.5 million clocks a second on
the 8-core build machine, 50 times slower than the FPGA: a panel frame (15 ms) takes 0.8 s.

`tests/test_gw_harness.c`: ready 0.52 ms after the start through `fpga_wait_ready`'s loop, IDs `4648` `4453`, VERSION,
BUILD, STATUS, scratch, the lock (OPEN refused while locked, the key, the generator's group on E6, a wrong key
closing all), palette, backlight and layers, `meter.c`'s METER values on T14 with the lock closed, T13 low with
bit 0 at 0 and 1,204 of 2,315 clocks high with it at 1, ADC_LIVE from the harness's bytes, a frame written through `01`
seen on the panel pixel by pixel, a frame's 375 x 264 pixels of 19 clocks, the clocks per access, and `scope_hw_ours` true and `scope_hw_choose` keeping stock's
backend on what the model answers.

## Our backend (step 3)

`src/scope_hw_fh.c` drives map version 1 ([gateware-registers.md](gateware-registers.md)); `tests/test_gw_scope.c`
runs it through `scope.h` on the harness. What it does, and what it leaves:

- **Boot:** UNLOCK with map 1's key, OPEN bits 1-3 with bit 4 kept as found (the generator's, for `gen.c`), the ADC
  in two's complement with its clocks off and then on (half B's lateness is taken only with them off, and a core-only
  reset may leave them on), the whole front end. FE_ATT is not written by `scope_init`, which runs at the compiled
  defaults: the attenuators hold their state (the lines read back) until `scope_settled`, after `settings_init`, writes
  FE_ATT once to the stored ranges, naming only a channel whose line differs; never a safe range first (owner,
  2026-12-18; review of e0485135). Under another map's gateware it logs once and writes nothing at all, whatever the
  scope is asked. Panel, palette and backlight stay `lcd.c`'s; `F8` is not written (ours resets the panel). A bench
  build opens only the groups `-DBENCH_GROUPS=<mask>` names (OPEN bits 1-4, `gen.c`'s too; the panel always), and
  writes no FE_ATT without bit 3 ([gateware-bench.md](gateware-bench.md) stages 3-5).
- **Front end:** FE_LINES from `scope_fe_gain(true)`, `scope_fe_input()` and the bandwidth bits; FE_POS from the
  position DACs; VRT_TRIM, VRT_OFFSET, VRT_CLIP and VRT_POS as stock's `59`/`5A`, `B2`/`B3`, `B4`-`B7`, `37`/`38`.
  FE_ATT is written only when a channel's attenuator bit changes, naming that channel alone; a capture under way
  stops, and the next starts once FE_ATT's bit 8 is clear and 100 ms more have passed (stock's settle time); a bit 8
  still set after 1 s is logged and captures go on. The ADC's
  phase and edges are fixed, from stage 4's sweep ([gateware-registers.md](gateware-registers.md#adc-timing)); stock's `D0` is not used.
  Only while it interleaves does ADC_CLOCK bit 5 (G3) send CH1 to both halves ([why](gateware-registers.md#adc-timing)); an image without that bit ignores it, and interleaved shows CH1 and CH2 in turn.
- **Acquisition:** the whole record memory (since 2026-12-19, "Record length" below; 8000 values before and with
  `ACQ:MDEP 8000`): two channels one value a word, one channel two, interleaved at 250 MS/s (half B half a clock late)
  where that spans 16 divisions. Peak detect only from a divider of 2 (at 1 every sample is kept): a (max, min) pair
  over two sample times, read back as max, min. PRE puts the trigger at the record's middle at h 0, moved by h columns;
  past half a record PRE is 0 and ACQ_DELAY the words from the trigger's to the record's first, rounded up (even in
  pairs), so every position stock allows (5 M samples, up to 5 M words) keeps the screen's centre on the record. The
  trigger's place and START are computed from the timebase exactly, not from the rounded step: at 5 ns/div and the
  largest h that step's 0.02 % would be 1,200 values. Auto triggers by itself after one screen's time, at least 100 ms.
  Captures up to 33 ms follow by themselves ([below](#captures-that-follow-by-themselves)); for longer ones `poll`
  starts each after the last; Single stops after one; a trigger setting restarts the capture under way (ours takes them
  at its start). Roll is set up (mode bit 6), its view following ACQ_COUNT.
- **Trigger:** edge, with `cal_trig`'s level and stock's 12 counts of hysteresis (24 with [noise reject](#noise-reject)), the source, AC
  coupling and LF reject ([below](#trigger-coupling)), force. With each level, FREQ_LEVEL: each channel's own DC level (the counters
  have no AC mean), so the counters follow the trigger level (owner, 2026-12-18); step 5 reads them.
- **Trace view:** each record's view puts its measured trigger (PRE - DELAY, SUB, FRAC) on x 160 - h, off the screen
  when h is past 148, with the step in 8.16 (TRACE_STEP and TRACE_STEP_FINE), and the gain and raise
  of a V/div changed since the stop (stock's `6C`-`71`). While a capture runs the columns are held; a record's own
  pass is drawn before the next capture starts (at most 50 ms waited, where the next frame's pass ends within 16), so
  no record is drawn with another's view.
- **Readout:** `record` and `screen` read RD_POS/RD_DATA; the screen gives 300 (max, min) columns of the trace view.
  `window` gives the view's start and the measured trigger. A one-channel record has no CH2: zeros. While captures
  follow each other one may complete during a read, and the gateware then reads the new record: ACQ_STATUS bit 3 is
  checked before and after, and the read is done again from the new record (at most 3 times). A record completed
  since the last poll is taken before a capture is dropped (Stop, a new setup, an attenuator change), as the gateware
  then shows and reads it. The record lease's wait for a fresh record (`zoyi_scpi.c`) is the backend's `fresh_ms`:
  ours adds Auto's own trigger wait (at least 100 ms) to the record's time.
- **Self calibration** was refused until stage 4 had mapped the ADC clock's phase, and runs since 2026-12-19
  ([below](#self-calibration-under-ours)); `scope_hw`'s `selfcal` refuses it only in a bench build that keeps the ADC's or
  the front end's group shut. Auto Setup was refused until step 5 gave `measure` real readings.
- **A fault** (a lost PLL lock, a reset) is noticed and put right: [Fault recovery](#fault-recovery). The other trigger
  kinds and holdoff came later ("Trigger kinds and holdoff" below).

**Where ours fell short of stock** (gateware, not firmware), all closed on 2026-12-18: roll's view now crosses the
ring's end (step 4 below), and the two gaps step 3 found: a horizontal position past half
a record showed an empty screen for want of a trigger delay (now ACQ_DELAY), and TRACE_STEP's 8 fractional bits put the
5-20 ns/div views up to 6 % off in scale (now 16 with TRACE_STEP_FINE: 0.02 % at 5 ns).

Tests (`test_gw_scope`, in parts that ctest runs side by side, each from its own boot): boot picks ours, unlocks and opens,
keeps the generator's bit; captures of known sines at 5 us (two channels), 10 us (one channel, DIV 2, falling) and 2 us
(interleaved), each record equal to the scaled stream value for value, with the trigger on the level and edge; Single
stops after one; Normal reports TRIG; peak's pairs and envelope; force; the screen readout's pairs; the panel shows CH1
in every column within its values, and CH2; roll's setup; every range on both channels gives stock's gain and coupling
pins; FE_ATT written only on a change; the lines move 100 ms after the last change, and captures start again 100 ms
after that; positions past the record (h 3000 at 5 us/div, 71,000 words of delay, and the largest at 5 ns/div,
4,996,000), each record equal to the stream that many words on, the trigger where the stream itself crosses the level,
and the panel showing the record where the view puts it; a 3-clock sine at 5 ns/div 120 columns a period on the panel,
within one (TRACE_STEP alone made it 128). Every capture's trigger is checked on the stream as well as on the record.
Also: positions within the record (h +-40 at 5 us/div, -4000 at 5 ns/div: PRE moved, no delay, the screen readout's
trigger column); peak with both channels (each channel's pairs and envelope, and its screen readout); CH2 as the source
(half B's edges, at CH2's level); self calibration allowed; every boot through `main.c`'s order
(defaults, `scope_init`, the stored ranges, `scope_settled`): no FE_ATT write when the stored ranges match the lines,
one naming CH1 alone at 500 mV/div (the lines move after the gateware's 100 ms rest, captures 100 ms later); a record
completed between polls then a Stop, a new setup or CH2's attenuator, each after a change of format: the record read
back equals the stream, its trigger on the level; the lease's wait (Auto at least 105 ms); and a gateware of another
map, to which nothing is written.

## References

R1-R4 work as under stock (Settings > Reference, `:REFerence<n>:*`, `refs.c`'s store unchanged): a save is the
channel's screen readout (`scope_read_screen`, ours the shown pass's 600 points, or the view read from the record:
the stored record when stopped, the newest drawn one when running), Fixed or Follow as before. What differs is who
draws the line ([gateware-registers.md](gateware-registers.md#reference-slots)):

- **The first two shown go to the gateware's slots** (`refs_app_layer` in `refs_app.c`, from `scope_ui.c`'s fill,
  which runs only while the screen may be drawn: never during a screenshot's read-back or a data-flash erase with a
  reference shown). Each slot's 300 columns are what the MCU would draw: `ui_scope_ref_line` (`src/ui/scope_screen.c`,
  the same walk that draws them on the frame) gives each column's rows, cut to the grid by the backend
  (`scope_ref_column`), so the two can't differ. A slot is loaded only when its reference, its points (the store's
  signature) or its Follow scale change: 300 REF_DATA writes and at most one REF_IDX, about 45 us of bus time; the
  flash is read then, not at each redraw. REF_SHOW follows the slots in use. A load whose points can't be read (an
  erase runs) is left to the MCU, which then can't read them either, as under stock.
- **With the trace layer off** (LAYERS bit 1, a Single armed) the slots can't show: the MCU draws every shown
  reference on its frame as under stock, REF_SHOW 0 and the slots kept, and the slots take over at the next fill once
  the layer is back. Hidden first, no stale slot shows if the layer returns before that fill, and the frame then still
  has every line; when the layer goes off, the slots' lines are missing until the next frame is drawn.
- **The others, and every tag `Rn`, are the MCU's**, drawn on its frame as under stock (`ref_below` and `ref_tag_y`
  in the view tell `references()` which lines are below). The frame is over the gateware's layer, so a reference
  drawn by either sits over the traces and under the markers, cursors and menus, in the same violet (CB).
- **Under stock** `scope_ref_slots()` is 0: nothing is written, the MCU draws all four (`regtrace --fpga-only` and
  the `ui_preview` PNGs identical).

Tests (`test_gw_refs`, about 80 s beside the other tests): R1 saved from a stopped record and R2 from a running one
through `refs_app.c` and our screen readout (each spanning the stream's sine after the trim), R3 a flat line; with
R1-R3 shown, REF_SHOW 3, R1 and R2 below the frame and R3 on it, 600 REF_DATA writes; the panel violet exactly where `ui_scope_ref_line` puts the three in the grid,
the live trace's pixels under them violet (over the traces), a time cursor's dots across them pink (under the frame);
a redraw with nothing changed loads nothing; Follow at 100 mV/div loaded again and drawn twice as tall; R1 cleared, R2
and R3 moving into the slots; all hidden, no violet and REF_SHOW 0. A wrong word put into slot 0's load at column 150
shows on the panel in x 161 alone, and the next load is right again. A Single armed (LAYERS 1): R1-R3 all on the panel
from the MCU's frame, REF_SHOW 0, nothing loaded; R2 cleared meanwhile and the layer back before a fill: no stale R2;
filled, the slots again. Points that can't be read (an erase runs): no slot, no line; loaded once they can. `refs.c`
is replaced by RAM there (`test_refs` covers its flash). `test_scope_ui` runs `scope_ui.c`'s own fill with the real
`refs_app.c` under our backend on a fake FPGA: R1 and R2 in the slots, all on the frame while a Single is armed.

## Steps

1. The cut: `scope_hw_stock.c` and the backend table, stock's behaviour bit for bit (regtrace identical). Done
   2026-12-18 (above).
2. The Verilator host harness, with a first test that reads our ID registers through `fpga_read`. Done 2026-12-18
   (above).
3. `scope_hw_fh.c`: identification, unlock and open, front end and vertical scaling, acquisition and trigger, readout,
   and the trace view set from each record. Done 2026-12-18 (above).
4. The display path: the MCU's frame carries only the UI over the FPGA's traces (the trigger marker, cursors and
   record map placed as the view places the trace), roll's view across the ring's end, the generator's group opened
   by `gen.c`. Done 2026-12-18 (below), roll's view across the ring's end with the gateware's wrap that day.
5. Measurements, counters, 600 points, then the features only ours has: Auto Setup again, record lengths to 64K, high
   resolution. Done 2026-12-18 (below). The references in the gateware's two slots followed that day (above). Left:
   see the end of that section; also from step 4, decode labels under ours still use the nominal step `w.step` (at 500
   ns/div with two channels 3 values a column against the view's 2.5).

## The display path (step 4)

- **Marks from the backend:** `scope_display` (a backend call) gives the trigger's x, seconds a screen column and the
  record map; `scope_ui.c` draws the marker, the time cursors and the map from it. Stock's reproduces the old
  arithmetic exactly (`regtrace --fpga-only` and the `ui_preview` PNGs identical). Ours derives them from the view
  that draws the trace: the trigger's x from the record's measured trigger and START, the cursors' scale from the
  timebase shown, the map's span from the exact values a column (750 at 500 ns/div with two channels, where
  stock's nominal `1E` gives 900). The UI keeps its frame free of traces (pixel value 0 everywhere else).
- **Roll across the ring's end** (gateware, 2026-12-18; no firmware or register change): roll records into the whole
  32768-word ring with `first` 0, so its points count from the ring's address 0, as RD_POS does, and the firmware's
  view puts the newest at the right edge from ACQ_COUNT mod 32768, START below 0 just after a wrap. Once the ring has
  been written through (`acquire.v` `rec_wrap`), `trace_cols.v` takes START's point modulo the ring and reads on
  past its end, so the older words are drawn before the newest in time order, measurements and the 600 points with
  them. Of the two ways, `first` following the write position would have moved RD_POS and START off the ring's
  addresses, a firmware change; this one costs a flag and a mask. Before the first wrap nothing is drawn left of
  address 0, as before. Reading the record (`deep_read`) wraps in software.
- **The generator's group (OPEN bit 4):** `gen_init` opens it at boot, then writes stock's off state (`90` = 0, `B8` = 1, `54`, `5B`,
  `56` at its 0 V code), and it stays open, so with the output off Gen Out is at 0 V and E6 high, as under stock. (Until 2026-12-19 it
  was open only while the output played, and Gen Out stood at about +3.5 V otherwise.) Shut, it holds the same off state by itself since the image of 2026-12-19: E6 high, `54` as it was, `56` at GEN_ZERO's
  code (`57`), which `init_writes` gives as this unit's 0 V code; so opening adds no step, and Gen Out stays at 0 V through the
  lock before a hand-over, the loader and a fault. With an older image `57` is ignored and shut means about +3.5 V. Found shut later, the next opening writes all of it again, the table too. Under stock
  `gen.c`'s writes are unchanged (no group: `scope_gen_group` is NULL). Its table port goes through `fpga_write`
  (it wrote the pointer `fpga_reg`). A UART table survives off and on.

Tests (`test_gw_display`, about 31 s for 487 ms of model time): the scope screen drawn by `frame.c` over the FPGA's
traces and read off the panel. The trigger marker's apex on the trace's level crossing within a pixel at 5 us/div (h
0, 40, a stopped pan to -70), 500 ns/div with two channels, and 5 ns/div (h 0, -60), and the edge arrow with h 3000
(delayed past the record); time cursors placed at the record's rising crossings land on the trace's crossings within
a pixel, and their dT is one period; the record map's start, span and trigger. Roll after a wrap: the trace across
the ring's end from the left edge with no column missing, no map, and the record read across the ring's end without a
step. The generator at boot: OPEN bit 4 written, then `gen_init`'s `90`, `B8`, `54`,
`5B`, `56`; off: DAC `2000`, E6 high, `54` and `56` at their codes. On, as it stands and after a lock shut the group: E6 low,
the DAC's pins playing the sine table for 256 clocks; a square loaded while shut is played after the next opening. `test_gw_groups_<mask>` builds the bench masks 0, `06`
and `1E`: only those groups opened, and no FE_ATT write without bit 3 (step 5 adds `02` and `0E`, and the generator's
output reported off when its group can't open).

## Measurements and the features only ours has (step 5)

- **Measurements** (`measure`) from the MEAS words of the last shown pass, read between two equal MEAS_SEQ reads (3
  tries), in stock's units of `struct scope_meas` so `oscfmt.c`, the screen and SCPI are unchanged: maximum, minimum
  and mean as sampled (the samples hold the position, as the DAC moves the signal before the ADC; `oscfmt` takes the
  record's position off), the RMS of the values about the position, top minus base as `vamp` (below). Maximum and minimum, so
  Vpp, are over every capture of the picture on screen (FMAX, FMIN; an image without FEATURES bit 3: the last one's);
  everything else, `vamp` and Auto Setup's signal test (`swing`) included, is the last capture's: a rare glitch is no
  amplitude, and noise grows with the captures. Also periods and widths in points at `rate_hz` the points' rate (a peak point
  is a pair of values; past 32,767 points both are counted in 2^j points), widths as up to 40 averaged events, `scr_hz` from
  the points' period. A high-resolution word counts as `nsum / 2^shift` of a count (through CIC2 `nsum` is the window's square). `poll` gives CH1's maximum and minimum
  likewise, as stock's `62`/`63`.
- **Amplitude** is top minus base as a Keysight 4000X defines them (owner, 2026-12-20; until then the swing): the most common value of the
  upper and of the lower part of the trace, from a histogram of the 600 points of the pass shown (`topbase.c`, `amplitude`). A part
  without a clear level gives its extreme, so a sine, a triangle and noise read max - min of the last capture. Maximum, minimum and pk-pk are unchanged.
  - The rule: the histogram is split at the middle of the swing. In each part, the fullest cluster of counts (a 24th of the swing
    either side, 2 counts at least) not within an eighth of the swing of the middle is a level when it holds 55 % of the part's points
    (75 % under 56 counts of swing), its mean the value. A flat level holds nearly all of them, under 40 % overshoot too; a sine's
    peak holds up to 45 %, noise and ramps less. Under 35 counts (1.4 divisions) noise looks the same as two levels: the swing.
  - What it can't see: with a period or more in every column the points are the columns' extremes, so overshoot counts in again (a
    faster timebase shows the level); a triangle of about a period a column reads up to 4 % low.
  - High resolution takes the record's values in view where a sum doesn't count 256 a sample (its top byte in POINTS has too few bits):
    6,000 of the 8,000 on 12 of 16 divisions. Estimated at 4 to 5 ms a channel (a bus read is 158 ns, two a value with both channels
    on, and some 60 cycles of code), so at the strip's 2 a second under 1 % of the CPU, 2 % with both channels; each SCPI measurement query costs it too.
  - Span Record and WAV:MEAS? use the same rule on the record's values (`wav_calc.c`; they took the means of the two halves).
  - **Rise and fall times stay the gateware's,** 10-90 % of maximum to minimum, not of top and base: with overshoot their levels sit
    further out than Keysight's.
- **Counters:** each channel's EDGES and CLOCKS read between equal SEQ reads, as `gate_cycles`/`gate_ticks` (an exact
  reciprocal count, so `oscfmt` shows CLEAN), held while stopped as stock's. FREQ_GATE is two screens' time within
  100-500 ms (written on a change only), so the clocks stay below `SCOPE_GATE_TIMEOUT`.
- **600 points** (`screen`) from POINTS when the record shows (TRACE_CTRL bit 6) and the values are 8-bit (POINTS
  gives top bytes: a sum's top byte is not a count); else the record readout as before. Where the MCU starts each capture
  (5 ms/div and slower, 1 ms with an older image) that start clears bit 6 but draws nothing, so the pass that drew the record is known by its MEAS_SEQ (`drawn`), and one
  still to come is waited for, 50 ms at most. Until 2026-12-20 `WAV:VIEW?` read the whole record there, often twice as a capture
  completed meanwhile: 108 ms an answer on the scope with the whole memory, 53 with 8000 samples, and in the model, at 3 us of CPU a
  word (assumed), 12 captures a second left of 34. Now 1 ms, 10 at most, and 32 captures (model; `test_gw_scope readout`).
- **Auto Setup** runs (`scope_hw.autoset` true). On an open input it steps down to 50 and 10 mV and back, each
  attenuator crossed at most twice, and ends "no signal"; a 200 kHz 1.6 Vpp sine ends at 500 mV/div and 1 us/div.
- **Record length: the whole memory, always; in high resolution 8000 values** (owner, 2026-12-19; "We generally want to use all of the sample depth
  always - like Keysight"), nothing to choose in the menu. A record spans at least the 16 divisions stock's does and its rate
  rises to fill the memory, to 250 MS/s (125 with two channels): running, half the ring, so the record shown stays
  whole while the next is taken; a Single, all of it. `layout_of` takes DIV = the 16 divisions' clocks over the
  values, rounded up, so the rate is never more than the memory holds and the span never under 16; interleaved where
  four nanoseconds a value span them. Roll takes the same rule with half the ring.
  - The format sets the length. Sample: 32768 values running and 65536 in a Single with one channel, 16384 and 32768
    each with two. Peak: the same counts, half as many pairs.
  - **High resolution gives up length for less noise** (owner, 2026-12-19: "this should use boxcar averaging - which means it
    must give up sample depth to provide a cleaner signal"): 8000 values a channel, running and Single alike, each the sum of
    as many samples as 16 divisions leave. Samples a value, one channel / two: 3 / 4 at 10 us/div, 5 / 6 at 20 us, 13 / 14 at
    50 us, 25 / 26 at 100 us, 50 / 50 at 200 us, 250 / 250 at 1 ms and in proportion on. With CIC2 a value takes in twice as many, the nearer the more.
  - In peak and high resolution, 5 us/div and faster are plain samples, as before: there is nothing between two to keep or sum.

  | Timebase | 1 ch, running | 1 ch, Single | 2 ch, running | 2 ch, Single | Hi-res, 1 ch, running or Single | before, 1 ch |
  |---|---|---|---|---|---|---|
  | 5 ns to 2 us | 250 MS/s, 65 div up | 250, 131 up | 125, 65 up | 125, 131 up | (sample) | 250 |
  | 5 us | 250 MS/s, 26.2 div | 250, 52.4 | 125, 26.2 | 125, 52.4 | (sample) | 125 |
  | 10 us | 125 MS/s, 26.2 div | 250, 26.2 | 62.5, 26.2 | 125, 26.2 | 41.7, 19.2 | 62.5 |
  | 20 us | 62.5 MS/s, 26.2 div | 125, 26.2 | 41.7, 19.7 | 62.5, 26.2 | 25, 16.0 | 25 |
  | 50 us | 31.25 MS/s, 21.0 div | 62.5, 21.0 | 17.9, 18.4 | 31.25, 21.0 | 9.62, 16.6 | 12.5 |
  | 100 us | 17.9 MS/s, 18.4 div | 31.25, 21.0 | 9.62, 17.0 | 17.9, 18.4 | 5, 16.0 | 5 |
  | 200 us | 9.62 MS/s, 17.0 div | 17.9, 18.4 | 5, 16.4 | 9.62, 17.0 | 2.5, 16.0 | 2.5 |
  | 500 us | 4.03 MS/s, 16.3 div | 7.81, 16.8 | 2.02, 16.3 | 4.03, 16.3 | 1, 16.0 | 1 |
  | 1 ms | 2.02 MS/s, 16.3 div | 4.03, 16.3 | 1.02, 16.1 | 2.02, 16.3 | 0.5, 16.0 | 0.5 |
  | 2 ms | 1.02 MS/s, 16.1 div | 2.02, 16.3 | 0.51, 16.1 | 1.02, 16.1 | 0.25, 16.0 | 0.25 |
  | 5 ms and slower | 2048 values a division, 16.0 div | 4096 | 1024 | 2048 | 500 | 500 |

  `test_scope_hw table` prints all 348 cases (29 timebases, three formats, one and two channels, running and Single),
  and the test holds each to the rule: 16 divisions or more, within the memory, the next smaller DIV too short (or the
  ADC's limit), and but for high resolution never slower than the timebase's own rate.
- **`ACQ:MDEPth`** stays, as OpenOSC's: any length from what a running record of the format holds up (one channel 32768, two
  16384, high resolution 8000) is the whole memory, the default and what Restore defaults gives; a shorter one (4000, 8000, 16384) is
  taken at the timebase's own rate, as every record was before, and lasts until the scope is off. `?` answers the length of
  the record a read gets, `WAV:PRE?`'s points: stopped the shown record's, else the next capture's. Sent back, that length
  neither shortens later records nor restarts a capture. Self calibration sets 8000 for itself.
- **The stored length** (settings byte, offset 136, bits 0-2) keeps its place and its value, and is no longer applied or
  changed: an old 16K means the whole memory now. An older build reads it as it left it; Restore defaults zeroes it.
- **What follows the length.** A Stop while running shows the last record, half the memory; a Single after it takes all. Zooming
  a stopped record shows its own samples, 8 times as many a division as before for a Single. The horizontal limits are those of
  the record's length (`fh_hlimits`), the stopped pan those of the record shown ([Stopped: zoom and move](#stopped-zoom-and-move)). The trigger's time step is 4 ns only where
  the next capture interleaves (`fh_trig_step_ns`).
- **Time** (computed, not measured on a scope): the trace pass takes a clock a point, 0.39 ms for the 49,152 at most in
  view as taken, 0.53 ms for the 65,536 a zoomed-out record can have there, and ends before the panel's first row (0.91 ms after the frame's start, 15.05 ms a frame): the frame
  rate stays. A capture's time is its span, so at 500 us/div and slower at most 5 % longer than before; at 200 us/div and
  faster up to 4 times, at most 3.4 ms running: under a frame. Auto's forced trigger waits the capture's own pre-trigger time, as it did.
  MEAS counts at most 65,536 points in view, the edges' places within its 16 bits; periods and widths past 32,767 points are in 2-point
  steps, as before.
- **Readers.** `deep_read_at` reads in pieces of 8000; WAV:DATA?, WAV:FRAM? and WAV:ENV? stream a window longer than the
  record buffer in pieces under the lease, each piece read behind the last (a first piece that fails answers `NAN` and `-230`,
  a later one goes out as 128s with `-230` queued; the lease's 2 s idle limit is 10 s while a block is owed). WAV:MEAS?
  measures its whole window and Span Record the whole record, in two passes of pieces (`deep_measure`, `struct wav_acc`).
  `SYST:CAP?` gives `REC=65536`.
  - **Decoders** threshold the whole record in pieces, to one bit a value (`decode_scpi.c` `grab_long`): two reads, for the levels and
    then against them, some 25 ms a channel running and 0.1 s for a Single's 64K (estimates). Stopped, a record is decoded once, not
    every 500 ms. The list still holds 200 items; a full one drops those that end before 16 divisions about the record's middle
    (8000 values at least, `dec_result.keep`), so a busy line is decoded where it was with the 8K record. Detecting a baud counts bits up
    to 511 values and, if it finds none in a long record, to 4095 in steps of 8.
  - **CSV saves** stay at 8000 lines, the space their slots have: every n-th value over the screen (`deep_cut_shown`; in peak the
    extremes of every n pairs), or 8000 values about its middle where that covers it.
- **A capture past half the ring** (more than 16,384 words: 64K one channel, 32K two, high resolution's 32K and 16K)
  is only ever a Single's now. It writes over the record shown, and so does any capture after such a record: the gateware drops its record as the
  capture begins (`acquire.v`), and the backend does too (`begin`: `rec.ok` false), so no readout, screen readout or
  view takes a half-written record. With no record at all (one dropped so and a setup restarting the capture, or the
  first capture after a kind change out of roll) any capture counts as such, so a Stop waits there too. Nothing waits
  for such a capture in the main loop (owner, 2026-12-19): a Stop marks itself
  waiting (`stop_soon`, `scope_info.stopping`, the state READY, which the screen shows as `WAIT`, as for a Single armed)
  and the capture under way finishes, however long (a Single from 100 ms/div runs past 1
  s), its record ends the run in `poll` and is shown; the screen says why it waits (`Waiting for trigger: Stop again to
  end` armed past its time, else `Waiting for capture: ...`), and in Single that record counts as the Single's
  (`singles`, so Save on Single fires). A second Stop stops at once, with no record if none was complete (logged). A
  Stop waits also for a capture past its time: armed (`busy_ms` `UINT32_MAX`, Normal or Single with nothing to trigger
  on: the second Stop ends it) or after a late trigger (owner, 2026-12-19,
  reversing that day's stop at once, which dropped a capture triggered 30 ms into a 13 ms one 0.5 ms after its trigger).
  `busy_ms` reads the capture's state: after the trigger the post-trigger words' time left (from the poll that first saw
  it), armed past `fresh_ms` not known, else `fresh_ms` from its start. A setup meanwhile keeps the waiting Stop for its
  own capture; one that rolls, an attenuator change or a refused capture stops at once. A change of acquisition mode, a
  screen change (`scope_stop_now`) don't wait: their record isn't wanted, and the scope comes back stopped (`modes.c`);
  Auto Setup ending on a scope stopped or stopping stops at once too (provisional, 2026-12-19: chosen for the owner, to
  confirm). A pause is refused while such a capture runs (`busy_ms`) or a Stop waits; a record read then
  (`deep_read_at`) answers -1 and touches nothing, since a restore would restart the capture, and the decoder's tick
  skips; running, the tick also waits `fresh_ms` from the last setup, as the lease does, or a record longer than its 500
  ms (a kind other than Edge at 100 ms/div and slower) never completed. The record lease waits for such a capture before
  pausing, servicing USART0, within its own 1 s, else answers no data (`docs/scpi.md` "One record"), at once while a
  Stop waits; a lease whose pause finds no record lets the scope run on (`has_record`).
- **High resolution** (Acquire > Mode Hi-res, `ACQ:TYPE HRESolution`, Rigol's name: OpenOSC has none): from DIV 2,
  one channel a sum of DIV samples a value, two channels of 2 x DIV samples at half the rate (A's word, then B's), the
  shift the smallest that fits 256 samples; the firmware divides each sum to a count, rounded. Peak and high
  resolution are one setting, so never both. **With FEATURES bit 14 it is CIC2 in place of the sum**, to 2 s/div: a signal
  too fast for the record folds back weaker by twice the dB, an edge stands where Sample mode has it, and a word counts the window's square
  ([gateware-cic.md](gateware-cic.md#the-firmwares-part), `test_gw_hires`).
- **Averaging** (Acquire > Mode Average and Averages 2x to 32x; `ACQ:TYPE AVERage`, `ACQ:COUNt`, Keysight's; FEATURES bit 7):
  8000 values of 16 bits a channel ([registers](gateware-registers.md), "Averaging"), so zoom, measurements, decoding and
  reads take it as a high resolution record of 256 a count. Neither REPEAT nor LIVE: the run goes on until it is stopped,
  and a frame draws the record as it stands. So nothing pauses it for a read (`reads_on`): a capture goes into every word
  alike, and a read during it mixes two averages that differ by a capture's share. A Single sets AVG_SHIFT's bit 8 and shows
  the trace while it fills; a Stop waits up to 0.2 ms for the words under way, or for the first capture. Any write that
  changes what a capture holds (range, position, coupling, trigger, timebase, channels, trims) starts it again
  (`test_gw_avg` `changes`), as Clear display does; until the new setup's first capture the last picture stays. Rolling
  timebases ignore it. Its settings byte is Acquire's block's first spare one (log2 N, 0 the default 8; bit 3 the mode), kept
  as Hi-res is under an image without it; an older build shows Sample.
- **Segments** (Acquire > Segments and Show; `ACQ:MODE SEGMented`, `ACQ:SEGM:*`, `WAV:SEGM:*`, Keysight's; FEATURES bit 5;
  [registers](gateware-registers.md), "Segments"): LIVE draws while they run, REPEAT is off, and SEG_SETUP's ring bit is clear for a Single,
  whose end is N held. Nothing is halted for a read: it takes the newest complete segment by raw addresses (RD_POS bit 15) and
  asks SEG_COUNT afterwards whether that slot may have been written over (N - 1 more complete), then tries the next newest, unless a lease holds
  one for both channels: then it answers no data. A Stop is at once and shows the newest; `seg_show` writes SEG_FIRST, SEG_PLACE and SEG_SHOW
  from the table's entry, and Show All does so for each inside TRACE_CTRL bit 8, the chosen one last, at every change of the view. The time is
  the stamp, lane B's 4 ns and FRAC, in 1/64 ns. Its settings byte is the number alone, kept under an image without segments
  (`test_gw_seg`).
- **Trigger out** (`trigout.c`; `TRIG:OUTP*`, `TRIG:EDGE:SOUR WGEN`; FEATURES bit 8; [registers](gateware-registers.md), "Trigger out"): it owns
  TRIG_OUT and TRIG_OUT_WIDTH, written when they change (the phase bit follows the generator's shape, so it looks at every main-loop pass). For Gen Out `gen.c`
  *lends* the output: engine 5, full scale the level about half of it by the unit's calibration; `gen_output` then switches the pulse and is the
  only way on. Its ramp (`gen_poll`, every main-loop pass; 1.9 s up, 0.7 s down) is safe for any first-order filter behind GEN_OFFSET of up to
  200 ms: GEN_OFFSET leads by an eighth of the level at most, GEN_AMP follows the slowest such filter (`test_trigout`; what an input sees:
  [gateware-design.md](gateware-design.md)). While lent the generator's setters only store; another output chosen gives it back at the end of the ramp,
  Restore defaults too. `trigout_end` waits for that end, bounded: before a power-off, before every hand-over in `leave_for_loader` (the loader's, and the
  one an FPGA reload goes through, ahead of `gateware_reload`), and before self calibration's generator step; its zero step waits for the ramp too. When the gateware loses its registers the state alone is dropped. With Gen as
  source TRG_LEVEL is 0, no coupling, and the channel's source and level are kept; TRG_GEN_DELAY gets 22 clocks, as
  `featcheck.py` measured on the HDS242S (2026-12-20; `test_gw_trgout`). Nothing is stored.
- **Under stock** nothing changes: Hi-res, Average, Segments, Trigger out and source Gen are not offered (the menu shows stock's rows), `ACQ:TYPE
  HRES` and an `ACQ:MDEP` other than 8000 are refused, `regtrace --fpga-only` and the `ui_preview` PNGs are identical.
  The settings record grows by an 8-byte block (offset 136, its own check; zeros are Sample), so an older build
  or a unit on stock's gateware keeps the rest. A stored Hi-res is kept there under stock, not applied
  and not saved back as Sample, so a fall back to stock's gateware doesn't lose it (provisional, 2026-12-18: chosen
  for the owner, to confirm; `settings_acq_keep`); a mode picked under stock drops the Hi-res for good (Sample, Peak,
  Sample stores Sample: `test_settings_acq`, through `settings.c` on the real `scope.c`).
- **The review of 567555df** (fixed here): a Stop before a new setup's first record showed the old record under the
  new timebase's rate, label and pan (`window`, `display`'s new `rate_hz` and `scope.c`'s `capture_note` now take the
  record's own timebase and channel set, through the backend's `shown`); a capture completing during a new setup's or a
  trigger change's writes was shown but not taken (now CMD_STOP first); an attenuator change ended a Single with a
  record from the old range (now kept running for one at the new); another map's zero format divided by zero; a
  masked build's generator reported ON (now off, with a log line). Stock's Single has the same attenuator race
  (`scope.c` notes the new range as the record's); fixing it would change stock's writes, so it stays.
- **The review of 316c12f7 and 496dfd22** (fixed here): a record read refused while such a capture ran restored with
  a full setup, restarting it, so with the decoder's 500 ms tick a capture longer than that never completed and a
  waiting Stop never ended; a screen change during a waiting Stop came back running, and so did a change of
  acquisition mode (its restart dropped the Stop), Auto Setup and self calibration (they took the scope as running);
  a read during a waiting Stop waited up to 1 s for nothing (now `NAN` at once).
- **The review of 87afb7f9 and 1ae19d28** (fixed here): a lease taken with no record held the pause for good (64K
  Normal, the signal gone: every answer `NAN`, the scope paused while a host polled, still after the signal came back);
  Stop and the lease's pause blocked the main loop up to 1 s (the beeper and USART0's ring not serviced) and a capture
  over 1 s left no record (now the waiting Stop above); with the trace layer off (a Single armed) the slots' references
  vanished (now the MCU draws them all, "References"); Span Record kept the 8000 read before a pan; a stored Hi-res came
  back under stock after Sample, Peak, Sample (now given up once another mode is collected, `settings.c`).
- **The review of 79f912d3** (fixed here): a Stop or pause during a capture past half the ring read a record partly
  from the new capture (64K at DIV 25 paused 3 ms in: 14,995 of 65,536 values; now waited for, above); `ACQ:MDEP`
  judged a new length by the stored record's (now the next capture's); a rolling record past 8K read every piece as
  the newest 8000 (now each from its place: the newest less the length, plus `first`); WAV:FRAM?, WAV:ENV? and a first
  WAV:DATA? described the record before a setting (now the lease is taken first, as PRE?'s); a flat input showed
  rise and fall times (widths now gated on `SF_MIN_SWING` with the period); a host's stall over 2 s mid-stream gave
  128s silently (now 10 s, then `-230`).

Tests (`test_gw_meas`): a sine and a 30 % square on two channels at 5 us/div, every reading against the record read
back (max, min within a count, mean within 0.05, RMS within 0.5 %, periods to half a point, a sine's 10-90 % rise time,
the square's width, duty and rise), CH1's poll maximum and minimum, POINTS' envelope; an open input; FREQ_GATE at five
timebases, both counters exact to the clock and held when stopped; a 50 us/div period at the points' rate; Auto Setup
on an open input (from a negative pulse trigger, given back, also on a cancel) and on a sine (from a 1 ms timeout:
ending on Edge, rising, triggered); a Single's 64K read in pieces equal to the stream, panned 25,000 values from the centre, measured in
pieces as at once, a save's every 5th value and peak pairs over the panned screen; the whole memory running and in a Single at four
timebases, sample and high resolution, one and two channels, equal to the stream with its rate, trigger and frequency;
running at 1 ms/div a Stop 3 ms into a capture keeping the last record at once; 3 ms into a Single's 64K a pause
refused and a Stop returning at once, waiting (READY) and stopping with the capture's record equal to the stream, the
same for a two-channel 32K one, in Normal with the signal gone a Stop still waiting after 30 ms and a second one
stopping at once without a record, then armed past its time and triggered at 30 ms, a Stop 0.5 ms after the trigger
waiting 5-15 ms and ending with that record (the trigger at its middle, the sine after it), a mode change and
`scope_stop_now` without a wait; reads every 5 ms during a Single's 64K at 1 ms/div refused while it completes, and while a Stop
waits, which then ends with its record; Auto Setup over a waiting Stop ending stopped;
a 32K roll read in pieces without a step, pieces 0 and 8000
different; an open input without widths or edge times; high resolution's one- and two-channel records equal to the
filtered stream, its measurements in counts, the shift at 2 ms/div. `test_gw_scpi` runs `zoyi_scpi.c` on the harness:
ACQ:MDEP raised and refused with an 8K record shown, `?` the record's length in every format, running, stopped and in a Single, and sent back; WAV:FRAM? after a timebase change and
WAV:DATA? after a length change with the new record's rate and length; WAV:DATA? of the whole memory while running, and of a
Single's 64K asked mid-capture (the lease waiting for it), equal to the stream; after a Single Normal with the signal gone, WAV:DATA? and WAV:SEQ?
asked again and again answering NAN with the scope never paused, the block again once the signal is back; a second
STOP leaving no record, then RUN at 8K with no signal: NAN, nothing held; WAV:DATA? during a waiting Stop `NAN` at
once, the Stop's record once stopped. `test_scope_hw` puts a 64K capture at 10
ms/div on a fake ACQ_STATUS: a Stop returns at once and still waits 1.5 s later, the record taken when it completes;
record reads 500 ms apart during it and during a waiting Stop refused without a restart (`deepread.c`), Peak
chosen while a Stop waits; in Normal armed past its time a Stop waiting and a second dropping the capture, and
triggered late the post-trigger time left (half the record's) and the Stop ending with its record. `test_modes` runs `modes.c` over
the same fake: a screen change during a waiting Stop, by the Mode key or `modes_set`, comes back stopped.
`test_scope_ui`: no decode while such a capture runs or a Stop waits, nor before `fresh_ms` after a setup (Pulse at
100 ms/div); the waiting Stop's two messages. `test_scope_hw` also: a Single armed past its time, the record after the
Stop counted as the Single's; a restart at 8K after a 64K capture dropped the record, and Pulse after roll, each Stop
waiting for its record.
`test_zoyi_scpi` streams 32K records through WAV:DATA? and WAV:FRAM?,
a 3 s stall mid-block (the record kept) and an 11 s one (128s and `-230`), a failed first piece (`NAN`), and checks
ACQ:MDEP; `test_record` the new settings block and what stock keeps of it; `test_scope_hw` stock's `display` and
`fresh_ms` against the arithmetic they replaced (580 cases).

**Left after step 5:** a lost PLL lock
(which resets the whole core, `AA`'s write too) is not noticed. Gateware needs found: **TRACE_GAIN's 8.8 bits** (at
most 255.996) can't scale a stopped high-resolution record zoomed in V/div more than `nsum / 2^shift` times, the
samples a count holds: 3 at 10 us/div with one channel, 5 at 20 us/div, 13 at 50 us/div, 4, 6 and 14 with two; the trace is then drawn
flattened (`look_of` clamps it). The gain wants more bits or a shift of its own.

`test_topbase` runs the rule on synthetic screens: squares clean, under a count of noise, with 15 and 40 % overshoot and clipped, pulses of
1, 10 and 99 % within a count of their levels; sine, triangle, DC and noise at their extremes. `test_gw_meas` `amplitudes`: the same forms
through the gateware in sample, peak and high resolution, and zoomed after a stop.

**Edges in high resolution:** the hysteresis is at least one count, in the sums' own scale (`meas_chan.v`, since 2026-12-19, the next
image): period, duty, widths and rise and fall times read for a small signal at 10, 20 and 50 us/div, one and two channels, under a count of
noise (`test_gw_meas` `hires_small`, 0.4 divisions of swing). An image before it has a floor of 256, a count of an 8-bit point
only, and finds no edge where swing x samples in a sum stays under about 512 counts: at 10 us/div with one channel (3 samples) any
signal under about 7 divisions, at 20 us/div (5) 4, at 50 us/div (13) 1.6. Those readings are then blank there, and the counter's frequency
still reads. The firmware does the same with either, so no FEATURES bit tells them apart.

## Stopped: zoom and move

As on a Keysight 4000X (owner, 2026-12-20), under our gateware only: stopped with a record, a timebase change draws that
record at the new scale and a channel's position moves its trace; Run captures at what is shown. Stock's backend has no
`zooms`: there the timebase waits for Run and the position is refused, as before.

- **About the screen's centre**, as a timebase change while running: the position is kept as a time, so a trigger in the
  centre stays there and a panned view keeps its middle. The view is always drawn at the timebase set (`view_of`), also the old
  record a Stop found before a new setup's first one; its length, rate and format stay the record's.
- **How far:** from 1/256 of a trace point a column (TRACE_START's step) to just under 256 (TRACE_STEP's 8 whole bits);
  between two samples the gateware draws the curve or the straight line, as running. Past that the timebase and the position wait for Run, as
  every timebase did before (a toast: `Timebase 50us at Run`), and the record shows as it was taken, the time cursors at its scale: so
  the next Single's timebase can always be set, by key or `TIM:SCAL`. A 64K Single of 5 us/div goes from 5 ns to 20 us/div; one taken
  where its memory spans 16 divisions shows whole at the next step out.
- **Panning** at any scale while the screen's centre is on the record, from the record's own trigger (`pan_limits`), also at
  interpolated timebases and in records of another timebase or channel set than the one set. A host's position (or the menu's) further off, within
  what a run reaches, is taken for the next Run: the screen stops at the record's end meanwhile, and keys go on from there. Run clamps
  the position to what a running record or a Single reaches.
- **Roll:** the record has no trigger, so 0 is the screen's centre at the Stop, or as far from it as the position set. The gateware
  takes a full ring's positions modulo the ring, so the screen never passes the newest value (the oldest would follow) nor
  starts further back than the ring, twice the record.
- **Vertical:** the samples hold the position they were taken at (`rec_pos`, beside `rec_range`). TRACE_GAIN and TRACE_POS draw
  (sample - `rec_pos`) x gain + position, the gain the record's range over the V/div now ([Fine V/div](#fine-vdiv)); readings, WAV:'s preamble, references, the decoder's CH1 - CH2 and saved records take volts from
  `rec_pos`. Clipping is judged on the samples, so a clipped trace moved to the middle still reads `>`.
- **What follows the shown scale:** TIM:SCAL?, TIM:OFFS?, the trigger marker, record map, cursors, decode labels, the 600
  points (WAV:VIEW?, saved references) and the measurements, which are of the points in view. WAV:PRE?, FRAM?, DATA? and ENV?
  describe the record, which zooming doesn't change. After a change POINTS and MEAS are the last pass's until the new view's is
  on the screen, one or two frames; the points are read from the record meanwhile.

Until 2026-12-20 the position was added to max, min and mean a second time and not taken off the RMS: those readings were wrong by it
with any position but 0.

Tests (`test_gw_zoom`): window, the 600 points before and after the pass, and the panel against the record at eight scales
from 5 ns to 50 us/div, interleaved, peak, high resolution and roll before and after the ring's end; limits, HOR, pans to both
ends, Run; a trace moved and its V/div changed with max, min, mean and RMS kept; the clip marks.

## Fine timebases

Timebase > Fine (`:TIMebase:VERNier`, Keysight's name; 2026-12-21), under our gateware only: the arrows and the Scale row step
on a grid of two digits (1.0, 1.1 ... 9.9 of each decade, whole ns below 100 ns) and `TIM:SCAL` takes its value to three digits
and whole ns, 5 ns to 10 s. Off puts the list's nearest step (by ratio) back. Nothing in the gateware is new: the capture's rate
comes from the timebase in ns as before (`layout_fill`: SPAN_DIVS divisions in the memory, `ACQ_DIV` any whole divider), and the
view's TRACE_STEP and TRACE_STEP_FINE place a column to 1/65536 of a point, so a fine timebase is drawn, zoomed, panned and measured
as a listed one. With a set record length (`ACQ:MDEP`) 8000 samples don't fill the screen's 12 divisions at 5.4 to 7.9 and 10.7 to
11.9 us/div (8.1 at 7.9 us/div); the whole memory, the default, always does. Stock's gateware has a fixed set of setups: there the row is muted, `VERN ON` is `-241`, and a stored fine timebase
loads as its nearest step.

A timebase is a 16-bit value (`timebase.h`): the list's index, or `0x8000 | e << 10 | m` for m x 10^e / 100 ns (m 100-999), made only
by `timebase_of_ns`, so each time has one value and the list's own times stay their indexes. `si.timebase` carries it; the status
block, the settings' core byte and a reference's header byte keep the nearest step for older builds and tools, the exact one beside
it.

Checked on an HDS242S under our gateware (2026-12-21, commit `68ceb27`, Gen Out on CH1, a 2 Vpp sine): at 3.47 us, 3.5 us,
1.3 us, 37 ns, 13 ns and 1.3 ms/div `TIM:SCAL?` gave the value back, frequency and period read the generator's to 0.00 %,
`WAV:PRE?`'s xinc was 1 / `ACQ:SRAT?`, and the screen's period matched (100 kHz at 3.47 us/div: 2.86 div, 2.88 expected, within a
column); 150 ms/div rolls (with Mode Auto). Stopped, 3.47 to 3.4 to 3.5 us/div redrew the record, its frequency unchanged. Fine off went
to 5 us/div; Fine and 3.47 us/div survived a power cycle and a restart through the loader. The Scale row, F1's Left/Right (3.3 to
3.6 us) and a reference's toast and `REF1:SET?` (`3.470e-06`) gave the fine values.

Tests: `test_timebase` (rounding, names, the grid, a fine setup's window), `test_gw_zoom` `fine` (a Single at 3.47 us/div drawn
against its record, its period, a fine step stopped, Fine off), `test_settings_acq` (stored and applied under both gateware).

## Fine V/div

Channel > Fine (`:CHANnel<n>:VERNier`, Keysight's name; 2026-12-21), a switch per channel, under our gateware only: Up/Down and the V/div
row step 1.0, 1.1 ... 9.9 of each decade, and `CHAN<n>:SCAL` takes its value to three digits, within 10 mV to 10 V at the BNC. Off
puts the nearest step (by ratio) back. Stock's gateware: the row is muted, `VERN ON` is `-241`, a stored fine value loads as its nearest step.

Checked on an HDS242S (2026-12-21, commit `5fb3e17b`, a 1 kHz sine from Gen Out through a 1X probe): at 1.1, 0.72, 0.51, 0.35, 0.26 and 0.21 V/div the
trace was as tall as it should be within 1 row (2.2 of 192 at 0.26), Pk-pk 2.02 to 2.16 V for 2 V and `WAV:DATA?` the same; stopped, one
record redrew right at four V/div; across the relay (0.19 to 0.21 V/div) 0.50 to 0.53 V for 0.5 V; the switch, V/div and level
survived a power cycle; two channels keep their own. The zero line and the level's marker are off by the same counts as at a 1-2-5
step (up to 1.8 at -3 div, the position DAC's; the crossing 0.5 to 1.8 below the level's marker), so by more rows: 3.9 at 0.21 V/div. The least sine that
triggers is 10 counts at the best level, at a step as at 0.21 V/div, where that is 0.95 division.

There is no new analog range and nothing new in the gateware. A fine V/div is measured at the next coarser step, its *range*, so what
fits the screen fits the ADC, and TRACE_GAIN (8.8 bits, rounded) magnifies it by range / V/div: up to 2.5 times, 10 to 25 counts a division
instead of 25 (2.1 V/div: the 5 V range, x2.38, 10.5 counts). Owon's unused gain codes, which may be steps between, are not used.
VRT_TRIM and the rest of the calibration are the range's. The attenuator moves where the range crosses 200 and 500 mV, as ever: with
a fine V/div between 200 and 210 mV.

Two scales follow, one for each kind of number, and every user of a V/div takes one of them:

- **Samples count 25 to a division of the range** (`range`, `rec_range`): the readings, `WAV:`'s preambles and `WAV:VIEW?`, `WAV:MEAS?`,
  Span Record, saved records and their CSV, the decoder's CH1 - CH2, a reference's points, clipping (`>`, `<`: the ADC's end, not the
  screen's), the trigger's registers, its hysteresis, and Self calibration's trims.
- **Rows are 25 to a division of the V/div shown** (`uv`, in microvolts at the BNC): its name, `CHAN<n>:SCAL?`, the position and
  `CHAN<n>:OFFS`, the cursors, the trigger level's marker and its limit of +-4 divisions, and TRACE_GAIN.

The position is in rows, and the DAC moves the samples by as many counts of the range; TRACE_POS takes the difference off (`look_of`), so 0 V is
drawn at the position, and at any position the screen's 8 divisions stay within the ADC. The trigger level is whole counts of the range, so
its steps on the screen are up to 2.5 rows; the arrows move it about 0.2 division, 2 to 5 counts. The hysteresis stays 12 counts, which is what
the converter's noise is measured in, so on the screen it grows with the gain: a signal has to swing up to 1.2 divisions to trigger
where at a step half a division does.

Running, a V/div changed within its range writes the view alone (`fh_rescale`): no capture, average or roll starts again. Another
range restarts the capture as before, and the gain goes with its first picture (`begin`). Between captures that the MCU starts itself
(longer than 33 ms) the picture on the screen keeps the old scale until the next record, as after a change of step. Persistence
starts again. Stopped, any V/div draws the stored record.

High resolution: a sum of n samples takes 256 / n of TRACE_GAIN's 256, so at least three a value are taken with one channel (it was two
at 8 us/div alone). With `ACQ:MDEP 4000` two remain at 8 to 11.9 us/div, and there more than 2 is drawn as 2 (the readings are right).

Stored: the core's `ch<n>_range` is the nearest step, for older builds, and the level is kept in that step's counts, so they find the same volts
within a count. The exact V/div and the switch take 12 bits a channel in Acquire's block (`vdiv.h` `vdiv_code`), and both trigger levels also
their count of the range in the trigger's block, since +-4 divisions of a fine V/div reach past the nearest step's. A reference keeps its range,
whose counts its points are, and the fine V/div in header bytes 26-27: *Fixed* draws it as tall as it was, an older build at the range's scale.

Tests: `test_vdiv` (every value of three digits: range, nearest step, name, code; rounding, the grid), `test_scope_keys` (arrows, level
steps and limits at five positions, Fine off), `test_scope_ui` (the row, marker, cursors, references), `test_settings_acq` under both gateware,
`test_gw_zoom` `fine_vdiv` (running at nine V/div and positions: gain, rows, readings; a Single and its level against the panel, then at six other
V/div; high resolution, averages, roll), `test_gw_scpi` `fine_vdiv` (readings, `WAV:VIEW?`, `WAV:DATA?` and the level agree, running and
stopped), `test_gw_selfcal` and `test_gw_meas` (fine V/div given back), `test_gw_fast` (persistence).

## Interpolation

Display > Interpolation, Sinc or Linear (`DISP:CONT INTERPOLATION`, OpenOSC's name and order; owner, 2026-12-21: Sinc is the default on
every model), with an image that has FEATURES bit 9. The gateware draws the sin(x)/x curve through the samples, 16 taps at 64 places
between two of them, where it drew straight lines; `trace_sinc.v` puts out four values a column, and rows, brightness, persistence, the
600 points and MEAS are of those.

**Checked on an HDS242S** (2026-12-21, image 32AC5CA2, a 1X probe on Gen Out): sines of 1, 5 and 10 MHz at 100 to 5 ns/div with one channel and two:
frequency and period exact in both modes, Pk-pk with Sinc never under Linear's (10 MHz: 1.12-1.14 V against 1.10), rise time 29.6 ns
against 32.0 at 10 MHz. The gain shows most with two channels at 20 MHz (well past the 1X probe's bandwidth, so only the look counts there), where Linear's crests are flat or pointed and differ from one to the next. With **one** channel
small bumps stay on fast slopes in both modes, *likely* the halves of the interleaved ADC not matching (self calibration's image step
wasn't run first). A 1 MHz square's preshoot grew by one count of 100; the probe's edge, some 50 ns, was too slow to show the ringing computed for faster ones.
`viewcheck.py` passes, `WAV:DATA?` is the same bytes in both modes, the choice survives a power cycle, and the panel ran at 33 frames a second.

**The capture rate:** 7,575 a second in both modes with the whole memory. A shorter record waits for the pass, some 115 us: with `ACQ:MDEP 8000`
8,600 a second with Sinc against 30,300 with Linear. So Linear is the choice for the most captures of short records.

- **When** (`curved` in `scope_hw_fh.c`): at a sample a column or less, on a record of every sample (DIV 1), so to 100 ns/div with one
  channel and 200 with two. A record the divider thinned holds what lies above half its rate folded back, and the curve would ring about
  13 % at every edge however far it is zoomed, so it keeps its lines; so do peak's pairs and roll. Peak and high resolution are plain
  samples at these timebases, so they take it; averages and segments too. The gateware by itself refuses pairs, a ring
  written through and more than a sample a column, not a thinned record.
- **TRACE_INTERP is part of the view** (`struct look`): written with it before TRACE_CTRL, so the setting acts at once, running
  and stopped, and only where it changes the drawing; a picture kept after a Stop then gives way to the last capture. Persistence starts
  again (`struct placed`). Without the bit the register is never written.
- **Readings:** a point of MEAS is a quarter of a column then, so its rate is 100 over the s/div (`m->rate_hz`), in place of the
  record's; periods, widths, rise and fall times and the screen's frequency count in that. After a change the set on the screen
  is the old view's for a frame or two, in the old view's points: `set_note` keeps which it is (TRACE_CTRL bit 6 before each write that
  clears it), so a reading then is late but not wrong. Period and widths no longer step by a sample. Maximum and minimum include what
  the curve swings past the samples, as the picture does, so `>` can also come from that near the screen's edge.
- **The readout before a pass** (`screen_curve`, `sinc.c`) works out the same 1,201 values from the record, to the bit, so `WAV:VIEW?`,
  a reference saved and the amplitude's points don't depend on the moment. An average is read with its 16 bits for it. The
  table (`sinc_coef.h`, 1 KB, generated with the gateware's) lies past the fast flash; some 5 ms a channel, estimated.
- **On the samples stay** `WAV:DATA?`, `FRAM?`, `ENV?`, `PRE?` and `WAV:MEAS?`, saved waveforms, the decoders, Span Record, the trigger
  and the counters. The trigger's crossing is still a straight line's between two samples (`ACQ_FRAC`), so a trace may cross the
  level a little off the marker (in the model up to 0.6 ns at the foot of a 24 ns edge; `test_gw_scpi` `view_axis`).
- **Stored** in the switches block's first spare byte (offset 250, 1 Linear), kept as it was under stock's gateware or an older image.

Tests: `test_sinc` (the filter against sines to 100 MHz at 250 MS/s, flat records, its two halves, the ends of the range),
`test_gw_curve` on the model: `exact` and `formats` (the 600 points before a pass, from it, and by the filter over the record read
back, the same to the count, and the panel: 5 to 100 ns/div, one and two channels, past the record's ends, a fine V/div, Linear,
averages, segments, peak and high resolution, a thinned record), `readings` (periods, widths, edges and swing of sines of 10 to
50 MHz and of squares with 6, 11 and 22 ns edges), `setting` (running, stopped, with persistence, over an init, and the period
read before the new picture), `without` (the bit read as 0: lines, 250 MS/s points, nothing written). `test_gw_scpi`
`view_curve` (`WAV:VIEW?` against the screen's points, `WAV:DATA?` the same either way), `test_settings_acq` under both gateware,
`test_record`, `test_menu_scpi`. `test_gw_zoom` and `test_gw_display` take the trace between two samples from the curve.

## Thin trace

Display > Thin trace (`DISP:CONT THINTRACE`, our own name: OpenOSC has none), on by default since 0.26.0 (owner; an updated scope keeps the setting it stored, Off before), with an image that has FEATURES bit 11
(issue #10, whose author measured 4.2 px with ours and 1.3 with stock V12's on a quiet line). TRACE_INTERP bit 1:
each column draws its own span, not a row wider each way nor joined with its neighbours'. So noise keeps its height, and a line gets
thinner by two rows or a little more. It is part of the view (`struct look`) and of what places the trace (`struct placed`), as the curve
is: applied at once, running and stopped, and persistence starts again. Readings, `WAV:VIEW?` and the 600 points don't depend on it, and
references are one pixel thick anyway. Stored in the timed pulse's
block, its first spare byte (offset 322, 1 on; upstream has it at 251, which holds Decode > Show as Dec here).

**Checked on an HDS242S** (2026-12-24, image 3F13C152), rows lit a column, off and on: a quiet line 3.1 and 1.0 with both channels, 4.6 and
2.6 with CH1 alone; a 1 kHz sine 9.1 and 3.8, a square 9.7 and 4.1. No empty column, edges joined, no band left with Persistence, kept over a
restart. The owner: looks good, off stays the default.

Tests: `tb_trace` (half its pictures thin), `test_gw_curve` `thin`, `test_settings_acq`, `test_record`, `test_menu_scpi`.

## Fault recovery

A lost PLL lock resets our gateware: every register back to its start, locked, so the ADC's clocks stop, the generator is off at
0 V and the attenuators' lines stay where they are, all without the firmware. `gwfault.c` (hardware-free, over `struct gwfault_ops`;
`gwfault_hw.c` has the scope's side) brings the rest back without a restart:

- **Noticed by** two reads every 10 ms, in every mode: ID0 and STATUS (`4648`, `0003`: the lock there and unlocked). Two values
  that differ, so a bus nobody drives can't pass, and two bad readings in a row, so a single one does nothing. Only under our
  gateware with a map this build drives; not in the `BENCH_LOCKED` build.
- **Then** nothing more is written to the scope's registers (`scope_down`), and the generator counts as off at once, so the screen and
  auto power-off go by it even if the recovery is given up; self calibration, Auto Setup, the bench's holds and
  a host's record lease end and give back what they had borrowed. When ours answers with READY again (within 3 s): the
  panel, palette and backlight, METER, then `scope_restore`, which is the boot's setup with the settings as they are (the attenuators' lines
  as read back, so no click), and the generator's off state. The panel's setup takes about 0.3 s of it; a clock lost again
  meanwhile counts as the next fault.
- **After it** the scope runs as before, a Single still waits, a stopped scope has no record. **The output stays off** whatever it was,
  and a toast says so. References from the data flash are drawn again.
- **Bounded:** three recoveries, each within a minute of the last, then no more: the gateware is locked, and a message box on the scope
  screen says to switch off and on, and to load stock's image with `gateware.py reload golden` if it returns. The same, without
  the lock, when nothing answers for 3 s or another gateware does.
- **Golden is not loaded automatically.** The firmware can't tell that the golden copy is stock's and good, a load drops the
  attenuators' lines and puts Gen Out at about +3.5 V for its time, and a fault that comes back would do so again and again.
- Reading it: `:DEBug:GATEware:FAULt?`; making one: `RESet` or `LOCK` ([scpi.md](scpi.md#debug-commands)), only
  while STATUS reads 3 under this build's map; the gateware takes the reset's key only while unlocked. `test_gw_fault` drops the
  model's lock and checks the registers, the pins and the bounds.

## Older images

VERSION stays `0001` while registers are added, so a build can meet an image that lacks some. FEATURES (`0F`) says which it has:
the boot's log names an image that lacks one this build uses (`SCOPE_HW_FEATURES_USED`), `:DEBug:GATEware:FAULt RESet` is refused
without its bit, and `gen.c` reads GEN_ZERO back after writing it and logs a difference (the shut group then isn't at this unit's
0 V). Without bit 2 the firmware starts each capture itself, as before; without bit 3 maximum and minimum are the last
capture's; without bit 4 Persistence is greyed and refused; without bit 9 Interpolation is, and the trace is lines; without bit 11 Thin trace is, and the pen is three pixels; without bit 10 there is no UART trigger, without bit 13 no I2C trigger. None of it stops the scope.

## Captures that follow by themselves

Running, where the image has FEATURES bit 2, the setup doesn't roll, isn't a Single's, fits half the ring and takes at
most 33 ms (to 2 ms/div at a set length or the whole memory; at 5 ms/div, and at 2 for one channel in high resolution, DIV is past the 255 it may be), the gateware starts each capture and draws them all,
joined, each frame ([registers](gateware-registers.md#registers),
[design](gateware-design.md#captures-that-follow-by-themselves)). `scope_hw_fh.c`:

- `live_fits` decides at each setup; ACQ_MODE gets bit 7 (REPEAT) and, while running, TRACE_CTRL bit 7 (LIVE) in place
  of the hold. The view is the planned one: the trigger word on its place, each record's own offset added by the
  gateware. It is written before the start.
- `take_live` reads ACQ_RECORDS and ACQ_PLACE where a single capture's end is read from ACQ_STATUS, SUB and FRAC: in
  `poll`, before a capture is dropped, and around a readout. One read of both can mix two records for 0.1 us while
  running; after a stop it can't.
- A Stop (a pause for a host's record reads too) leaves LIVE on, so the frame's picture, with every capture since the picture last
  changed, stays. The last record alone replaces it as soon as it would be drawn another way: `view_write` compares the view's
  registers (`struct look`) with those of the Stop, so a move, a zoom, another V/div or CH2 on or off redraws, and a menu, another
  screen and back, or a record read doesn't. With no capture since the last change of setup the record is drawn at once.
- What is read meanwhile: maximum, minimum and Vpp are the picture's, the other measurements, the 600 points and every
  record read (`WAV:DATA?`, `WAV:MEAS?`, CSV, decoders, Measure > Span Record) the last capture's. After the redraw all are.
- Changed settings write TRACE_CTRL before the new start, so no picture mixes two setups.
- A screen readout that can't use POINTS (high resolution in other units) stops the captures for its second try and
  starts them again.
- Every reader of a whole record pauses the scope first, as before.

**Persistence and Clear display** (`scope_set_persist`, `scope_clear_display`; Settings > Display, `DISP:CONT`):

- Off by default. Switched on, the [gateware](gateware-registers.md#persistence) keeps the highest and lowest row of
  each column, over Runs, Stops and record reads, until something moves the trace. `persist_look` holds what that is
  (`struct placed`): the timebase and horizontal position, each shown channel's V/div, position, coupling and bandwidth
  limit, CH2 on or off, every trigger setting but the sweep, Peak or high resolution, the record length, the trims. A
  difference writes TRACE_CTRL, then TRACE_PERSIST `3`. 200 ms later, running, it starts once more, as the front end
  may still settle.
- Off while rolling, by itself (the trace moves all the time); the setting stays.
- Clear display is the one place for whatever adds up on the screen: persistence starts again from the picture shown,
  and a picture kept after a Stop gives way to the last capture. Averages and statistics join it when they exist.
- Stored in the Acquire block's spare byte (offset 138; 1 is on, anything else off), so older records read as off. Under
  Owon's gateware, or an image without the bit, the stored choice is kept and not applied.

**Two levels of brightness** (FEATURES bit 6) need nothing written: of a frame's captures the gateware draws the last bright,
the others dim ([design](gateware-design.md#the-last-capture-bright-the-others-dim)), in persistence's colour and a kept
picture too. A screenshot gives the dim rows the palette index nearest to half the trace's colour, the border's, so `featcheck.py` finds them
against a picture without them. `WAV:VIEW?` and `WAV:FRAM?` give the last capture's points, never a frame's joined ones.

What a glitch's chance is, at 5 us/div with the whole memory: the screen shows 60 of a record's 131 us, so a single one is
seen 45 % of the time; with an image without the feature, one record a 15 ms frame, 1 time in 250 (both computed).

Tests (`test_gw_fast`): 32 ns spikes 45 us apart for 135 us, of which some record's view always has one, are on the
panel and in the maximum in 16 of 16 tries among thousands of captures, dimmed unless the frame's last capture has one; 435 records in 4 frames drawn within 2 rows of
the ideal sine at 5 ns to 20 us/div, both edges, one and two channels; 8 stops after such spikes, which stay on the
panel through a record read and go with a move, another V/div or CH2 on; 60 stops at random moments, each record whole,
its trigger its own, and in 16 to 0.3 of a value; a Stop with no record to keep waits for one; persistence's band after a spike, through a record read, a Stop and Run, gone after each of 13
changes and a Clear; the rate, below; at 1 and 2 ms/div, where frames go by with no capture, the trace and its extremes in
each, a Stop answered at once with a whole record, the rest after an attenuator step, Normal's wait counted from the arming,
and persistence's band and its Clear. `test_gw_scope older` runs the MCU's own starts again, with FEATURES bit 2 read
as 0.

| s/div | Captures a second in the model, whole memory, one channel |
|---|---|
| 5 ns to 5 us | 7,525 (7,576 on an HDS242S at 5 us) |
| 10 us | 3,800 |
| 20 us | 1,900 |
| 50 us | 950 |
| 100 us | 550 |
| 200 us | 300 |
| 500 us | 120 |
| 1 ms | 62 |
| 2 ms | 31 |
| 5 ms and slower | started by the MCU, 12 at 5 ms |

The MCU started those at 1 and 2 ms/div too until 2026-12-20 (a limit of 15 ms): on a 200 Hz square in the model 32 and 22 a
second, now 50 and 28, the same with a host asking for the screen all the time.

## Self calibration under ours

Only in a build that opens the ADC's, the front end's and the attenuators' groups (`BENCH_GROUPS` `0E` or all), as the steps go
through every range. Both steps as under stock ([internals.md](internals.md#self-calibration)), at stage 4's clock timing (phase 3; CH1 alone interleaves
with both edges rising and G3 high). What each trim is under ours:

| Trim | Register | Found by |
|---|---|---|
| Zero, per range and channel | FE_POS `62`/`63`, added to the position's value | the zero step |
| Gain of half B over A, per CH1 range (stock's `5A`) | VRT_TRIM_B `65`, one part in 1024 a step | the image step |
| Offset of half B, whole counts (stock's `B3`) | VRT_OFFSET `66`, bits 15:8 | by hand, `:DEBug:ILV`; the image step logs the difference it sees in hundredths of a count |
| Clock phase (stock's `D0`) | none | refused: ours has one fixed phase |

- **Trims found under one gateware are never applied under the other:** ours have their own block of the settings record, `own`
  ([internals.md](internals.md#settings-storage)); the set that isn't running is kept as stored, through saves and Restore defaults.
- The steps set what only ours has and put it back: Sample instead of Hi-res, 8K record length, trigger type Edge, no
  holdoff. A trim starts the capture again, and each wait is at least a fresh record's time (`scope_fresh_ms`, with Auto's own
  wait) and 0.1 s.
- **VRT's output is cut to 8 bits**, so near a gain of exactly 1 a small trim changes only some codes; the image step measures what
  the record shows, so it finds the best there is.
- `test_gw_selfcal` runs the image step, the wait between two of its reads with the level off the tone (Auto's own trigger) and the zero
  step's first correction on the model; the bench has not run either yet.

## Trigger kinds and holdoff

Our gateware's trigger kinds (`docs/gateware-registers.md` "Trigger kinds") and holdoff, through `scope.h`:

- **Settings** (`struct scope_trigger`): the kind (Edge, Pulse, Runt, Window, Slope, Timeout, Nth edge), OpenOSC's time
  condition (Greater, Less, Inside, Outside, Any: strict, `t > lower`, `t < upper`) with its lower and upper time (1 ns
  to 1 s, OpenOSC's defaults 1 us and 10 us), the second level (runt, window, slope; at the probe tip as the first, kept
  to whole counts within the screen), the Nth edge's N (1-65535, default 2) and holdoff (0 off, up to 1 s). The edge
  setting (`enum scope_edge`) is each kind's direction, with Either for Edge and Runt only ([below](#either-edge)): a pulse's or runt's polarity, the window's enter or exit, the slope's way, the level
  Timeout waits in. Timeout's time and the Nth edge's idle time are the lower time. Our runt has no width condition: the
  condition is ignored for it and its page has no When or times (provisional, 2026-12-19: chosen for the owner, to
  confirm; SCPI: `docs/scpi.md`).
- **Counts** (`scope_hw_fh.c` `write_kind`, at each capture's start and each trigger change): the times in the
  trigger's samples, 8 ns, 4 ns interleaved (`scope_trig_step_ns`), whatever DIV is. A strict condition takes the
  sample past the time (`t > lower`: T1 = lower / step + 1, as w >= T1), a strict upper the time rounded up (`t <
  upper`: T1 = ceil(upper / step), as w < T1); holdoff is rounded up. So a timebase change that turns interleave on
  or off rewrites them (1 us: 126 samples at 8 ns, 251 at 4). Inside and Outside take the two limits in either order,
  the smaller as the lower, as OpenOSC sorts them (`trigger_qualifier.cpp`).
- **Auto** triggers by itself after one screen's time (at least 100 ms) plus what a real trigger of the kind needs
  from the arming: the limit the condition uses (the larger of the two for Inside and Outside, none for Any), the
  timeout's or idle time, and the holdoff (`write_wait`, ACQ_WAIT; a record lease's `fresh_ms` with it). Without that
  a 30 ms timeout never showed a real trigger in Auto (review of 3b7d0776).
- **Roll:** with a kind other than Edge the slow timebases that would roll take triggered records instead, as OpenOSC's
  (`rolling()` in `request.hpp`); Edge rolls as before (provisional, 2026-12-19: chosen for the owner, to confirm). A
  kind change that turns roll on or off is a full setup, as a roll mode change.
- **Auto Setup** measures with Edge: from another kind, or from Either, it sets Edge, rising (OpenOSC's `auto_setup.cpp`), keeps it when
  it succeeds and gives the kind and its direction back on a cancel or without a signal.
- **Stock** has Edge alone (`scope_hw.trig_kinds` false): `scope.c` refuses the other kinds, the condition, the
  times, N, the second level and a holdoff other than 0; the Trigger page keeps stock's eight rows and
  `regtrace --fpga-only` is identical. The settings record grows by a 24-byte block (offset 144, its own check, zeros
  Edge and holdoff off); under stock a stored block is not applied and is written back as it was, so a fall back to
  stock's gateware loses none of it (as for Hi-res).
- **UI:** under ours the Trigger page starts with Type and shows only the kind's rows (`ui_trig_rows`), Noise
  reject and Holdoff before Force trigger; Lower and Upper are greyed where the condition doesn't use them and step by the trigger's
  sample, up to 1 s as over SCPI. The top bar shows the kind's glyph in place of the edge's (`kind_icon`), and a
  hollow second marker shows the second level. A kind set by a host while a number editor is open on the page leaves
  its rows until the editor closes; then the page keeps the same setting's row where the new kind has it. Up and Down move the first level, OpenOSC's primary one; the second is set in the menu or
  over SCPI (`TRIG:LEV:LOW`/`HIGH`, `docs/scpi.md`).

Tests: `test_gw_trig` on the harness, two channels at 5 us/div: each kind fires on a stream that should fire it and
not on one that shouldn't (edge; pulse over 1 us, under 300 ns, inside 400 ns to 1 us, the record's pulse as wide;
runt, window, slope between two levels; timeout 2 us, the record high that long up to the trigger; the third edge
after 2 us without one), and each the other way (a low pulse, a runt downwards, leaving the window, a falling slope
told from a slow rising one, a level held low, the third falling edge); widths at the limits at 8 ns and at 4 ns (one
channel interleaved), both polarities: over 1 us not at 125 or 250 samples, at 126 or 251; under 300 ns at 37 or 74,
not at 38 or 75; Outside and Inside with the limits in order and swapped, Any; holdoff of 10 us and 3 us on pulses
coded by width, the trigger taken the first counted one from the arming at three skews; T1, T2 and HOLD at 8 ns, then
4 ns with one channel at 200 ns/div, and back; roll at 100 ms/div off with Pulse and on again with Edge; ACQ_WAIT for
each condition, the Nth edge and holdoff, and in Auto a 30 ms timeout on a level that rises 80 ms after the arming
triggering for real at 110 ms. `test_gw_settings` (`test_settings_acq.c` on the harness): a stored runt applied into
the registers and collected back byte for byte, every field changed and stored, the defaults stored as zeros.
`test_gw_meas` Auto Setup from other kinds, `test_scope_ui` the rows under an open editor, `test_zoyi_scpi` the
commands' round trips, ten-digit times, the runt's conflict, the band judged in counts and stock's refusals,
`test_record` the block, `test_settings_acq` stock keeping a stored Runt and holdoff through two saves, `test_ui` the
rows of each kind and their 1 s limit.


### UART trigger

Kind 7 of [Serial triggers](gateware-registers.md#serial-triggers) (FEATURES bit 10, `scope_can_serial`; built 2026-12-23):

- **Settings** are `struct scope_serial` in `scope.c`, set whole by one setter. **The line's format is the decoder's:** `sertrig.c` `sertrig_poll`, every
  main-loop pass, takes `decode_serial_line` (baud, bits, parity, polarity for the trigger's channel) to `scope_set_serial_line`, which writes only a
  change. So `scope*.c` knows nothing of the decoder.
- **With the baud rate on Auto** `decode_scpi.c` `note_baud` keeps the last rate found by a UART-type decode: one that reads at least half of the frames
  without a framing error, and in place of an earlier one only where that one reads the record worse, or for a faster one where a quarter of the pulses (3 at least)
  are too short for the earlier: a faster line's frames, apart, read without an error at the slower rate, and two pulses of noise look like a fast one. Bytes such as `CC` alone have no pulse
  under two bits and look like a rate of about half, with no error at either, and a trigger on such a byte fills the screen with it.
- **No rate, or one past the hardware's:** `write_trigger` writes kind 0 in the start bit's direction, DC, so records come and the decoder can find the rate.
  `scope_serial_state` tells the top bar, the toast and `STATus?`.
- **Registers:** T2 = 32000000000 / baud in 64 bits, T1 = the idle time x 125 and COUNT only with a burst, COND and the value only with Data. The gateware
  itself starts its receiver afresh where the line's format, the bit time, the polarity or the channel changed. The other kinds' writes are as they were. ACQ_WAIT adds the idle time and a frame of 12 bits, up to its 34 s.
- **Coupling:** `scope_trig_ac` is false in this kind, so the level is DC's, the coupling field 0, and the coupling set stays for the next kind. The
  edge setting stays too: TRG_MODE bit 0 is the idle level here.
- **Kept** in a block of its own (`struct settings_serial`, [internals.md](internals.md#settings-storage)); the trigger's block says Edge, as older builds refuse
  a kind they don't know. Without the bit the block is kept as stored until another type is picked. Applied before the level, which is this kind's.
- **Checked on an HDS242S** (2026-12-23, image 0D95FD02, a 10X probe on Gen Out): `featcheck.py --only serial` SAME, 26 of 26 twice: bytes and their comparisons, the
  Nth after a silence, parity and framing errors, a line that idles low, one without a pause, 115,200 baud and 10 Mbaud, Auto. The place was 5.9 to 10.3 ns off at
  10 Mbaud and -5 to +34 ns at 115,200 (a bit is 8.7 us), by the place it had then, 56 ns after the middle. The other kinds, segments and the generator as source as before.
- `test_gw_serial` runs frames into the model: each event, comparison and burst lands on a frame that the decoder reads as that one.
- **The place** is the bit's middle: `late_now` takes the receiver's 7 clocks off wherever a record's trigger is read (`trig_of`, `planned_trig`, the view, segments; since 2026-12-25), as it does I2C's 18. A
  record keeps the delay it was taken with (`fh.late`, latched at its start), so a change of type while stopped doesn't move it.

### I2C trigger

The same kind 7 with TRG_SERIAL bit 15 ([registers](gateware-registers.md#serial-triggers-i2c); FEATURES bit 13, `scope_can_i2c`; built 2026-12-25, [run on an HDS242S](gateware-i2c.md#on-a-scope)). To the firmware it is a kind of its own,
`SCOPE_TK_I2C`; `scope_kind_bus` is true for it and UART.

- **Settings** are `struct scope_i2c` in `scope.c`, set whole by one setter; masks and the second byte come from SCPI alone, and a value set in the menu drops them. **SDA's channel is the decoder's** (`decode_sda`), taken by
  `sertrig_poll` every main-loop pass and written only when it changed.
- **Registers** (`i2c_words`): T2 the address byte, its mask and the value's, T1 the byte before with its mask, COUNT the Nth. With two bytes asked for the gateware compares the second, so the first goes to T1 and the count is one more.
- **Two levels:** TRG_LEVEL is SDA's channel's own level, TRG_LEVEL2 SCL's (`write_level`), each with its channel's V/div, position and trim. `scope_trigger_source` only says whose level the keys and `TRIG:EDGE:LEV` move.
  Choosing the type calls `scope_level_mid`: the middle of a channel's swing, left alone below 5 counts of it.
- **One channel:** choosing it is refused (`-221`); with CH2 switched off while it is the type, `write_trigger` writes the source's falling edge, and the kind again as CH2 comes back.
- **Auto waits** 0.9 ms a byte (nine bits at 10 kHz) for the Nth and two more, past the usual wait (`trig_need_ns`).
- **Kept** in a block of its own (`struct settings_i2c`), with the other channel's level; the trigger's block says Edge.
- `test_gw_i2c` runs transactions into the model and compares the byte at the trigger with the decoder's reading of the same record, the place to the sample; `gw_settings` keeps its settings block.
- **To check on a scope:** real edges and pull-ups, crosstalk between the channels, the place, the levels' middle, buses of 100 and 400 kHz and 1 MHz. `featcheck.py --only i2c` needs no bus: one table on Gen Out into both channels, whose
  different levels make SDA and SCL of it.

### Either edge

Edge > Either (the Trig key's third press, `TRIG:EDGE:SLOP EITHer`; owner, 2026-12-20) writes direction 2 to TRG_MODE: a
crossing of the level either way triggers, and with Runt a runt either way up (`TRIG:POL EITHer`). Only these two kinds
offer it, as on Keysight's 4000X (its edge slope and runt polarity; pulse width, transition and Nth edge take one
direction; its `ALTernate` is not built): picking another kind from Either makes it rising. Under stock's gateware it is
refused and the key goes between the two edges.

- The top bar shows a double arrow between two levels, for a runt one up and one down.
- Auto Setup turns Either into rising, since it would draw the signal both ways round; a cancel gives it back.
- The settings keep it as a bit of the trigger's block beside the record's old edge byte, which says rising: an older
  build, or stock's gateware, then triggers on the rising edge and the bit stays for ours.

`test_gw_trig`: a stream that only rises and one that only falls, Either triggering on both, the two edges on their own;
runts up and down with Either and no trigger on full pulses; the other kinds back to rising. `test_scope_ui` the key,
`test_gw_meas` Auto Setup's cancel, `test_zoyi_scpi` the words and refusals, `test_settings_acq` the stored bit under
both gatewares.

### Trigger coupling

Both take a running mean off the samples before the comparison (TRG_MODE bits 12:8, the mean over about 2^n clocks of
8 ns), a first-order high-pass with its corner at 125 MHz / (2 pi 2^n). The level is relative to the mean, and LF reject
shares AC's (Trigger > Coupling, `:TRIGger:COUPling`; owner, 2026-12-20, to be as on Keysight's 4000X):

| Coupling | n | Mean over | Corner | Keysight's |
|---|---|---|---|---|
| AC | 21 (20 until 2026-12-20) | 16.8 ms | 9.5 Hz (19 Hz) | 10 Hz |
| LF reject | 9 | 4.1 us | 38.9 kHz | 50 kHz |

n = 8 would give 78 kHz, so 9 is the nearer; the filter's bits hold every step up to n = 24 (its test, against the
formula). Interleaved it averages each clock's two samples, so the corners stay.

- **Settling:** a capture the MCU starts begins the mean again as the plain mean of the samples since, so it is there at
  once whatever n is, and a new start, level, position or V/div costs no more with 21 than with 20 (an attenuator step
  waits its 100 ms before that start). Captures that follow by themselves keep the mean: a step of the signal's DC then
  dies away over 16.8 ms, to a hundredth after 77 ms (39 with 20), inside the 100 ms Auto waits at least, so its wait is
  unchanged.
- **LF reject is also a phase shift:** near its corner the trigger comes earlier than the signal's own crossing (45
  degrees at 39 kHz), as on any such filter. An edge much faster than 4 us passes whole.
- The frequency counters see no mean: they follow the channel's DC level, as with AC.
- The settings keep LF reject as a bit of the trigger's block beside the record's AC, which an older build or stock's
  gateware takes instead. Under stock's gateware it is refused and the menu row has two choices.

`test_gw_trig` on the model: after a step of 100 counts the trigger at 37 comes after 16.7 ms with AC (9.5 Hz) and after
509 samples with LF reject (38.9 kHz); with LF reject a sine of 100 counts at the corner reaches 66 and not 76, at 2 kHz
not 12, at 1 MHz 95. `test_gw_scpi` the words, TRG_MODE and the refusals.

### Noise reject

Trigger > Noise reject (`TRIG:EDGE:NREJ`; owner, 2026-12-20, as on Keysight's 4000X, whose `:TRIGger:NREJect` is also of
every type) writes 24 counts to TRG_HYST instead of stock's 12 (`scope_hw_fh.c` `trig_hyst`; 25 counts a division). Off
by default, kept in the settings (a byte of the trigger's block with its own check), refused under stock's gateware.

- **Near the ADC's ends** a band as wide could lie past what the samples reach (VRT's clip times its trim, about 109
  counts with CH1 alone, 116 with two channels), and nothing would trigger. So the band goes only as far as the samples
  do, on the side the next edge is armed from (both sides for the types that use both), and never under 12: what
  triggers without noise reject by a full swing triggers with it. With CH1 alone a level within about 3 counts of the
  screen's far edge (a rising edge at the bottom, a falling one at the top) is out of reach at 12 counts already.
- **Runt:** at most half the distance between its two levels (at least 12), or its band would pass the other level.
- **The frequency counters use the same register** (freq.v), so with noise reject a signal that falls less than 24
  counts below the level gives no count: the frequency then comes from the screen's period, as without a count before.
  The edges of the measurements (period, duty, widths) have a hysteresis of their own (an eighth of the swing).

`test_gw_trig`: a ramp of 48 us over 120 counts with +-9 counts of noise triggers the wrong way round without noise
reject and not with it, in both directions, and the right way in both; +-20 counts trigger only without it; a full
swing at levels of +-80 to +-100 counts, one and two channels, triggers with it wherever it does without; the band read
back for a pulse, and for a runt, which still fires.

**The review of 3b7d0776 and 5bedc87a** (fixed here): a Stop dropped a capture whose trigger came after its own time
(`busy_ms` judged by elapsed time alone; now by its state, above); Auto Setup kept the kind, so a qualified kind it
never fires left Auto's own trigger drawing; Inside and Outside with the lower limit above the upper never fired;
`TRIG:WHEN` was taken for Runt, which has no width condition; Auto's own trigger came before a long limit's real
one; time replies had 7 digits (100,000,008 ns read 0.1 s); the menu's times stopped short of 1 s; a host's kind
change moved an open editor to another row; `TRIG:LEV:LOW`/`HIGH` judged the order before rounding to counts.

**The review of c322ef60 and 3263b87e** (fixed here): `TRIG:MODE RUNT` answered `-221` at the default condition
(now always taken; only `TRIG:WHEN` other than `ANY` while Runt is set is `-221`); a power-off during Auto Setup
stored its temporary trigger (now cancelled first, as self calibration); the first Stop on an armed capture showed
nothing (now a message) and its record didn't count as the Single's; a restart after the record was dropped, and the
first capture out of roll, let a Stop stop at once with no record; the decoder's tick restarted a slow kind's every
record; `run.py` dropped a Verilator build's timeout message when its last lines held a `%` line, keyed builds by a
failed `--version` and didn't name the bench that hung (`tests/test_gw_run.py`).
