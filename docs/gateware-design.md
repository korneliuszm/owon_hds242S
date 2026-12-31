# Gateware design

Status, 2026-12-18: the skeleton, the bus, the system registers, the MCU's side of the display and the capture
(sampling, peak detect, high resolution, roll, every trigger kind, a trigger delay, 64K samples), the traces and graticule (moved, zoomed
and scaled), two reference waveforms, the measurements, the 600 screen points and both frequency counters, the panel, the ADC's clocks, the
generator and the meter's lines are built and simulated, and TD places and routes them at 125 MHz ("Built so
far" below); nothing has been loaded into a scope. The rest is first thoughts (2026-12-16) on an EG4X20 design for the
core in [gateware-capabilities.md](gateware-capabilities.md) (64K samples on one channel, 32K on two). The plan is in
[gateware-plan.md](gateware-plan.md), the safety steps in [gateware.md](gateware.md).

## Built so far

| File in `gateware/rtl/` | Does |
|---|---|
| `fh_bench_top.v` | `fh_top` for the bench stages from 3 on: only the groups open so far are driven |
| `fh_top.v` | Pads, clock, reset (until 0.5 ms after the PLL locks) and the vendor wrappers around `fh_core.v` |
| `bus_slave.v` | The MCU's asynchronous bus into the 125 MHz domain |
| `sys_regs.v` | ID, version, build, status, scratch, the reload request, the hardware lock |
| `frame_port.v`, `frame_store.v`, `palette.v` | The MCU's frame into 38 ERAM9K blocks (one read port, the panel's first) and back out, and its colours |
| `shot.v` | The screen read back as stock's screenshot (`A0`-`A5`), without a buffer: each pixel made on demand from the frame store's MCU port, the palette and the trace layer, traces and graticule included, the next one ahead |
| `frame_reader.v` | The frame as a stream of RGB565 pixels with valid and ready: the interface a panel driver takes |
| `panel.v` | The panel's timing with the counts of stock's V8 image ([gateware-registers.md](gateware-registers.md#the-panels-timing)), at 125 MHz / 19 |
| `panel_port.v` | The panel's reset and the serial port to its setup registers, as V8's; which layers are shown |
| `board_out.v` | Backlight, buzzer, the compensation terminal: 1 kHz, or trigger out |
| `meter_out.v` | The meter's lines as stock V8's: T14 from `AA` bit 1, T13 a 54 kHz wave while `AA` bit 0 is 1; open, with no reset (T13 low without the PLL's lock) |
| `adc_port.v`, `adc_phase.v`, `vendor/clock_out.v` | The ADC's data pads, its two clocks (off until the MCU unlocks, opens the ADC group and turns them on) and their phase, and a test pattern |
| `trigger.v`, `trig_step.v` | Every trigger kind on two levels with hysteresis, holdoff and AC coupling, on every sample, two a clock, and the crossing's place between two samples |
| `acquire.v` | One capture, or one after another by themselves: decimation, peak detect, high resolution, roll, pre-trigger ring, a trigger delay of up to 16.7 M words (a counter, no memory), auto and forced triggers; keeps the last complete record shown in its half of the ring while the next fits the other |
| `trig_place.v` | The trigger's place in a complete record, in points, by a serial division |
| `average.v` | Averaging's walk after each capture: the record's values a step nearer to it |
| `record_mem.v`, `vendor/record_block.v`, `readout.v` | The record in all 16 ERAM32K blocks, each with its own output register, and the MCU's way through it at the bus's full pace |
| `traces.v`, `trace_cols.v`, `trace_layer.v`, `trace_pixel.v` | The FPGA's own layer: each frame, 300 columns of each channel's span over a view of the shown record, or all of a frame's records joined (start in 1/256 point, step in 1/65536, interpolated at the column edges, gain and position for each channel, a 3-pixel pen; roll's across the ring's end once written through) into a double-buffered store (4 ERAM9K), drawn under the MCU's frame with stock's graticule and colours; its read port serves the panel first and the read-back between. Two reference slots beside it (1 ERAM9K each): 300 column spans each, written by the MCU, drawn over the traces. Persistence below them (1 ERAM9K a channel): the rows each column has reached |
| `trace_sinc.v`, `trace_sinc_coef.vh` | With TRACE_INTERP, the [sin(x)/x curve](#the-sinxx-curve): 1,201 values in the points' place, by a 16-tap filter between the drawer's word queue and its column engine (four multipliers, no block RAM) |
| `points.v` | The 600 screen points: each column's highest and lowest value's top byte per channel, taken where the column's span is formed, double-buffered as the column store (4 ERAM9K) so the MCU reads what the screen shows |
| `meas.v`, `meas_chan.v` | The measurements of each shown pass over its points in view: extremes, sums, sums of squares, rising edges, widths, rise and fall times, with levels from the last shown pass (four multipliers for the squares); published at once with a sequence count in two banks of LUT memory, read by an index and a data port |
| `freq.v` | A reciprocal frequency counter on each lane's live samples, at its FREQ_LEVEL with the trigger's hysteresis (12 counts at least), and a gate in milliseconds |
| `record_port.v` | The record's one read port, shared: readout goes first and is never held (two clocks in a row after RD_POS, then one a read), the trace drawer every clock readout leaves free; a word comes 3 clocks after its grant; readout's addresses wrap inside the shown record's half, the drawer's inside the one it took at its start |
| `gen.v` | The generator at stock's registers: a 48-bit DDS over the 8192 x 14 table (13 ERAM9K: TD packs 9 of the bits as 1K x 9), stock's square engine, pulse by comparison, the factor `5B` (one multiplier), the PWMs of `54` and `56`; the DAC at mid-scale whenever it doesn't play, clock or not |
| `vendor/pll_125.v`, `vendor/fpga_reboot.v` | The PLL, and the multi-boot cell (`rebootn` high from configuration on) |

Registers and the bus timing it needs: [gateware-registers.md](gateware-registers.md). Tests and builds:
[development.md](development.md#gateware).

| 2026-12-19 | LUTs (of 19,600) | Registers | Block RAM | Clock |
|---|---|---|---|---|
| TD 2026.2 SP1, routed at place seed 0, the median of build IDs 0000000, 1111111 and 2222222 | 11454 (58.4 %) | 10283 (52.5 %) | 61 of 64 ERAM9K, 16 of 16 ERAM32K; 15 multipliers | 127.5 MHz; 0.16 ns to spare at 125 MHz after 0.3 ns for jitter (0.12-0.23) |
| Yosys | 29028 (148.1 %) | 11514 (58.7 %) | 16 ERAM32K, 62 ERAM9K | no timing |

The trigger delay, the finer trace step and the counters' own levels (2026-12-18) added 238 LUTs and 252 registers in
TD. On the way the worst path moved by more than 1 ns from run to run, to 106.7 MHz at worst, as placement changed:
the panel's pins, the trigger's AC mean, the measurements' 10 % level, the trace engine's next point and the capture's
state. Each of those is now shorter (`panel.v`'s registered `tick`, `trigger.v`'s `d` kept shifted, `meas_chan.v`'s
`dqa`/`dqb`, `trace_cols.v`'s `kn_to`/`ke_to`, `acquire.v`'s `remain` holding POST from the start), with the benches'
results unchanged. Roll's view across the ring's end (later that day: a flag from `acquire.v`, START's point taken
modulo the ring in `trace_cols.v`) added 30 LUTs, and the meter's lines (`meter_out.v`, T13 and T14 in `fh_top`)
about 25.

The two reference slots (later that day) added 101 LUTs, 94 registers and 2 ERAM9K in TD. The worst path stayed in
the trigger (`trg_i`'s holdoff count to `pm1`), 0.29 ns to spare before and 0.20 after as placement moved; the slots'
logic is not among the ten worst. The tightest hold path is now the bus's write data into slot 1's memory, met by
0.024 ns: TD routes hold, but watch it if a later build reports a violation there.

The trigger's sequencer (later that day) decodes a clock ahead what depends only on the crossings, for both samples
and each value of the state bits they meet, and resolves holdoff last; the AC step's shift and FRAC's division each
lost a comparison. Its outputs are the same on every clock (a formal check of the sequencer against the old one, and
54 M clocks of both side by side). At place seeds 0-2 its worst path has 0.62, 0.55 and 0.38 ns to spare, against
0.44, 0.53 and 0.17 before (the same build ID); 80 registers more, 4 LUTs fewer. Built as committed (942a97a9, the
table): 0.64, 0.52 and 0.17, the last T2 reached through pulse width's candidate into holdoff. The image's worst path
is elsewhere now and moves with the seed and even the build ID: the frame store's read address, the trace columns'
multiplier inputs and points-left count, the capture's state. One build's summary is one sample
([learnings](learnings.md)).

The trace columns' worst paths (2026-12-19) ran into the multipliers' input registers, which TD packs into the DSP
column, so the logic before them ended at a fixed place: the span's three-way choice there read -1.44 ns in one build.
Now Q copies the span into the multipliers' registers, and E's heights go straight to the pen's rows (`up`, `down` take
position and height: one stage less); I applies the missing value's MAX16 or MIN16 and joins the points inside with
the last edge's value, so D compares two values; the engine's `need` is decided a clock ahead, from `k1` and `en`
(k + 1, e + stp) kept beside k and e; `frame_port.v` keeps addr + 1 for the store's 38 address inputs. Outputs are the
same on every clock: 150 M clocks of the old and the new `trace_cols` side by side, 4 M of `frame_port`, and a SAT
proof of the rows for every position and height. Built at seed 0 with build IDs 0000000, 1111111 and 2222222, the
worst path had +0.32, +0.33 and +0.15 ns at high effort (-1.44, +0.31 and -0.32 before) and +0.19, +0.27 and +0.33 at
TD's default (+0.19, +0.18 and +0.15 before); 70 LUTs and 37 registers more. `gw_build.py` places with seed 0 and
tries seeds 1-3 only while timing fails ([development.md](development.md#gateware)). A later round (2026-12-25) gave
the last edge's value a stage of its own, W: [gateware-i2c.md](gateware-i2c.md#the-timing-remedy).

The panel, setup port and meter lines of stock's V8 image (2026-12-19, the table) cost 11 LUTs and 25 registers; the
three build IDs had 0.16, 0.12 and 0.23 ns to spare. Before the setup port's two compares were registered, they had
0.17, 0.26 and 0.30, but a fourth build ID missed at seed 0 (-1.38 ns) and 1 (-0.25): nets up to 86 % of the delay,
most of them in the screen read-back's graticule (`shot`'s `trace_pixel`), two in the setup port. Seed 2 met it.

Yosys picks its own block type for the frame store, so only TD's block figure counts. TD chose the pads itself, so the
timing will move with the real pin map.

TD runs at its own place and route defaults (effort medium and normal). From 2026-12-18 `build.tcl` set them high
(`set_param place effort high`, `place opt_timing high`, `route effort high`) because the routed speed
spread 120-131 MHz from run to run as placement moved; with the reference slots merged, the trigger's step chain gave
120.2 MHz at the defaults and 124.5 MHz with these. Measured again on 2026-12-19 over nine builds at seed 0 (the
design before the trace columns' retiming, one step of it and the result, each with build IDs 0000000, 1111111 and
2222222): high effort missed 125 MHz in three (-1.44 ns at worst, median +0.15) and TD's default in none (+0.11 at
worst, median +0.19), and place and route took about as long (60-120 s). So `build.tcl` went back to the defaults
on 2026-12-19, and the seed sweep catches a miss either way.

Synthesis does optimise for area since 2026-12-20 (`set_param gate opt_area high`): with segments, averaging and trigger out
the default needs 10,002-10,044 slices of 9,800 at seeds 0 to 2, at 67 % of the LUTs, as registers of different enables and
resets share no slice. Nor does one whose input is another register or a memory bring a LUT to fill its own, so wide
holding registers went into LUT memory or the block memory's output register the same day: 3,858-3,886 of 4,900 slices of
each kind (79 %) against 4,383-4,414, with the same values at the same indexes.

What differs from the first thoughts, and why:

- **The display keeps stock's indexes** (`01`, `02`, `49`, `C0`-`CC`) instead of `C0`-`DF`: Owon's bootloader and our
  resident loader use them whatever gateware runs.
- **One clock so far.** The frame is read at 125 MHz with a pace set by the panel driver, whose pixel clock is a register:
  6.58 MHz against stock's 6.49 (*likely*), 66.5 frames a second. A panel that needs its own clock would need the frame
  store's read side to cross into it.
- **The PLL's feedback stays inside it.** Through a clock output, TD warned of an unpredictable delay, and the clock's
  phase against the oscillator doesn't matter here.
- **One capture per start, or one after another** ([below](#captures-that-follow-by-themselves)). Segments and averaging
  are not built ([proposed](#proposed-segments-averaging-trigger-out)), nor are the corrections of the ADC halves' offset and gain. Roll keeps the whole ring, with a count of
  words written, rather than a reading pointer.
- **Settings the capture can't do are refused**, with a status bit, rather than giving a record that looks right.
- **The sixteen memory blocks are written out one by one**, each with its own output register: left to TD as one memory, the
  choice among them sat in the read's own clock and missed 125 MHz by 0.8 ns. They are the vendor's cell since 2026-12-20,
  as TD never uses the cell's output register for an inferred memory: that had cost 512 registers, 126 slices of each kind.
- **No read depends on a word being written in its own clock.** What a block then gives isn't known: no document of ours says,
  and the cell models in TD are encrypted. The record gives such a read the new word from beside the block (`record_mem.v`):
  averaging's walk, roll and raw reads do meet it. The simulation model answers with a wrong word, and `record_watch.v` checks
  every word read in `tb_acq`, `tb_avgrun`, `tb_seg`, `tb_live` and `tb_flip`. The MCU's write to the frame waits while the panel reads (`frame_port.v`,
  `tb_frame`). Two stores can still collide and are left so: a reference slot written while shown (one pixel of one frame), and the
  generator's table rewritten while it plays (one 8 ns sample among mixed ones). The others can't: the trace store's and
  the points' writes and reads are in different banks or columns, persistence is written 4 clocks after its read of the column and
  never during a read-back, and the last capture's rows are written in the blanking, or while unused.
- **The frame is 38 memories of 512 words, each with one write and one read port**, shared by the panel (first) and the
  MCU. Left to TD as one 19,200-word memory, with one or two read ports, it took the room of 22 more ERAM9K: beside the
  record no 43rd would place (2026-12-18). Split, 58 of 64 placed in a test copy.
- **The ADC's clocks** come from a PLL output of their own, moved in steps of 125 ps against ours (ADC_PHASE), and each half's
  data is taken on our rising or falling edge: stock steps its phase per unit too (`D0`). Which setting is clear of the data's
  change is for the board to show (stage 4).
- **An older draft** of the other triggers, segments, trace drawing, generator, counters and a panel driver is at
  tag `archive-gateware-draft`: neither checked nor simulated, with other register indexes. A source of ideas, not to be merged.
- **No bitstream that must not be loaded.** TD places and times every top, but writes a bitstream only for one that drives no
  more than its bench stage allows ([constraints/README.md](../gateware/constraints/README.md)); `fh_top` drives everything.
- **Constraints TD ignores fail the build.** A false path from NE and NOE once cancelled the 15 ns limit to the data pads
  while the timing summary still said met (review, 2026-12-17), so `tools/gw_build.py` reads TD's constraint check too,
  and checks that the bus registers sit in the pads and the reload signal reaches the configuration logic.
- **Settled after the first review** (owner, 2026-12-17), in [gateware-registers.md](gateware-registers.md#rules-for-new-registers):
  three clocks of read latency, the hardware lock, the frame read back by the MCU, and the rules for new registers.
- **One frame buffer**, so a frame can tear while the MCU writes it. A second would need 38 more ERAM9K blocks; 3 are
  left.
- **References as column spans the MCU computes**, not samples the gateware scales: the firmware already draws R1-R4
  from 600 stored points (a reference keeps the screen readout of its save, not the record), so the gateware only needs
  what to paint. A slot is one ERAM9K of 300 {top, bottom} rows with no second bank (written only when a reference, its
  scale or the slots shown change), read at the column store's address in the same clock, and one more comparison and
  colour in `trace_pixel.v`: 101 LUTs. Drawn by the MCU alone (as under stock, where it works today) would have cost
  nothing in the FPGA, but puts the lines in the MCU's frame, which under ours carries only the UI, and reads every shown
  reference from the data flash at each redraw; the owner chose two in the gateware (2026-12-18). A third and fourth
  stay the MCU's.

## Captures that follow by themselves

Designed, built and simulated 2026-12-19 (owner: first of the new features); on an HDS242S on 2026-12-20: 7,576 captures a second at 5 us/div, 1,904 at 20, 544 at 100. Running, the
gateware starts each capture after the last and draws all of a frame's captures as one minimum and maximum a column, so
a glitch in one capture of a hundred shows. Before, the MCU started each one and a frame showed one record: 66 a second
at most.

**Why it fits.** A trace pass takes a clock a point in view, a capture of half the ring at least 16,384 clocks. The view that needs most
of it, 5 us/div on one channel, has 15,000 points: 120 us of the capture's 131. With the [curve](#the-sinxx-curve) a pass takes 115 us, 124 at most, whatever the view. So each record can be drawn while the next is
taken, and no capture is lost to drawing. The merge needs the hidden bank read back as it is written, and that bank's read port was idle:
each bank is an ERAM9K of its own, and the panel reads only the one shown. So no block RAM is added (3 of 64 were left).

| Part | Does |
|---|---|
| `acquire.v` | ACQ_MODE bit 7 (REPEAT): a complete record starts the next capture with the settings taken at the start, until a stop or a start. The trigger isn't cleared in between, so holdoff, the AC mean and the Nth edge run on across captures |
| `trig_place.v` | The trigger's place in the record just completed, (256 SUB + 256 in lane B - FRAC) / clocks a point, by a serial division of 10 steps at every DIV; ACQ_PLACE holds it with the real-trigger bit, ACQ_RECORDS counts the records |
| `trace_cols.v` | Adds that place to START, so every record is drawn with its own trigger on the same x without the MCU |
| `traces.v` | TRACE_CTRL bit 7 (LIVE): a pass for every record that completes, not every frame; at a frame's start the banks swap if a pass is in, after one more of the newest record (one then running is waited for: the rows start 0.91 ms after the frame) |
| `trace_layer.v` | The merge: a column's old rows read back from the hidden bank, the higher top and lower bottom written; the first pass after a swap overwrites |

**The questions, and what was chosen:**

- **The ring's halves:** the rules stay. A capture writes the half not shown and waits if a pass still reads it; a pass takes the record shown.
- **Stop** leaves the last complete record, whole in its half, as before. Its trigger data come from ACQ_PLACE, latched as it completed, as SUB
  and FRAC are already the next capture's. The merged
  picture stays on the screen (owner, 2026-12-20): LIVE left on with no capture to come holds it by itself. It can't be zoomed or panned,
  so a move, another V/div or a channel switched draws the last record alone; a glitch of an earlier one is then gone.
- **Record reads:** every reader of a whole record pauses the scope first (`deep_hold`, the lease), which is a Stop. Nothing new is needed to
  hold a record. The one direct reader while running, the screen readout of a high-resolution record, stops and restarts the captures around its read.
- **The view changing mid-frame:** a write to TRACE_CTRL drops what was merged; the pass then running finishes uncounted, and the next
  record starts the picture again. The old picture stays until then. A trigger change or a new setup writes it too, so no frame mixes two setups.
- **Measurements:** maximum, minimum and Vpp are over every capture in the picture, so they agree with the screen (owner, 2026-12-20): as a pass
  ends its extremes join those of the picture's before (`meas_chan.v` FMAX, FMIN; no block RAM). The others and the 600 points come from the
  last capture alone. Edges, widths, the mean and the RMS have no meaning on an envelope, and the points serve references and hosts, where
  an envelope would look like noise on the signal. All change with the picture once a frame.
- **Auto's time-out** starts again at each capture's arming, so without a trigger Auto shows ten records a second, as now. **Normal** waits armed,
  the last picture staying. **Single** and **roll** don't repeat. **Peak and high resolution** merge as samples do: the merge works on rows, after the gain.
- **Slow timebases:** a capture longer than 33 ms (past 2 ms/div) is started by the MCU as before. So DIV is at most 255 here and the division short.
  Until 2026-12-20 the limit was 15 ms, a frame: a longer one is drawn alone or not at all in a frame, which then keeps the picture, but the MCU's start
  waits for the record's pass, so more come by themselves: half again as many at 1 ms/div, a quarter at 2 (model).
- **Other images and stock:** FEATURES bit 2 says the gateware can do this. Without it the firmware drives captures as before; older firmware never sets
  the two bits, and the new image then acts as the old.
- **Ceiling:** 125 MHz / 16,384 words = 7,629 captures a second to 5 us/div, less the wait for each trigger; a capture's own time at slower ones. No shorter records are used.

- **What the screen shows of a record:** with the whole memory 60 of its 131 us at 5 us/div, so a single glitch is on
  the screen 45 % of the time at best. The rest of the record is captured but not drawn.

- **A swap stays in the blanking:** the panel's held copy of the hidden bank is read at the column being written, not the panel's, so for the
  column after a swap it shows another column's rows. LIVE's swap comes after the pass then running and the frame's last one, 0.27 ms each at
  most (half the ring with one channel, 32,768 points, one a clock), against 0.91 ms to the first row; a redraw that a new record ends adds
  up to one more, and a Stop with a record waiting another ([plan](gateware-plan.md), Open). Whatever makes it later must read the panel's column first.

**Cost**, TD builds of `fh_bench_top` at place seed 0 with three build IDs each, before and after: 11,507-11,545 LUTs to
11,864-11,870 (58.9 to 60.6 % of 19,600), 61 of 64 ERAM9K and 15 multipliers both. Worst setup slack 0.224, 0.135, 0.252
ns before and 0.162, 0.323, 0.132 after. With the count of a high-resolution sum carried to the measurements (2026-12-20):
11,917-11,951 LUTs, the same block RAM; of three build IDs at seeds 0 to 2 seven of nine meet timing (0.093 to 0.321 ns) and two
miss by 1.7 and 2.0 ns, in the read-back's graticule and the panel port's reset count; the base missed once by 1.5. With
those two shortened both builds meet (0.118 and 0.137 ns). Of two more builds one missed by 0.84 in the meter's 11-bit
count, by its placement alone: `gw_build.py` then takes another seed, and keeps a missed one's report as
`route-seed<n>.timing`. Rates in the model:
[gateware-firmware.md](gateware-firmware.md#captures-that-follow-by-themselves).

Left out, as the smallest design doesn't need them: intensity grading, a count of captures in each frame.

### The last capture bright, the others dim

Built and simulated 2026-12-20 (owner: a glitch should show "at less intensity", with persistence off or on); not yet run on a scope. The column
store keeps the joined rows, now drawn dim; the last capture's own rows are bright over them.

- **One bank is enough for those rows,** as they are written in the blanking: at a frame's start one more pass draws the newest record again, joined as
  any other and alone into the new store, and the banks swap at its end. A record waiting is drawn as that pass instead, and one that completes during
  the redraw ends it and is drawn as the last, so no capture waits for it. Worst case 0.27 ms for the pass under way, 0.27 for a redraw ended late and
  0.27 for the record's, of 0.91.
- **Where they are:** CH1's in the last free ERAM9K; CH2's in the words of `points.v` past column 299, written to the bank shown and read from the one not
  shown, whose ports have no other work. Persistence's and the slots' blocks have room, but their read port is the panel's and would need a second turn.
- **Never half a picture:** from that pass's start to the swap the joined rows are bright, so a pass that doesn't end (a view changed, a record gone, a read-back)
  leaves the old picture as it was.
- **What it looks like:** a noisy signal's trace is the width of one capture, with a dim fringe. A glitch in the last capture itself is bright for that
  frame. A signal that alternates between two shapes flickers between them, both dim underneath.
- **After a Stop** both levels stay; a zoom or a move draws the last capture alone.

## Persistence

Built and simulated 2026-12-20 (owner: after the faster capture); run on an HDS242S the same day, its brightness as the owner wants it. The highest and the lowest row
each column has reached since it was switched on or cleared, drawn dim under the live traces, so a rare excursion stays
readable however long ago it was ([registers](gateware-registers.md#persistence)).

- **What it holds:** 300 columns of two channels, 16 bits each: 9,600 bits, 384 more than an ERAM9K, so two blocks (one
  a channel, as the reference slots). 63 of 64 are then used. A count for each pixel, for fading or grading, would need
  about 30.
- **How it joins:** the panel's own read of a column at row 0 gives the rows shown; they are compared with the kept
  ones and written back before the next column, 19 clocks on. Nothing else reads or writes those blocks, so no port is
  shared with the pass or with LIVE's merge, and what is kept is exactly what the panel has shown.
- **Drawn at half brightness** with no palette entry: there are none to spare, and a colour of its own per channel
  would be a second pair. Below the graticule's dots, which stay readable inside a wide band.
- **Cleared by the MCU, not the gateware:** which changes move the trace is the firmware's knowledge (a new trigger level
  does, a menu doesn't). The clear waits for a picture of the new view, so the old view's rows never join the new one's.
- **Only a band:** what lies between the two rows is filled whether or not a trace went there. A dropout inside the
  signal's range doesn't show; the live trace over it does, for its frame.

**Cost**, TD builds of `fh_bench_top` with build ID 2222222 at place seed 0: 12,294 LUTs (62.7 %), 63 of 64 ERAM9K and 0.156 ns
of setup slack, against 12,035 (61.4 %), 61 and 0.108 without it: 259 LUTs, 161 registers and 2 ERAM9K.
A second build ID missed by 0.819 ns at seed 0, in the second channel's fall-time count (`meas_chan.v`, 73 % of the path
routing), and met by 0.178 at seed 1.

## The sin(x)/x curve

Built and simulated 2026-12-21 (owner: a new image for it, tested on the HDS242S before anyone else gets it); not yet run on a scope.
Zoomed in past a point a column the traces were straight lines from sample to sample; with TRACE_INTERP they follow the band-limited
curve through the same samples ([registers](gateware-registers.md#the-sinxx-curve)). A 50 MHz sine of 100 counts, sampled at 250 MS/s, is off by 19
counts at worst with lines and 1.7 with the curve (computed); at 125 MS/s, two channels, by 69 and 2.8.

- **Where it sits:** between the drawer's word queue and its column engine. It hands the engine 1,201 values, four a column, as if they were the
  record's points at a step of exactly 4. So the rows, LIVE's joining, both levels of brightness, persistence, the 600 points and the measurements
  come from the curve with nothing changed behind it, and the engine's paths gain no logic but two choices at the head point's register.
- **The filter:** 16 taps, a Kaiser window with beta 5, 64 phases, 9 fraction bits. Phase 0 is the sample itself, so the curve passes through every one;
  each phase adds up to 512, so a flat record stays flat to the bit. Phases 33-63 are 31-1 turned round, which leaves 512 constants of ten bits. They
  are in LUTs: no ERAM9K is free.
- **Two multipliers a channel**, eight clocks of two products a value, twelve with its preparation. The last 16 points are held twice in LUT memory, for
  two reads a clock.
- **The time that matters is a capture's:** in LIVE every record gets its pass, and one of half the ring takes 16,384 clocks. A pass takes 14,400
  clocks and three more a point it fetches: 15,426 at most in the benches, at a point a column with the port taken three clocks in four.
  `curve_watch.v` fails a bench at 16,384, and if a value came before the engine took the last. **A capture shorter than that waits for the pass,** so with a
  short record length set the captures a second are the passes', 8,600 at most, where lines let more through.
- **Lines all the same** for peak records, a ring written through and more than a point a column. The firmware keeps it off for decimated records too
  (DIV above 1), whose samples don't hold a band-limited signal: a step then rings by about 13 %.
- **The trigger's place stays the straight line's crossing** (ACQ_FRAC), so records shift a little against the curve. The joined trace is as thin as with
  lines at 10 MHz and thinner from 20 up (computed; one case of six, 40 MHz on two channels with the level off centre, was not). A crossing
  found on the curve could follow.

**Timing.** The multipliers' coefficients missed 125 MHz by 0.16 ns at one of three seeds when their lookup ended in the DSP's own input register, so it ends in
a plain one, with a copy behind it for the DSP, as the span's `q_*` before. Registered bare, with the taps' order and phase 0 chosen a stage later, TD
took the lookup for a ROM and put it into two ERAM9K, which pushed a bank of the frame store into LUT memory: 4,703 slices and -2.0 ns. The engine
compared its place with the points' count less one and less two; it now keeps the last point's number (`nlast`), and no adder stands before the compare. With
TRACE_INTERP 0 the drawer's outputs are the old one's on every clock: 150 M clocks of both side by side, the lowest START, empty records and passes
cut short among them.

**Cost**, TD builds of `fh_bench_top`, each image proven as any other (no ball more is driven, `pins.adc` unchanged):

| | LUTs, of 19,600 | Slices, of 4,900 a kind | ERAM9K, ERAM32K | Multipliers, of 29 | Setup slack | Worst in the curve, in the engine |
|---|---|---|---|---|---|---|
| Released (0.21.0, 7c127ecd, seed 2) | 13,012 (66 %) | 3,886 (79 %) | 64, 16: all | 15 | 0.257 ns | |
| 32ac5cae, seed 0 | 14,028 (72 %) | 4,095 (84 %) | 64, 16 | 19 | 0.133 | 0.44, 0.43 |
| seed 1, released (0.22.0) | 14,092 (72 %) | 4,191 (86 %) | 64, 16 | 19 | 0.215 | 0.84, 0.33 |
| seed 2 | 14,042 (72 %) | 4,078 (83 %) | 64, 16 | 19 | 0.103 | 0.32, 0.24 |

The image's worst paths are now older ones: the bus's read address, the frame store's output, the trigger, the capture.

## Serial triggers: UART

Written and simulated 2026-12-23, `trig_uart.v` ([registers](gateware-registers.md#serial-triggers)); built by TD the same day, run on an HDS242S (image 0D95FD02).

- **The trigger's own logic is as it was.** The receiver has its own comparator, and its hit takes the generator's cycle's way into `trigger.v`: a rise from -64
  to 64, seen as an edge at level 64, so with no fraction. The trigger's paths are among the image's worst; they gain one choice in front of its first register. Holdoff,
  segments, averaging, repeated captures and trigger out work as with any edge.
- **What to offer** is the Keysight 4000X's list (its programmer's guide, 1136-1157; owner, 2026-12-23), on one line instead of its two: start, stop, data by =, not =, < or >, parity
  error, the Nth frame after a silence, and with them framing errors, which it hasn't. Left out: 9 data bits and MSB first, which our decoder hasn't either.
  *Assumed*, as its guide doesn't say: the Nth frame must also meet the type's condition.
- **It runs on between captures.** In traffic without a gap a receiver begun at each capture would start inside a frame and trigger on bytes nobody sent.
- **No new registers but one:** T1, T2, COUNT and COND mean something else in this kind, and TRG_SERIAL's bit 15 is kept for the next protocol, I2C.
- **Cost**, TD builds of `fh_bench_top` (0d95fd07, seeds 0 to 2): 14,490-14,530 LUTs (74 %), 4,213-4,256 slices of a kind (86-87 %), 0.132, 0.196 and 0.171 ns of setup
  slack; some 400 LUTs more than the sin(x)/x image, no block RAM, no multiplier. The worst paths are older ones: the record's readout, the trace columns, the capture's segments.

## Proposed: segments, averaging, trigger out

**A design of 2026-12-20.** All three are in the sources since that day (FEATURES bits 5, 7 and 8), simulated only.
Firmware for all three since the same day. In the owner's order, with their answers of the same day worked in. LUT and code sizes
are estimates, rates are computed; nothing has run on a scope. Reviewed the same day: eight findings, worked in.

| | LUTs | ERAM9K | Multipliers | Fast flash | Slow flash | RAM |
|---|---|---|---|---|---|---|
| Segments | 320-430 | 0 | 0 | 1.5 KB | 3 KB | 0.1 KB |
| Averaging | 290-380 | 0 | 0 | 0.5 KB | 1 KB | 0 |
| Trigger out on either output, generator as source | 90-130 | 0 | 0 | 0.3 KB | 2 KB | 0 |
| **There is** | 11,950 of 19,600 used (61 %), limit 90 % (75 % until 2026-12-20): 5,690 left, before persistence | 0 | 14 | about 18.8 KB | | 10.9 KB above the 4 KB stack |

Together about 65 % of the LUTs. Timing is the risk, not room: `acquire.v` and the record's port are near the worst paths.

**Built** (TD, `fh_bench_top` of cad7c813, with the two levels of brightness too): 13,111-13,122 LUTs (66.9 %), 12,035-12,048
registers, about 8,830 of 9,800 slices (90 %), 64 of 64 ERAM9K, 15 multipliers. Place seeds 0 to 2 all meet 125 MHz, with 0.109,
0.115 and 0.154 ns of setup slack. No ERAM9K is left: the last went to the two levels. **After the slices were freed** (the same
day, 02fa4db6): 12,945-12,961 LUTs (66 %), 9,950-9,990 registers, 3,858-3,886 of 4,900 slices of each kind (79 %), and 0.262,
0.182 and 0.213 ns at seeds 0 to 2. Seed 1's image was refused all the same: the chip map has two sources for a wire of the data
balls' enable, so `drivers.py` couldn't prove it (one is NOE, as in TD's netlist; the other a register).
With the guards for reads and writes of one word: 3,934 and 3,900 slices of each kind (80 %), 0.233 and 0.192 ns at seeds 0 and 1,
both images proven.

### Segments

Each trigger fills one part of the record memory, and the capture re-arms by itself, so short events far apart are all kept at
the full rate, the idle time between them not (Keysight 5991-1024EN: a time stamp each, stepping through them, decoding each).

**Two ways to fill** (owner: both). **Single** fills the N segments once and stops. **Run** goes on until Stop, which leaves the
newest N: a ring of N + 1 slots, one always the one under way, so a Stop loses only that. The spare costs one segment, not half
the memory. Single uses the same slots, so both give the same rate and length.

**How the memory splits.** A slot is itself a ring of 2^k words, so wrapping stays a mask, as the halves' does today. Slot s
starts at s x 2^k. Its table entry, 8 words, sits at the top of the memory, growing down: address {all ones, not s, word}, no
adder. N is 2 to 239 and gets the longest slot that fits; a segment spans at least 16 divisions, as any record:

| N, up to | Words a slot | Values, 1 ch | 2 ch, each | Hi-res, 1 / 2 ch | 200 ns/div, 1 / 2 ch | 1 us/div | 5 us/div | 20 us/div | 1 ms/div |
|---|---|---|---|---|---|---|---|---|---|
| 2 | 8192 | 16384 | 8192 | 8192 / 4096 | 250 / 125 MS/s | 250 / 125 | 125 / 62.5 | 41.7 / 25 | 1.02 / 0.51 |
| 6 | 4096 | 8192 | 4096 | 4096 / 2048 | 250 / 125 | 250 / 125 | 62.5 / 41.7 | 25 / 12.5 | 0.51 / 0.26 |
| 14 | 2048 | 4096 | 2048 | 2048 / 1024 | 250 / 125 | 250 / 125 | 41.7 / 25 | 12.5 / 6.25 | 0.26 / 0.13 |
| 30 | 1024 | 2048 | 1024 | 1024 / 512 | 250 / 125 | 125 / 62.5 | 25 / 12.5 | 6.25 / 3.12 | 0.13 / 0.06 |
| 62 | 512 | 1024 | 512 | 512 / 256 | 250 / 125 | 62.5 / 31.2 | 12.5 / 6.25 | 3.12 / 1.56 | 0.06 / 0.03 |
| 123 | 256 | 512 | 256 | 256 / 128 | 125 / 62.5 | 31.2 / 15.6 | 6.25 / 3.12 | 1.56 / 0.8 | 0.03 / 0.02 |
| 239 | 128 | 256 | 128 | 128 / 64 | 62.5 / 31.2 | 15.6 / 7.8 | 3.12 / 1.56 | 0.8 / 0.4 | 0.016 / 0.008 |

Rates are in sample mode; peak has half as many pairs as sample has values. The menu's N are 2, 5, 10, 25, 50, 100 and 200: at
each the spare slot costs no length.

**The table entry**, written by the gateware through the capture's own write port in the clocks after the segment's last word,
while the next capture prepares and writes nothing. So no block RAM:

| Word | Holds |
|---|---|
| 0 | Where the oldest word sits in the slot |
| 1-3 | The time stamp, low word first: clocks of 8 ns from the run's start to the trigger's sample, 48 bits (26 days) |
| 4, 5 | SUB, as ACQ_SUB; bit 15 of word 5: by a real trigger |
| 6 | As ACQ_FRAC: lane and fraction |
| 7 | 0 |

A trigger's time is stamp x 8 ns, plus 4 ns in lane B, less the fraction: finer than 1 ns for a clean edge. Long intervals are as
good as the 10 MHz oscillator. The stamp is latched a fixed number of clocks after the sample, which cancels in every
difference. The clock's time at the run's start is kept by the firmware, so the list can show the time of day.

**Order and times after the ring wraps.** SEG_DONE gives the newest complete slot w and how many are held, h (at most N). Segment
1 is the oldest, in slot (w + 1 - h + N + 1) mod (N + 1), each next one a slot on. The stamp counts from the run's start and
never starts again, so times stay right across the wrap; they are shown from the oldest segment held. How many triggers the run had in all
is SEG_COUNT, so the screen can say `62 of 4120`.

**Dead time:** 12 clocks, about 0.1 us, from a segment's last word to the next one filling (REPEAT's path as it is), then its
pre-trigger words, in which triggers are lost: half a segment with the trigger in the middle, none with it at the left edge.
Holdoff, the AC mean and the Nth edge run on across segments, as in REPEAT.

**Kept from being written over:**

| Who reads | While it runs | Cost |
|---|---|---|
| A trace pass | It takes the newest complete segment, and the capture waits before that slot while the pass runs: today's rule for the halves (`clash`), comparing slots | N = 2 only: at worst 66 us a frame, 0.4 % of the time, at the highest trigger rate. From N = 6 down the table a pass (a clock a point) always ends before the ring is round, N - 1 captures being longer; so are the menu's 5 to 200. A pass with the curve is longer (some 15,400 clocks at most): from N = 5 up it still ends in time in slots written full, else the capture waits for it |
| The MCU (decoding, `WAV:*`, saves) | Nothing waits. It reads SEG_DONE, which holds SEG_COUNT, then raw (RD_POS bit 15), then SEG_DONE and SEG_COUNT again: the newest segment is whole if at most N - 1 more completed since, one of age a if at most N - 1 - a. Else it reads the newer one; after three tries, no data | No lost trigger. A read takes 0.15 us a word: 1.3 ms at N = 2, 40 us at 100. With triggers as fast as they can come the ring is round in 0.13-0.27 ms, so up to N = 10 reads fail then; with a segment a millisecond or slower only N = 2's can |
| The live picture | LIVE as today, but a capture never waits for its turn: if they come faster than passes, the newest is drawn and the rest are only in memory | Segments not drawn are still held, if among the newest N |

SEG_COUNT is not ACQ_RECORDS: that one rises with the trigger's place, 16 clocks after the last word, when the next capture has been writing for
4, and has 16 bits, 5 s of the fastest triggers. SEG_COUNT, held and newest change together, after the entry's last word and before the next
capture's first (9 and 12 clocks), so no read falls between them.

**The firmware's halt goes** (`scope_hw_fh.c` `fh_screen`): after three overtaken reads it stops the captures, reads and starts again, which would empty
the ring. With segments it reads raw as above instead.

So a reader no longer pauses the scope: a pause is a Stop, and starting again would empty the ring. After a Stop nothing moves.

**What is shown:** while it runs the newest complete segment, with a frame's segments joined by LIVE, at every DIV. For that `trig_place.v`
divides at full width: up to now it took 9 bits, so past DIV 255 a place was wrong, the firmware's START from one entry would be applied to
whichever segment is newest, and without LIVE each new record clears TRACE_CTRL bit 6. Stopped, the one SEG_SHOW names. `Show: All` draws all of
them joined, one SEG_SHOW and one pass each, at most 0.1 s for 239: that is several frames, and each frame's swap would start the picture
again, so TRACE_CTRL's new bit 8 holds the swap until the last one is in.

| Index | Name | Meaning |
|---|---|---|
| `11` | ACQ_MODE | New bit 8: segments. Bit 7 isn't used with it (DIV may be any) |
| `23` | SEG_SETUP | Bits 7:0 N, bits 10:8 k - 7, bit 11: 0 stop by itself after N, 1 a ring until a stop |
| `24` | SEG_DONE | Bits 7:0: segments held, entries included, staying at N. Bits 15:8: the newest one's slot. One read gives both. A stop lets the entry being written finish |
| `25`, `26` | SEG_FIRST, SEG_PLACE | Entry word 0, and the trigger's place as ACQ_PLACE's bits 10:0, for the next SEG_SHOW |
| `27` | SEG_SHOW | The slot shown, measured and read by RD_POS from now on; taken only with no run going. With LIVE its pass joins the picture |
| `D0` | TRACE_CTRL | New bit 8, with LIVE: passes go on joining and no frame swaps them in. The write that clears it only ends the hold: unlike any other it doesn't start the picture again |
| `2A`, `2B` | SEG_COUNT | Segments completed since the start, 32 bits, as they were when SEG_DONE was last read: one SEG_DONE read gives all three for the same moment |
| `70` | RD_POS | New bit 15: an address of the whole memory, for the table and any slot without showing it |

Refused, with ACQ_STATUS bit 5: roll, REPEAT or averaging with it, N past its k's limit, PRE + POST past 2^k.

**Inside:** the pair (split, bank) that `acquire.v`, `record_port.v`, `trace_cols.v` and `traces.v` hand around becomes (mask,
base): a half is then one case of it. `record_port.v`'s mux keeps its inputs per bit. For timing the write address is a plain
register: mask, base and the entry's address go in where it is formed, not behind it; the stamp and the trigger's pulse use a registered
copy of `accept`, one clock later for every trigger.

**With the rest of the scope:**

| | Behaviour |
|---|---|
| Run, Single | As above. A new start, or a setting that restarts the capture, empties the memory |
| Sweep | Only real triggers (as Normal), or Auto would push the real ones out. Force takes one |
| Stop | At once: the one under way is dropped, the rest stay; with none complete, no record and a message |
| Roll | Not used: slow timebases take triggered segments, as the trigger kinds other than Edge do |
| Peak, high resolution | Work, with the lengths above |
| Repeat captures | Replaced while segments are on |
| Persistence | `Show: All` is its picture, filled from the segments |
| Measurements, cursors, references, zoom, pan | Of the segment shown |
| Auto Setup, self calibration | Turn segments off, and give them back |
| Power-off | N is kept (a spare byte of Acquire's block), the mode is not: a scope that starts waiting for triggers looks dead |

**On screen:** Acquire > Segments (Off and the seven N) and Show (One, All). Stopped, Up and Down in Trigger mode step the
segment (Position mode moves a stopped trace since 2026-12-20). The top line gives number, time from the first held and from the one before.

**Built** (firmware, 2026-12-20): all of this but the decode list over all segments, the number and time in the scope's own CSV, `XLISt?` and
`ALL`: `hds.py segments` steps `INDex` instead.

**Decoding each:** the shown segment is decoded as a record of its own, at each step; running, the newest. A list over all segments comes
second, stopped only: the decoder walks them between main-loop passes (read raw, the picture stays), and each item's segment
number goes into two padding bytes `struct dec_item` has, so no RAM. The list still holds 200 items. A frame cut by a segment's end is marked, as today.

**Saving:** CSV of the shown segment with its number and time in the header. All of them go to a PC: `hds.py segments` writes
one CSV each and the list of times. The scope's slots hold 8000 lines, too few for all.

**SCPI:** OpenOSC has none (checked at 4d951504), so Keysight's (InfiniiVision 4000 X-Series Programmer's Guide, its page in brackets):

| Command | Here |
|---|---|
| `:ACQuire:MODE RTIMe\|SEGMented`, `?` (319) | On and off; reply `RTIM`, `SEGM`. `ETIMe` `-241` |
| `:ACQuire:SEGMented:COUNt <n>`, `?` (324) | N, one of the menu's seven (theirs 2 to 1000 with 4M), else `-222` |
| `:ACQuire:SEGMented:INDex <n>`, `?` (325) | Shows segment n, from 1, the oldest held; stopped only. Ends what ANALyze shows |
| `:ACQuire:SEGMented:ANALyze` (323) | All held segments joined on the screen: our `Show: All`. Stopped and with segments, as theirs, else `-221`; theirs also makes statistics, which we don't have |
| `:WAVeform:SEGMented:COUNt?` (1464) | Segments held, while running too |
| `:WAVeform:SEGMented:TTAG?` (1465) | The shown one's time in seconds, from the oldest held |
| `:WAVeform:SEGMented:XLISt? RELXorigin\|ABSXorigin\|TTAG` (1466) | All of them at once, comma-separated in a block: each record's start from its trigger, the time, or their sum |
| `:WAVeform:SEGMented:ALL ON\|OFF`, `?` (1463) | On, `WAV:DATA?` gives all segments one after the other, oldest first, at most 65536 values: the long record's streaming, each slot from its own oldest word. Stopped only; `hds.py segments` uses it |

`WAV:*`, `MEAS:*` and `DEC:*` answer for the shown one, running the newest, and `SYST:CAP?` gets `SEGM` in `DATA=`.

### Averaging

Over N captures of a repeating signal, to take noise down by the root of N. It does nothing for a single event.

| | In the FPGA (recommended) | In the MCU |
|---|---|---|
| Record | 8000 values a channel, 16 bits, in the format high resolution has | 600 screen points: 16 to 32 KB for a record, 10.9 KB of RAM free |
| Memory | Sums in the record's lower half, the capture in its upper | 2.4 KB |
| Captures a second, 1 us/div, one / two channels | 7,700 / 3,900 (5 us/div: 4,400 / 3,100) | some 800 of 8000 values, one channel, with the whole CPU (reading 0.6 ms, adding 0.5 ms), 100 beside the UI |
| N = 32 settled after | 4 / 8 ms | 0.3 s |
| Zoom, pan, measurements, decoding, host reads | As for high resolution, the firmware's code as it is | None: it can't write the record, so its trace takes a reference slot |
| Cost | 290-380 LUTs | None in the FPGA, 2 KB of fast flash |

**How:** capture, then add, then capture again; no two writers at once. After each capture a new block, `average.v`, walks the
values at 1.5 clocks each (96 us for one channel, 192 for two) as the record port's third user, after readout and drawing:

- **avg += (256 x value - avg + half) >> g**, a running average, as a signal that changes should be followed. g goes 0, 1, 2 ... to
  log2 N as the captures double, so the first picture is the first capture and it settles from there. The word is 8 bits of count and 8 of fraction.
- **N is 2, 4, 8, 16 or 32** (owner, 2026-12-20: a plain choice, as on a Keysight 4000X). To 32, plain rounding is enough: it can stand still at most
  1/16 of a count off, 0.06 at worst in a model and 0.02 with 0.3 count of noise or more. At 64 that is 0.12, at 256 half a count, which would need
  random rounding. So the limit saves that and a stage of the shift, some 35 LUTs, and the register stops at 5: leaving room for 256 is not worth it.
- **What N means:** 32x takes noise down 5.4 times in Single (a plain mean: 5.7; 16x 3.8, 8x 2.8); running 7.9 times, as older captures still count.
- **Single takes N captures**, then stops (AVG_COUNT reaching N), its record the average. Auto's own triggers don't count there. A Stop before that keeps what
  is in so far. **Run** averages on until Stop.
- **Trigger jitter:** a capture starts up to a sample off its trigger. ACQ_PLACE says how far; the walk starts at the nearest
  value, so half a sample at most is left. Averaged, that is a filter: -0.14 dB at 25 MHz with 4 ns samples, -0.58 dB with 8
  (two channels). Interpolating between values would cost a multiplier and twice the loss. The capture takes 8 values more than the record.
- **Without a real trigger** (Auto) a capture replaces the average, so the screen stays alive. With one, averaging starts again.
- **Any new start begins again**, so no average mixes two setups. Stop ends after the walk under way; what is shown is whole.
- **Drawn once a frame**, LIVE off: a pass for every average would hold up the next one, 6,250 and 3,125 a second instead of 7,700 and 3,900, for a
  picture nobody sees. A pass may see some values before and some after one step of the average: they differ by 1/N of a capture's noise.
- **Only a start's first average counts as a new record** (`rec_new`, ACQ_RECORDS), as the later ones change the same one: else TRACE_CTRL bit 6 would
  clear and the firmware's `overtaken()` be true every 130 us, and its halt, which starts again, would lose the average. AVG_COUNT tells the progress.

It is a fourth Acquire > Mode (Sample, Peak, Hi-res, Average), so never beside peak, high resolution, segments or roll. It doesn't
remove what repeats with the signal: the halves' mismatch when interleaved, the ADC's own curve.

| Index | Name | Meaning |
|---|---|---|
| `11` | ACQ_MODE | New bit 9: averaging |
| `28` | AVG_SHIFT | Bits 2:0 log2 N, 1 to 5, others refused. Bit 8: stop after N, for Single |
| `29` | AVG_COUNT | Captures in the average since the start, holding at `FFFF` |

Menu: Acquire > Averages, 2x to 32x, shown with the mode. SCPI, Keysight's (330, 316): `:ACQuire:TYPE AVERage` (reply `AVER`) and `:ACQuire:COUNt
<n>`, default 8. Theirs takes any integer from 2 to 65536; ours 2, 4, 8, 16 or 32, and any other is `-222`, not rounded, so a host never averages
another number than it asked for. Averaging with segments is `-221` whichever comes second; theirs has no such pair either (330). Single taking N
captures is ours on purpose: theirs takes one capture unaveraged, and only `:DIGitize` completes the count (1646, 1652). Bytes from `WAV:DATA?` stay
whole counts until high resolution's extra bits get a word format (later, owner 2026-12-20); trace, mean and RMS have them at once.

### Trigger out, and the generator as a trigger source

**The user picks the output** (owner: both), one at a time: Trigger > Trig out `Off, Comp, Gen Out`.

| | The compensation terminal (E4) | Gen Out |
|---|---|---|
| Level (a 4000X: 0 to 5 V open, 0 to 2.5 V into 50 ohm, 347) | 3.3 V; the board inverts E4 and the terminal rises late and slowly (below) | 0 to 3.3 V open, half into 50 ohm; 1.8, 2.5 or 3.3 V. 5 V, as theirs, only once measured: it is likely out of reach, as D5 low gave about +3.5 V |
| Signal | A pulse a trigger, or the generator's cycle | A pulse a trigger |
| Gives up | Its 1 kHz | The generator's signal |
| Starts | As soon as chosen: the terminal is always driven | Only with the output key, below |

- **The pulse:** one for each real or forced trigger the capture takes, segments and repeated captures included, not for Auto's own.
  TRIG_OUT_WIDTH x 8 ns, up to 0.5 ms, 5 us by default (the terminal swallows a high pulse under about 2 us); a trigger within a pulse doesn't lengthen it. It can be inverted.
- **Delay:** 13 of our clocks and the ADC's own *likely* 4 or 5, about 140 ns after the crossing (Gen Out some 5 clocks more, through the
  generator's own path), with one clock (8 ns) of jitter. Fixed, but long for lining up another instrument: use its own channel for that.
- **The generator's cycle** on the terminal is high while the waveform is above its middle, the offset, as a 4000X's sync rises there (347): the top bit of the
  sample before amplitude and offset, so it costs nothing, and low while the generator is off. The phase's start would be wrong for our sine, whose table begins
  downwards. A library or host waveform may cross its middle several times, so for Arb it is the phase's top bit inverted, one
  rise a cycle, at its start.
- **The terminal is E4 inverted** (bench, 2026-12-20, HDS242S, 1X probe): with E4 low it idles at 3.3 V, with E4 high at 0 V, so trigger out drives
  E4 the other way round (`board_out.v`; the 1 kHz is symmetric and stays as it was). It falls within some 30 ns of E4 rising, but rises only about
  1.35 us after E4 falls, then as a pull-up into the probe (1.5 us to 63 %): *likely* a saturating transistor with a pull-up. So a low pulse comes
  at once and lasts about 1.35 us past its width, a high one shows only past about 1.5 us of width, and the cycle can't follow past some 200 kHz.
- **Never kept over a power-off**, on either output: every start gives 1 kHz on the terminal and the generator on Gen Out, off.

**Gen Out in the gateware:** engine 5, beside 4's comparison: the sample is `3FFF` during the pulse, else 0 (inverted the other way round). All behind
it stays: GEN_AMP, the two PWMs, GEN_ON and GEN_OFF, the lock's group. Shut, locked, reset or without a clock it goes to the generator's off state by
the same gates as now, and a reset puts engine 0 and off back. The table isn't touched.

**But not to 0 V at once.** The DAC jumps to `2000`, its middle, while 56's slow filter still holds the offset: an idle output goes from 0 V to
half the level (+1.65 V of 3.3 V) and falls to 0 V as the filter empties, which a logic input may take for an edge. It is never below 0 V.
So the firmware ramps the output down itself before every lock, reset, hand-over and power-off it makes, wherever the gateware still answers. What is
left is a fault in which it doesn't: a lost clock, a power cut, a crash. With no clock D5 stands still, so there the half level may stay
until the power goes.

**Gen Out in the firmware** (`gen.c`, which alone writes these registers; "lent" is its new state):

| Moment | What happens |
|---|---|
| Choosing Gen Out | Taken only while the output is off: else refused, `Switch Gen Out off first`, so stepping through the row never stops a signal. Nothing is switched on: the output stays off, at 0 V |
| Switching on | The output's own controls, now for the pulse: Play/Pause held, Output in the menu or on the generator's screen, `OUTP ON`. No other action does it: not choosing, Run, a trigger, a start, nor a fault's end |
| Coming on, going off | `5B` acts at once, 56 behind a filter nobody has measured, so raised together the idle would dip below 0 V. 56 therefore leads, and `5B` follows what a first-order filter of 200 ms would have let through by then (`RAMP_TAU_MS`, ten times what is expected); going off `5B` goes first. With any such filter up to 200 ms neither level leaves 0 V to the level chosen, on or off, inverted or not, turned round midway (`test_trigout`, 1 to 200 ms). Up takes 1.9 s, after 1.6 s at 0 V if the generator's offset was just in use; down 0.7 s. Both run in the main loop (`gen_poll`); only a power-off, a hand-over and self calibration wait |
| What an input on Gen Out sees meanwhile | Not inverted: a clean low; a fast filter lets the idle stand up to an eighth of the level above 0 V (0.41 V at 3.3 V), under the usual limits for a low (0.3 of the supply; 0.8 V for TTL). Pulses come from the start, growing: the first ones don't count, then some do, all once it is up. Inverted: the idle itself rises over that time through the region that is neither low nor high, so an input without hysteresis may count several edges |
| Levels | From the unit's calibration as the generator's: 3.3 Vpp at +1.65 V. With a fallback record there is only 1 Vpp at 0 V, so Gen Out isn't offered (`-241`), nor on a model without the generator |
| The generator's settings | Kept as they were. Changes from the menu or a host are stored, not written, until it is given back. The power-off record saves them, never the pulse |
| The screens | The generator's screen and menu page say `Trigger out 0-3.3 V` above the rows; Output is the pulse's. The top bar's generator mark shows while it is on |
| Given back | Trig out set to another choice: the pulse ramps down, its polarity and level fixed until then, and the generator's engine and levels follow, still off. What is asked of the output meanwhile is the generator's: on, it comes after the ramp |
| `OUTP OFF` in the middle | Turns round where it is; `OUTP?` and the screens say what was asked for, not how far the ramp is |
| Another screen | Changes nothing: the ramp goes on |
| Self calibration's generator step | Ends Trig out first, as it needs the generator, and leaves it off |
| A lock, a reset, the loader's hand-over, power-off | Ramped down as above first, if the gateware answers; else the half level that decays, above. Trig out goes back to Off and stays there |

**The generator's cycle as trigger source** (TRG_MODE bit 3): that signal's edges take the place of the first level's crossings, rising by default as
a 4000X's `WGEN` (1379), so edge, Nth edge and holdoff work and the other kinds are refused. It enters as a sample in the trigger's first stage
(`trigger.v` line 32), not at the crossings, which are near the worst paths. A delay line, its length a register until the bench has given the number,
puts it where the DAC's new value comes back through the ADC. It needs no signal clean enough to trigger on: averaging a circuit's response out of
noise is what it is for. The place is a clock's, so a frequency that doesn't divide 125 MHz shows 8 ns of jitter (fine: owner, 2026-12-20). With Gen
Out lent to the pulse there is no cycle: the source is refused, and Gen Out while it is the source.

| Index | Name | Meaning |
|---|---|---|
| `30` | TRG_MODE | New bit 3: the generator's cycle as the source; the level is then 0 |
| `3C` | TRIG_OUT | The terminal, bits 1:0: 0 1 kHz (reset, and while locked), 1 the pulse, 2 the generator's cycle (E4 inverted, as the board inverts it). Bit 2: pulse and cycle inverted, on either output. Bit 3: the cycle by the phase, for Arb; it holds for the trigger source too. Written only while unlocked |
| `3D` | TRIG_OUT_WIDTH | The pulse, in clocks, 125 from reset; 0 counts as 1 |
| `3E` | TRG_GEN_DELAY | The generator source's delay line, in clocks |
| `8B` | GEN_ENGINE | New value 5: the pulse |

Menu, beside Trig out: Signal (Trigger, Gen cycle; Comp only), Width, Level (Gen Out only), and Source's `Gen`. SCPI:
`TRIG:EDGE:SOUR WGEN` (Keysight's, 1379). For the output one family of our own, with Keysight's words for the signal:

- `:TRIGger:OUTPut OFF|COMP|GEN`, `?`: the connector, which a 4000X has no choice of.
- `:TRIGger:OUTPut:SIGNal TRIGgers|WAVEgen`, `?` (replies `TRIG`, `WAVE`); `:WIDTh <time>`, `:LEVel <V>`.
- `:TRIGger:OUTPut:POLarity POSitive|NEGative`, for the menu's Inverted.
- **Not `:CALibrate:OUTPut`** (347), theirs for the signal alone: it has no connector and no off, so it would need a second command beside it or be a second
  one for the same thing, and calibration is `SYST:CAL` here. Their `TSOurce`, a pulse for every trigger condition also between captures, isn't offered.

While Gen Out is lent `OUTP` is the pulse's switch, so a host that wants the generator sends `TRIG:OUTP OFF` first.

**Built** (firmware, 2026-12-20; `trigout.c`, `gen.c`'s lending), as above but: the rows are a page of their own, Trigger > Trigger out; the generator's
page in the scope's menu doesn't name the pulse, only the generator's screen does; level and polarity are refused, too, while the pulse is on at Gen Out.

**For the bench, trigger out,** nothing on Gen Out but the scope's own CH1 (1X) until the first four are known. `tools/gw_bench.py trgout`
checks 1 to 3 (open, not into 50 ohm), 5 and the delays of 6; `featcheck.py` checks TRG_GEN_DELAY; 4 needs another scope:

1. GEN_OFFSET's filter: its time and whether it overshoots. `gen.c` allows for a first-order one of up to 200 ms (`RAMP_TAU_MS`); the time measured,
   three times over, can take its place and shorten the ramps. Then `OUTP ON` and `OUTP OFF` at each level: never below 0 V, the idle up to an eighth of it.
2. Whether GEN_AMP 0 is really no swing, and what GEN_ON itself does to the output at that moment.
3. The levels: idle and pulse at 1.8, 2.5 and 3.3 V, open and into 50 ohm, and the edges' time.
4. What is left on a power-off, the loader's hand-over, a reload and a reset by key (`:DEBug:GATEware:FAULt`): ramped, or the half level that decays.
5. The terminal: its level, edges, the shortest pulse that comes through, the fastest generator cycle, and the 1 kHz back afterwards.
6. The delay from crossing to pulse on both outputs, and TRG_GEN_DELAY: Gen Out on CH1, source Gen, a fast square; the value at which its
   edge stands on the trigger point, at two frequencies. The firmware writes its own value with every trigger setting, so one
   written by `:DEBug:FPGA` doesn't last: `featcheck.py` works the right one out from where the edge is.

### Tests, and what only the bench shows

| | In simulation and on the host | Only on the scope |
|---|---|---|
| Segments | `acq_model.py` with segments: every word and entry against the model over random lengths, formats, delays and stops at any clock; old captures unchanged (all present benches); a pass and a read during a fill. `test_gw_seg` on the harness: bursts of known spacing, each stamp, trigger place and decoded byte; N 2 to 239; Stop at random; DIV past 255; rings lapped many times with a pass and raw reads under way, order and times after the wrap, a read that must fail, and SEG_DONE read in every clock around a segment's end | Stamps against the generator's own pulses (one clock, so any error is ours), a UART burst a second decoded in each, the keys |
| Averaging | `average.v` against a Python model bit for bit; its error for N 2 to 32; Single ending at N; a stop in each clock of a walk. `test_gw_avg`: noise down by the root of N, edges not smeared | The real ADC's noise and what is left of it at N = 32; the captures a second |
| Trigger out | Pulses against the triggers taken, the delay, 1 kHz back on lock, reset and a lost clock; engine 5's codes, `2000` whenever not playing; the generator's source with each kind. `test_trigout`: no path but the output's own controls writes GEN_ON 1; choose, on, off, give back with every register as before; a fault while lent; `5B` and 56 in order at every step, the computed idle never below 0 V; nothing stored | The terminal's edges, level and highest frequency, and the delay (CH2 on the terminal); Gen Out on CH1: its idle level while it comes on and goes off, what it does after RESET_KEY and after a lock while on, each step's settling time, the highest level it reaches; the delay line's length |

Every build runs `regtrace` for stock, the start registers against their Reset, and timing with three build IDs. An older image
lacks the FEATURES bits: the menu rows stay away and the commands answer `-241`. No new ball is driven, so `gateware.py pack`'s proof and the bench groups stay.

### Stages

Two agents at once, one in `gateware/`, one in `src/`; stage 0 fixes the registers both build to.

| | Agent 1, gateware | Agent 2, firmware |
|---|---|---|
| 0, one of them, after persistence is merged | `fh_regs.vh`, `gateware-registers.md`: the indexes | `src/fpga_regs.h`; `settings_record.h`: the byte for N |
| 1 | **Segments**, FEATURES bit included: `acquire.v`, `trig_place.v`, `record_port.v`, `readout.v`, `trace_cols.v`, `traces.v`, `fh_core.v`; `sim/acq_model.py`, new `tb_seg.v` | **Segments**, against a fake of the registers: `scope_hw_fh.c`, `scope.c`, new `segments.c`, `deepread.c`, `menu_scpi.c`, `ui/menu_scope.c`, `scope_keys.c`, `tools/host/hds.py`; new `test_segments.c` |
| 2 | **Trigger out, source**, its FEATURES bit: `acquire.v` (the trigger's pulse), `board_out.v`, `trigger.v`, `gen.v`, `fh_core.v`; `tb_gen.v`, new `tb_trgout.v` | `test_gw_seg.c` on the harness with stage 1's gateware; then **trigger out:** `gen.c`, `gen_ui.c`, `gen_scpi.c`, `scope_hw_fh.c`, `zoyi_scpi.c`, `ui/menu_scope.c`; new `test_trigout.c`, `test_gw_trgout.c` |
| 3 | **Averaging**, its FEATURES bit: new `average.v`, `acquire.v`, `record_port.v`, `fh_core.v`; new `tb_avg.v` and its model | **Averaging:** `scope_hw_fh.c`, `menu_scpi.c`, `ui/menu_scope.c`; new `test_gw_avg.c`. The decode list over all segments: `decode_scpi.c`, `ui/` |
| 4 | One image with all three, timing with three build IDs; one review; one bench session | `featcheck.py`, `gw_bench.py`, the user guide, `scpi.md`, `CHANGELOG.md`, `development.md` |

A FEATURES bit is set by the stage that makes it true, not before, so no image offers what it lacks. Agent 1 keeps `gateware-registers.md` and this
page true with each stage and adds its benches to `development.md`. Each agent runs its own side's tests; the harness needs both, so agent 2 runs it
on agent 1's last finished stage. The whole image's timing is tried after each of agent 1's stages. If averaging doesn't fit the timing it waits for
another image: the rest doesn't need it.

### Decided (owner, 2026-12-20)

- Run and Single with segments: Single fills once, Run keeps the newest N until Stop.
- A segment spans 16 divisions, as a normal record.
- Averaging in the FPGA, 8000 values a channel, a choice of 2x to 32x.
- Trigger out on either output, the user's choice.
- The generator's source with 8 ns of jitter.

## Repository layout

```
gateware/
  rtl/            our Verilog, one module per file
  rtl/vendor/     thin wrappers for Anlogic primitives (PLL, I/O delay, DDR), each with a simulation model
  sim/            run.py (lint and every testbench), tb/ (testbenches, the MCU bus), models/ (the vendor cells)
  tools/          sinc_coef.py: the traces' sin(x)/x coefficients, for rtl/ and for src/sinc_coef.h
  constraints/    timing.sdc (timing_bus.sdc: fh_bus_top, timing_bench.sdc: fh_bench_top); pins.adc, the balls (README.md)
  build.tcl       TD batch flow (as in gateware.md)
tools/gw_build.py runs Yosys, and TD here or on a build host; reports to build/gateware/ (--top fh_bus_top: stage 2's
  bus-and-clock image, rtl/fh_bus_top.v and fh_bus_core.v, to build/gateware/fh_bus_top/)
```

- The build host and TD path come from the environment (`FREEHDS_TD_HOST`, `FREEHDS_TD_DIR`), never from the repo.
- Plain Verilog that TD, Yosys, Icarus and Verilator all accept (benches too: `run.py --sim verilator`); block RAM by
  inference, checked in TD's area report. Keeping
  vendor primitives behind wrappers leaves a path to an open flow if one appears for EAGLE.
- The BUILD registers carry the git hash; a rebuild must give the same `.bin` apart from it. Our `.bin`
  is a release artifact like `app.bin`, built from the tag; Owon's never enters git.

## PLL settings

TD's PLL wizard needs its graphical window, which the build host has no display for, so it was not run. Its output is
in many public projects, though: about 50 different EG4 PLLs read on 2026-12-17, plus two that come with TD. The five loop filter values
follow from the frequency at the phase detector, and nearly every recent one agrees:

| At the phase detector | GMC, ICP, KVCO, LPF C, LPF R | Seen with a total factor of |
|---|---|---|
| 10 to 17 MHz | 0, 9, 2, 2, 8 | 36 to 100 |
| 24 and 25 MHz | 2, 9, 2, 1, 8 | 21 to 100 |
| 50 MHz | 4, 13, 4, 1, 4 | 16 to 24 |

- **Main gateware:** 10 MHz times 100 is in that list exactly (`0, 9, 2, 2, 8`). The values used before were those for 24 MHz.
- **Mapping gateware:** the oscillator's 203 to 377 MHz are now divided by 16, so 13 to 24 MHz times 32, where 12 MHz times
  36 is the nearest seen. It was 51 to 94 MHz times 8, which no example covers.

Whether the PLL locks is checked on the board: our gateware shows it in STATUS, and without it the mapping one never answers.

## Clocks

- The 10 MHz oscillator feeds a PLL: 125 MHz for the logic, and a second 125 MHz output for the ADC's two clock balls, moved
  by the PLL's dynamic phase shift (built). The step clock is the PLL's own output 0, which reaches it over local routing only:
  `adc_phase.v` holds direction and step still for clocks around each edge, and `gw_build.py` accepts that one warning.
- The LCD pixel clock is divided from the 125 MHz clock (19 clocks, 6.58 MHz; stock passes a PLL output of 6.49 MHz straight
  through), so the frame store and the panel share one clock.
- The MCU bus is asynchronous; its strobes are sampled in the 125 MHz domain (built). Stock's timings, which the
  firmware sets too, leave room: [gateware-registers.md](gateware-registers.md#bus-timing).
- Few clock domains: sample/logic (which also clocks the panel), the ADC's stepped clock, reached only through
  `clock_out.v`'s two registers, and the JTAG/configuration logic that is the chip's own.

## Two lanes everywhere

The ADC gives two 8-bit samples per 125 MHz clock: CH1 and CH2, or in one-channel mode the two interleaved halves
of CH1 (250 MS/s). Treat that as two lanes, A and B, through the whole datapath: correction, decimation, trigger and
memory always handle two samples per clock, and only the meaning changes. One datapath, no separate 250 MS/s path.

## Record memory

- **All 16 ERAM32K blocks as one 32K x 16 memory**: lane A in the low byte, lane B in the high byte. That is
  exactly 64K samples on one channel or 32K per channel, with no other user of those blocks.
- **The ERAM9K blocks for everything else**: the UI frame (38; the panel has no memory of its own), generator tables, FIFOs.
- Ring buffer with the pre-trigger count; the trigger's address and its sub-sample fraction are kept for the readout.
- Decimation writes less often; peak detect writes min/max pairs in the two lanes (half the time span).
- Segments split the address space into N equal parts, each with a trigger timestamp from a free-running counter.

## Trigger

- Each channel gets two thresholds with hysteresis. Crossings give events, which drive a small sequencer: counters
  and comparisons against set times. That one engine covers pulse width, runt, window, slope, timeout, holdoff and
  Nth edge, instead of a separate circuit per type.
- Two lanes means two comparisons per clock in one-channel mode, so a crossing is found to 4 ns before interpolation.
- Sub-sample position: a linear interpolation between the two samples around the crossing, by a small pipelined
  divider (one trigger per capture, so it may take a few clocks). The fraction goes to the readout, and the firmware
  or the trace renderer shifts by it.
- A delay past the record (built, ACQ_DELAY): record words counted after the trigger's before POST's, the ring written
  all the while, so it is one counter and means the same at every DIV; the trigger's word is PRE - DELAY of the record.

## Vertical scaling

Built and simulated on 2026-12-17 (`front_end.v`, `vertical.v`), after stock's traced logic, so a value of this unit's calibration
record does the same in both. A range is three things in a row, for either channel:

| Step | What | Values |
|---|---|---|
| Attenuator | a relay before the amplifier, one line a channel | off to 200 mV/div, on from 500 mV/div |
| Gain code | three lines a channel | five codes, used twice: 10-200 mV and 500 mV-10 V |
| Trim | a multiplication of the samples, **in the FPGA** | about 944 / 1024; one for each half of the ADC |

- **The samples' way:** plus the offset, clipped, times trim / 1024 rounded down, then the capture and the trigger. With GND
  the position's value takes the sample's place: stock has no line for GND.
- **Resolution:** 25 of the ADC's counts are a division. The trim takes 8 % of the range and adds no noise, only rounding;
  high resolution (built) sums the rounded 8-bit samples; keeping the product's fraction, which stock drops, is not done.
- **The attenuator lines are plain levels**, and nothing of stock's holds or times them but the firmware's writes. What the board
  makes of a level is open (a held coil, or a pulse from each edge for a latching relay), so ours suits both: the lines keep
  their level through lock, reset and a lost clock, change only on a write that names the channel, and not more often than every 100 ms.
  **A reload is the exception:** while the FPGA configures, every ball has a weak pull-up, and afterwards both lines are 0. As after
  power-on, the firmware writes FE_ATT then.

## Front end and safety in hardware

- The attenuator's lines, the generator's state at reset and the lock: [gateware-plan.md](gateware-plan.md#safety).
- EXMC data lines are driven only while chip select and read strobe are both asserted.
- The configuration balls (SPI1, PROGRAMN, INITN, DONE) and JTAG stay untouched.
- `fh_top` has a port on every other ball stock's gateware uses, in stock's direction (`tests/test_gw_pins.py`): one
  left out would take TD's pull-up instead of stock's level. The meter's two are open as stock's, outside the lock
  ([gateware-registers.md](gateware-registers.md#the-meters-lines)).
- Optionally: if the MCU stops accessing the FPGA for some seconds, the generator output turns off.

## MCU interface

Keep stock's mapping (`0x60000000 + (index << 17)`, 256 registers of 16 bits) so the firmware's bus setup stays as
it is; the contents are new, except that the display's first registers and the generator's stay at stock's indexes
("Built so far"):

| Indexes | Block |
|---|---|
| `00`-`0F` | System: ID (`FH` `DS`), version, build hash, status, scratch, reboot (`rebootn` with an address) |
| `10`-`2F` | Acquisition: rate, mode, depth, pre-trigger, segments, start/stop, status |
| `30`-`4F` (but `49`) | Trigger: sources, thresholds, sequencer times, sweep, force; trigger address and fraction |
| `50`-`6F` | Front end: DACs, relays, coupling, gain, interleave corrections; the generator's `54`, `56`, `5B` |
| `70`-`7F` | Readout: start address, count, and a data port that gives two samples per read and moves on by itself |
| `80`-`90` | Generator, at stock's indexes (`8F` ours), and `B8` |
| `91`-`9F`, `A6`-`BF` (but `AA`, `AB`, `AD`, `B8`) | Measurements, the 600 screen points and the counters (`91`-`97` built) |
| `C0`-`DF` | Display: palette, trace view; at stock's indexes `A0`-`A5` (screen read-back), `01`, `02` (frame port), `03` (layers), `49` (ready), `AA` (the meter's lines), `AB` (buzzer), `AD` (backlight), `FC` (panel setup) |
| `E0`-`FF` | Debug and spare |

- **Settings are staged and applied together** by one write (stock's `10` works that way), so a capture never sees
  half a change.
- **Data ports read from one address**, so the MCU's DMA can copy a record straight into RAM (memory to memory,
  source fixed): a 64K record in about 5 ms without the CPU.
- **An interrupt line to the MCU** would save polling for triggers and readout: only if the pin map finds a spare
  connection.
- The firmware reads the ID first and picks the stock or the own driver, so a fallback to Owon's golden image still
  gives a working scope.

## Display

- The panel has no memory of its own (traced 2026-12-17), so the MCU's 4-bpp frame lives in 38 ERAM9K blocks, written through the frame
  port and read out at the panel's timing, with the palette applied on the way.
- Traces: per display column, min and max from the record into a small column buffer, drawn as vertical spans during
  scan-out under the UI frame (pixel value 0 stays transparent, as now). Persistence: [built](#persistence).

## Generator

Built (2026-12-18, `gen.v`, [gateware-registers.md](gateware-registers.md)): stock's registers and meanings, so stock's
driver works unchanged; a 48-bit phase accumulator over stock's 8192 x 14 table in 13 ERAM9K; stock's square engine and
pulse by comparing the phase; `5B` as a factor about mid-scale; `54` and `56` as stock's PWMs. Off is mid-scale, stock's
level. Later: modulation, sweep and burst as inputs to phase, frequency and amplitude; if the ERAM9K run short, a
quarter-wave sine plus a smaller arbitrary table (the plan's budget).

## Simulation before hardware

- Models: the MCU bus (register writes and reads with EXMC timing), the ADC (sine, square, noise, an interleave
  mismatch), the DAC (captures codes), the LCD (turns scan-out into PNG files).
- Each block gets a testbench with a reference model; a top-level test replays a firmware register sequence.
- A Verilator model of the core behind FreeHDS's host tests, as `tools/re/fpgaemu.py` stands in for stock's, so the
  firmware's new driver is tested before any hardware: built 2026-12-18 (`gateware/sim/host/`,
  [gateware-firmware.md](gateware-firmware.md#the-host-harness-step-2)).

## Open questions

| Question | Matters for |
|---|---|
| A spare MCU-FPGA line for an interrupt, or PROGRAMN | Polling, image switching |
| How short the EXMC timings may go on the board (simulation: [gateware-registers.md](gateware-registers.md#bus-timing)) | Readout speed |
| MXT2088 S1, S2, DFS wiring | Data format and interleave modes |
