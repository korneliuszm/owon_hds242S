# Learnings

Lessons from building and testing the firmware, each with its scope and reason; moved out of `AGENTS.md` on 2026-11-30 to
keep that file short. Read the entries whose scope covers the code you change; record new ones here and delete those whose
reason no longer holds.

- **A compiler option that looks faster emulated can be slower on the scope** (scope: options, hot loops on the FPGA bus; 2026-12-25): `-fno-move-loop-invariants` cost 3 to 6 % of a frame,
  where the cycle count said 3 % faster. Reason: after a write to the bus the next load waits for it, so one more load in `lcd_frame_rows`'s loop costs its full time, and the estimate had left that loop out. Time a
  build on the scope (`tools/buildbench.py`, each build twice) before merging a change of options.
- **An emulated count that contradicts a host test may be Unicorn's** (scope: profiling with `UC_HOOK_MEM_READ`, as `tools/zoneprof.py`; 2026-12-25): a memory-read hook over the
  slow flash, where `meter_ui.c` runs, left stale IT state: `Invalid instruction` at a plain `beq`, a `cbz` with its register 0 not taken, and a meter screen
  redrawn 20 times a second that wasn't. Without the hook both were gone. Reason: *likely* the hook's state sync inside an IT block. Count calls and frames without memory-read hooks.
- **One TD build's slack is one sample, not the design's** (scope: gateware timing, `tools/gw_build.py`, TD 2026.2
  SP1; 2026-12-18): place seeds 0-2 of one design spread up to 0.4 ns, and the build ID alone (a constant in the
  design, `--commit`) moved it as much: 1ae19d28 gave +0.19, +0.14 and +0.12 ns with ID 0000000, +0.34, +0.11 and
  -0.04 with its own. The worst path changed module nearly every build (the frame store's address, the trace columns'
  multipliers, the capture, the measurements, the trigger). `build.tcl`'s high place and route effort was not reliably
  better than TD's default over the same seeds (medians +0.135 high against +0.194 default for 1ae19d28, +0.169 against
  +0.115 with the retimed trigger). The same input and seed give the same result. So judge a timing change by its own
  paths over seeds 0-2 (`set_param place seed N` before `place`; `report_timing_summary -ep_num 300` goes past
  `route.timing`'s ten endpoints), not by one summary, and leave about 0.15 ns. Reason: the trigger's paths read -0.32
  to +0.57 ns over builds of the same RTL, so a fix judged on one build may only have moved placement. Measured again
  on 2026-12-19 over nine builds at seed 0 (three designs, three build IDs): high effort missed 125 MHz three times
  (-1.44 ns at worst), the default never (+0.11), so `build.tcl` uses TD's defaults again. TD's default seed is 0 (`set_param place seed 0` gave the same
  build), and `gw_build.py` now tries seeds 1-3 when seed 0 misses (`docs/development.md` "Place seeds").
- **TD runs out of slices before LUTs** (scope: gateware area, TD 2026.2 SP1; 2026-12-20): `place` stopped at 10,001 slices of
  9,800 with 67 % of the LUTs used; registers of different enables and resets share no slice (275 control sets). Same netlist,
  other settings: `gate opt_area high` 8,696, `gate pack_effort high` 9,863, `place pack_mode area` no change, a higher
  `rtl min_control_set` worse. So read the `mslices` line of `td.log` (4,900 at most) besides the LUTs.
- **Free slices by finding registers that bring no LUT** (scope: gateware area; 2026-12-20): one fed by another register or a
  memory takes half a slice by itself. Published copies and tables read by index belong in LUT memory (an array read without a
  clock, one write a clock; TD infers it), which also drops their multiplexers: 4,398 to 3,863 of each kind. Measure each step:
  TD's packer moves by 50 slices for no reason (a shared adder cost 86), and routing adds up to 30.
- **TD never infers the ERAM32K's output register** (scope: any memory in `rtl/` read through a register, TD 2026.2 SP1; 2026-12-20):
  its log says the cell "cannot support initial value", and the record's 16 x 32 registers landed in slices. Instantiate
  `EG_PHY_BRAM32K` with `REGMODE_B("OUTREG")` (`rtl/vendor/record_block.v`): 126 slices of each kind less.
- **TD makes a block RAM of a constant table read straight into a register** (scope: any lookup written as a `case` in `rtl/`, TD
  2026.2 SP1; 2026-12-21): `trace_sinc.v`'s two of 256 x 10 took two ERAM9K when registered bare. With all 64 in use, TD then built a bank of
  the frame store from LUT memory without a word: 4,703 slices instead of 4,140 and -2.0 ns, in the frame store, not where the change
  was. `gw_build.py` failed that build on other grounds (undriven pins of the ROM's unused port). A choice between the lookup and the register keeps it in
  LUTs. Reason: the ERAM9K count reads 64 of 64 either way, so look at the slices and at whose path is the worst.
- **What feeds a hard multiplier is packed into the DSP, with the logic before it** (scope: gateware timing, any
  product in `rtl/`; 2026-12-19): TD takes the register in front of a multiplier as the DSP's input register, so the
  logic that computes it must reach the DSP column; `trace_cols.v`'s three-way span choice there read -1.44 ns, 77 %
  of it routing. Feed a multiplier from a register with only a register before it (`q_*`) and win the clock back
  elsewhere. A three-way compare-and-select into plain registers scattered too (-2.5 ns) until half of it moved a stage
  earlier. Reason: those paths were the image's worst in most builds of 2026-12-18 and 12-19.
- **At 58 % of the LUTs, 300 more can break timing everywhere** (scope: gateware timing; 2026-12-18): comparing the
  trigger's time counts against 1 and `inc` apart from the 32-bit compare (`ti <= {30'd0, inc}`, twelve of them) made
  each a carry chain: 400 adder bits in Yosys, 320 LUTs in TD, and seeds 0-2 fell from +0.17/+0.13/+0.20 ns to
  -1.35/-0.40/-2.06 in modules it didn't touch (reverted). Reason: compare a retime's LUT count (`gw_build.py` prints
  Yosys's adder bits and TD's LUTs) with the last build's before trusting its local gain.
- **A seeded test draws one random number a statement, and names the failing case from a parent process** (scope: host tests
  with random input, `test_decode_fuzz.c`; 2026-12-21): Clang and GCC evaluate arguments, operands and initialisers in
  different orders, so `f(rnd(), rnd())` made other records with each and a failure of one passed with the other. And
  GCC's UBSan ends the process without calling `__sanitizer_set_death_callback`, which then prints nothing.
- **A host test that links C++ needs the C compiler's own C++ compiler** (scope: `tests/gw_model.cmake`, any future C++
  in `tests/`; 2026-12-18): the link runs through the C++ driver with `-fsanitize`, so a `gcc-16` test linked by
  `g++` 15 would mix two sanitizer runtimes, and a C++ compiler that can't link fails `enable_language(CXX)` and with
  it the whole configure. On the Linux build machine `clang++` finds no `libstdc++` (it picks GCC 16's install, which
  has none) unless `--gcc-install-dir` names GCC 15's (`release_check.sh` does), and there is no `g++-16`, so GCC-16
  reports `gw_harness` Skipped. `gw_model.cmake` probes the pair in a throwaway project first.
- **A clang profile fits one Verilated model, and only its generated code** (scope: `tests/gw_model.cmake`; 2026-12-26):
  `gw_model`'s profile given to `gw_model_quick` stopped the wrapper's `-Werror` build (another `GW_MS_CLOCKS`, so another
  control flow: "hash mismatch"). So each model records its own, and the key keeps a changed design from an old one.

- **On the gateware model the ADC's codes pass the trims before the trigger** (scope: `tests/test_gw_*.c` that compute a
  level or a decay; 2026-12-20): with no calibration record 108 counts in are 100 at the trigger and in the record, and a
  step of 100 looked like a filter corner 9 % off. Take the height from the record.
- **On the gateware model, a running scope moves on only in `scope_poll`** (scope: `tests/test_gw_*.c`; 2026-12-18):
  for a capture longer than 33 ms, or with an image before FEATURES bit 2, `scope_hw_fh.c` holds the trace columns
  (TRACE_CTRL bit 3) until a poll takes its record, so a wait for TRACE_CTRL bit 6 that polls once and then only reads
  hangs in Auto (it works after a Single, which stops). Running, wait by calling `scope_poll` until the model's time has
  passed, as `test_gw_refs` does. Shorter captures go on by themselves since 2026-12-19, and ACQ_STATUS bit 3 then shows
  for a few clocks only: wait for a record on ACQ_RECORDS (`19`).
- **A model test that drives an output must take the board's way to the connector into account** (scope: `board_out.v`,
  `tb_trgout.v`, `test_gw_trgout.c`, `gw_bench.py trgout`; 2026-12-20): the compensation terminal is E4 inverted and rises
  some 1.35 us late, slowly; the benches checked E4 as the terminal and passed while the scope showed every pulse upside
  down. A bench judges what the connector shows (`term = !comp`), and the bench script's fake has the measured stage.
- **Parts of one model test share the firmware's static state** (scope: `tests/test_gw_*.c` run whole; 2026-12-20): a
  fresh `gw_open` resets the gateware, not `trigout.c` or `gen.c`, so a part after `terminal` found Signal still Gen cycle.
  ctest runs each part alone, so it shows only when run whole: set what the part needs, as the bench sends it.
- **In Normal a record and its measurements stay until the next trigger** (scope: bench scripts that read `MEAS?`;
  2026-12-20): session 4's terminal read 99,970 Hz at 1, 5 and 10 MHz, the 100 kHz step's record, because it no longer
  toggled. Read an output's frequency in Auto, where a dead signal reads as one.

- **Under Verilator, `$urandom(seed)` returns the same number on every call** (scope: gateware benches, 2026-12-18):
  it reseeds without advancing `seed`, so tb_frame's ready never stalled and tb_vertical played one setting 56 times,
  and both passed. Draw with `$unsigned($random(seed))`, which advances under both simulators, and make a bench
  fail when its random stimulus didn't vary (stalls seen, a setting reached). Not from inside a function, though:
  Verilator 5.055 kept no advance of the module's `seed` made there, so a task drawing settings through one returned
  the same settings at every call (a trigger bench, later that day); call it in the process, or use plain `$random`.
- **Two bench processes that wake in the same time step race, and Icarus and Verilator order them differently** (scope:
  `gateware/sim/tb/`, `run.py --sim verilator`; 2026-12-18): `tb_acq`'s sample player and its main block both acted 1 ns
  after the clock edge, and Verilator started every signal a clock early (803 of 1500 captures wrong). Give a process
  that feeds another its own moment (the player now runs at 0.5 ns). A bench's `$urandom` stream differs between the
  two as well, so a step it skips by chance under one may be hit under the other (a stop due during a detour).
- **A new input port left unconnected in another bench passes under Verilator, not Icarus** (scope: `gateware/sim/tb/`,
  any module a bench instantiates by itself; 2026-12-18, again 2026-12-21: eleven benches had failed to build there since averaging's ports): `run.py --sim verilator` builds benches with `-Wno-lint`, so
  `tb_flip`'s `traces` without `rd_end` ran green there and failed only in the Icarus suite. After adding a port, grep the
  benches for the module (`tb_trace`, `tb_flip` take `traces`) and connect it, and run the suite once without `--sim verilator`. Only Icarus has x, too: `avg` and `avgrun` failed there on the memory's
  unknown first words, which a first average adds and takes away again.
- **OpenOSC's `WAV:SEQ?` names the record a session holds; it is no capture counter** (scope: `zoyi_scpi.c` waveform
  reads, any host that pairs channels; 2026-12-11): OpenOSC's panel finds a new record by a repeated `WAV:PRE?` on CH1
  (which lets its record go) and pairs CH1 and CH2 by equal numbers from two `WAV:DATA?` reads. Ours counted reads and
  restarted the acquisition between them, so the Bode sweep never saw the number move nor a pair match. Port a waveform
  command from OpenOSC's lease (`scpi/engine.cpp` `frame()`, `scpi/waveform.cpp`), not from its manual's one line.
- **`WAV:STOP?` unset answers the record's length, so a host that gives it back fixes STOP** (scope: tools that keep
  and restore `WAV:STAR`/`WAV:STOP`, `gw_bench.py` `kept`, `featcheck.py`; 2026-12-20): as OpenOSC's. Read on a 32K running
  record and given back, it *likely* left 32768: a later 64K Single went out as its first half (session 4's MEAN read).
  The window is right for what was asked (`test_gw_scpi points_long`); send `WAV:STAR 1` and `WAV:STOP` with the record's
  length before a whole-record read.
- **A USB link wakes the main loop only on an LF, a '#' or a nearly full buffer** (scope: `scpi_chan.c` `chan_rx`,
  `chan_idle`; 2026-12-11): a short block with no LF in its bytes sat unread, so its 3 s timeout (counted only once the
  block has begun) never started. A '#' wakes it too; a new reason to step a channel goes there.
- **Flow thresholds scale with the line rate** (scope: `bridge/main/flow.h`, `test_flow_link.c`; 2026-12-03): at 1.5 Mbaud a
  lost XOFF repeated only after 250 ms let 37 KB through, past the headroom and the driver's ring, and the simulation lost
  16 KB. An XOFF the FIFO keeps rising after is resent after 20 ms, and the headroom grew to 6 KB. Recheck both at any new rate.
- **A faster line needs a longer line queue where lines come back to back** (scope: `line_rx.h`, the loader; 2026-12-03):
  at 1.5 Mbaud an update line arrives in 1.7 ms, faster than the loader decodes one, and its 3-line queue dropped lines
  (`-363`) while the byte counters stayed clean. The loader got 32 slots (RAM the main image reuses).
  The main image had no RAM for more: there a full queue leaves the rest in the 2 KB DMA ring (`uart_rx.c` `room`), and a
  wrap behind held bytes is remembered (`held_wrap`) so it isn't counted as a lap (`test_uart_rx` `test_hold_back`).
- **A Bluetooth client left connected breaks a USB update** (scope: `oscupdate.py`, the shared error queue; 2026-12-03): the
  web panel of the time polled the loader over the bridge, and its `-113` errors made the USB update stop twice. Any BLE
  client that polls does the same: disconnect other links.
- **A streamed reply's unsent rest is kept in front of its next piece** (scope: `scpi_out_t.more` producers, `uart_scpi.c`
  `UART_REFILL_AT`, the record buffer's slack; 2026-12-03): USART0 refilled with 192 bytes unsent, and `WAV:FRAM?`'s
  second channel (a whole 8000-byte record) did not fit behind them in the record buffer's 64 spare bytes, so BLE got a
  short block. The refill is at 56 bytes now, and `zoyi_scpi.c` asserts the slack covers it.
- **A record read blanks the scope's own trace for a moment; stream the screen readout instead** (scope: `deepread.c`
  readers while running: `WAV:DATA?`, `WAV:FRAM?`, `WAV:MEAS?`, decode; 2026-12-03): each new record stops the acquisition and
  restarts it with a full setup (since 2026-12-11 at the end of a host's lease), and the trace on the LCD flickers at the read rate; a client's 20 reads a second (our former panel's)
  left it blank (owner, watching the screen at 2, 5, 10, 20 reads/s), while the screen readout at 600 a second left it
  solid. A live client reads `WAV:VIEW?`; records only stopped or on demand.
- **A read whose pause is refused must not read at all** (scope: `deepread.c` and any reader that pauses, under our
  backend; 2026-12-19): its restore is a full setup while running, so a refused pause (a capture over the shown
  record, a waiting Stop) restarted that capture, and the decoder's 500 ms tick kept a 64K capture from ever
  completing. `deep_read_at` now answers -1 untouched; a new periodic reader checks `scope_busy_ms()` first and,
  running, waits `scope_fresh_ms()` from `setup_ms` as the lease does: a read that pauses fine still restores with a
  full setup, so the decoder's tick restarted every 8K record longer than 500 ms (Pulse at 100 ms/div; 2026-12-19).
- **A menu setter may ignore a value without saying so; SCPI checks the readback** (scope: `menu_scpi.c` `<menu>:CONT`,
  any SCPI write through `scope_ui_set_setting`; 2026-12-03): the V/div row's names run 10 mV-10 kV at the probe tip and
  `sk_range_to` drops one outside the probe's ten, so `CHAN1:CONT SCALE,18` at 1X answered OK and changed nothing (found
  on the scope; the host fake took every value). A write whose readback differs answers `-222`.
- **Linker `.` inside an output section counts from the section's start** (scope: `ld/*.ld.in`; 2026-11-30): `. = MAX(., 0x08040100)`
  moved the location counter 134 MB (the value is read as an offset). A section that must lie beyond an address is an
  output section of its own with the address as its start (`.name MAX(., ADDRESS) : {...}`).
  `objcopy -O binary` fills gaps between sections with 0, so stage 0 is converted with `--gap-fill 0xFF`.
- **`tools/oslayout.py` reads `#define`s with `[ \t]+`, never `\s+`** (scope: its regex; 2026-11-30): a bare `#define GUARD` followed
  by a line swallowed the next `#define` as its value, and a layout constant vanished.

- **At 100 ns/div and faster the screen readout is 300 values, not 300 pairs** (scope: `scope_read_screen`,
  `screenfreq.c`, anything splitting the reply; 2026-11-30): `20` = 300 gives one value per column and the other
  300 reads repeat them. The display itself was right all along (a 40 MHz sine: 48 periods at 100 ns/div, 4.8 at
  10 ns), so the "twice the labelled time" came from splitting the reply into (max, min) pairs. Check a timebase
  claim on a `shot` before changing registers. The counter's periods and span are in interpolated samples there and
  flicker between two values; `scope_measure` adds the screen's own period.
- **Our generator is locked to the ADC clock, so it can't give a finer edge by folding** (scope: bandwidth and rise
  time tests on the loopback; 2026-11-30): every edge of every record had the same phase against the sample grid
  (lock 0.99-1.00). A rise time needs an unrelated source or a model fit (`bwcheck.py edges`). The generator's
  fastest edge is `gen_uart`'s hard step: 7.6 ns, the output stage's own (square engine 25 ns; pulse and square from
  10 kHz 18-20 ns, 10 ns at 5 MHz; the owner's bench script `genref.py edges`/`shapes`, 2026-12-02). Its sine is
  flat within 0.5 dB to 10 MHz and has spurs worse than -37 dB above 25 MHz (DDS table at 3-6 points a cycle):
  `GEN_FREQ_MAX_HZ` is 25 MHz (stock 10: -1.6 dB there, spurs under -36 dB); results in the owner's bench notes, `hds25s/results/bandwidth.md`.
- **A frequency from one timebase can be an alias** (scope: `autoset.c`; 2026-11-30): 1 ms/div (500 kS/s) read
  40 MHz as 416 Hz and every check at that rate agreed. Auto Setup surveys at 100 ns and 2 us/div first, where a
  period shows twice on the screen.

- **The 250 MS/s interleave image is the gain difference stock leaves, and `5A` trims it** (scope: `ilv.c`, `scope.c`'s
  front-end values, `scope_hw_stock.c` `fe_trim`, `fe_interleave`; 2026-11-30): stock corrects the second ADC half
  once per unit (`B3` one record pair, position only, whole counts; `5A` one record word; `D0` the factory menu's
  "clock phase"), not per range, and leaves 1.2-1.5 % of gain on 10-500 mV (image -42..-44 dB). `ilv_cal` adds
  per-range `db3` and `d5a` on top (0.14 % a step, linear), zero =
  stock's registers (`scope_boot_check.py` 0 differences); this unit's `d5a` brought the image to -62..-70 dB
  (the owner's bench notes, `results/interleave.md`, `ilvcheck.py`). The loopback's generator is locked to the ADC clock and its DAC
  image at 125 MHz - f looks exactly like a gain error, so gain is judged at 0.2 MHz, never by the 10 MHz line alone.
- **A record's odd samples are not always the same converter** (scope: any analysis of the 250 MS/s deep record;
  2026-11-30): the record starts at the trigger sample, which is either half's; the same signal gave +1.45 % and -1.45 %
  gain difference in different records. Never average odd-minus-even over records without aligning them
  (`ilvcheck.py` drops the first sample of those on the other converter). Register trims need no parity. A software
  correction of the record (offset and gain of one half) was built and dropped: a quarter-count offset rounds away on 8-bit
  samples, and it needed a per-record guess of the parity (`docs/internals.md`, "Not done").
- **Self calibration measures the image as |I|^2/|T|^2 of a tone that is one period of the record** (scope: `selfcal.c`;
  2026-11-30, built on a model, not yet on the scope): 31.25 kHz at 250 MS/s is 1/8000 of the rate, so the 8000-sample deep
  record holds one period and the tone, the image bin, the mean and the offset line are exactly orthogonal; the ratio does not
  depend on which half starts the record, and a low tone keeps the generator's DAC image (the same bin, 0.025 % of the tone)
  below one `5A` step. Its zero trims live in the four bytes per range that `struct ilv_trim` had reserved, so the settings
  record kept its 112 bytes and its `VERSION`; an older record reads zero trims (`tests/test_ilv.c`).
- **A deep read restarts the acquisition, so the next record is not fresh** (scope: `selfcal.c`, any code that reads records
  back to back; hardware test 2026-11-30): a second read right after the first, or after a range or DAC change, returned a
  half-refilled record (12 counts peak-peak on a quiet 10 mV input). Self calibration waits 0.4 s (10 ms/div) between records
  and judges each alone. Gen Out is not 0 V when off (-8.7 counts at 10 mV/div into CH1): a zero step must have it
  unconnected, a terminator or a probe tip on its ground clip.
- **Frequency counter reads are filtered by agreement** (scope: `scope_measure`, `ctrfilter.c`; 2026-11-30): the (periods,
  span) pair was far off in 12 of 30 reads at 30 MHz and 500 ns/div, so the largest group of reads within 3 % wins (3-5 reads of
  the last second at the same settings). It can't fix a pair that is wrong in most reads; test with `freqrep.py`.
- **A settings read must not need the record's exact length** (scope: `settings.c`, `settings_log.c`; owner, 2026-11-30):
  `slog_read` wanted the exact size, so a build that knew 112 bytes dropped a 120-byte record (the stored interleave
  trims with it) after a flash of another branch. Now `slog_read_any` + `slog_merge` take what the record holds (48, 112,
  120, or longer from a newer build), block by block. `ilv` (record 48 to 112) and `tc` (112 to 120) are blocks; a branch
  that adds length adds a block, one that uses reserved bytes adds none (self-calibration's unit tag in `ilv`). `SLOG_MAX`
  was 128 until 2026-12-04, 256 up to 0.19.0 and is 1024 since 2026-12-17. The record is longer than 256 bytes since
  2026-12-21 (owner: downgrades matter back to 0.20.0, which loads all it knows of it): a build skips one longer than its
  `SLOG_MAX` as damaged, so a downgrade loads the last record short enough for it still in the ring (or the defaults).
  They number their records past the short ones only: the scan takes a valid record in the newest unit before the
  other unit's (`ring_downgrade` in `test_settings_log`; review 2026-12-04). Not covered: a unit this build began with
  a long record is ignored by an older build, which numbers below it; back here that unit's stale settings win until
  the ring moves on.
- **Don't lower `SF_MIN_COLS_PAIRS` below 8** (scope: `screenfreq.h`; 2026-11-30): a crossing count under about 4
  columns aliases (a 40 MHz sine at 200 ns/div, 3.1 columns, reads 4-5 columns), and the screen's period overrides the
  counter when they differ, so the wrong value would win. 30 MHz at 200 ns/div (4.2 columns) stays with the counter.

- **CMake adds `-O3` after the toolchain's flags, so a "release `-Os`" in the toolchain file never applied** (scope:
  `cmake/arm-none-eabi.cmake`, `CMakeLists.txt`; 2026-11-30): stage 0 still builds at `-O3` (its hash is the installed
  binary; the loaders went `-Os` with V18, 2026-12-10), the main image at `-Os` since the trimming pass (261,292 to 173,136 B with the loader
  patch); every file `-Os` since 2026-12-10 (the handoff's detach timed by the cycle counter, loader V22; per-function
  `optimize("O3")` dropped: it does not inline across and won back little): see `docs/development.md` "Build". Check an
  optimisation change with `tools/regtrace.py old.elf new.elf` (scope and ui scenarios), `tools/stack_depth.py` and the
  logged `ui: draw` / `status.loops` on the scope.
- **The main image holds slot B's loader only as a patch on slot A's** (scope: `loader_blobs.c`, `loader_update.c`,
  `tools/mkslots.py`): the links differ in about 400 address bytes. Keep `mkslots.py`'s check that the patch rebuilds B;
  `tests/test_loader_update.c` and `test_loader_mgr.c` compare the written slot with B's image byte for byte.
- **Host tests must build warning-free with GCC as well as Apple clang** (scope: `tests/`): CI builds them with
  GCC on Linux, which flags sign comparisons and possible `snprintf` truncation that clang accepts (first CI run,
  2026-11-30). Check before pushing: `cmake -S tests -B <dir> -DCMAKE_C_COMPILER=/opt/homebrew/bin/gcc-16`, build.
- **The full checks run locally before a release** (owner, 2026-11-30; GitHub's check runs the gateware model's and the `full`
  tests too since 2026-12-26): label a new test `full` (in `tests/CMakeLists.txt`) when it is slow, and `dump` as well when it
  needs the dump, or GitHub's check fails on its skip; run `tools/release_check.sh` before tagging a release.

- **newlib-nano's `memset` and `memcpy` are byte loops** (scope: the main image; 2026-11-30): 4 instructions a byte made `gfx_clear` and
  the grid fill about 4 ms of the 6.6 ms first redraw (and why `-O3` on the widgets changed nothing). `fastmem.c` overrides
  `memset` (main image only; built with `-ffreestanding -fno-tree-loop-distribute-patterns`, or GCC turns the loops back into
  a call to itself). `memcpy` is still the byte loop. Find such costs with `tools/drawprof.py` before guessing.
- **A change to code the loaders compile is a loader change: bump `LOADER_VERSION`** (scope: `ui/gfx.c`, `lcd.c`, `fonts.c`,
  `widgets.c`, `usb.c`, `scpi.c`, `uart_*`, `flash*.c`, ...; review 2026-11-30): loader updates are automatic, keep a spare slot
  and a rollback key, so batch such changes into one version rather than fork the code with ifdefs (the `GFX_FAST` and
  `LCD_DMA` forks were dropped in V11). Check `loader_a.bin`'s hash when a change should leave the loaders alone.
- **RAM: check `arm-none-eabi-size` before adding buffers** (scope: all statics). Since the screen is drawn in bands
  (2026-12-03, `frame.c`: a 7,680-byte band instead of the 38,400-byte frame) about 31 KB were free above the stack
  reservation, 9.2 KB in 0.25.0 (the reservation is 4 KB since); the deep read's 8000-byte record is the largest buffer. The history below is from the 38.4 KB frame. Worst stack case by call graph: 1,060 B in main
  (a decode query) plus 352 B for SysTick and one peripheral IRQ (equal priorities, `IRQ_PRIO`: they no longer
  nest; 608 B if they did), so `ld/app.ld` asserts 2 KB stays free (2026-11-30; since C1 the settings paths through the data flash,
  the boot copy and a save, are about 1.1 KB by the frame list (`tools/stack_depth.py` does not follow function pointers),
  still below 2 KB with the 352 B of interrupts; keep them in frames of their own and read records in pieces). The `ram-savings` work (2026-11-30) took static RAM from 61,576
  to 55,496 B, about 7.8 KB above the reservation, with no change on screen or over SCPI: the record buffer
  also holds every long USB reply (screen header and data included), the meter's trend and the second decode
  channel's bits (ownership in `deepread.h`); screens keep a hash of the last drawn view, not a copy; SCPI
  tables are `static const`; lines parse in place in `usb.c`'s `rx_buf`. Later features took most of that back (USART0's SCPI, the
  composite USB, decode results, thermocouple mode: 544 B above the reservation on 2026-11-30); the write trace then left the
  scope's builds (1,016 B, 1,560 B above). The candidates left, with bytes and risk: `docs/internals.md` "Static RAM".
  The deepest chain by `tools/stack_depth.py` is now 1,432 B (Auto Setup's read to `log_printf`) plus 304 B of USB interrupt.
- **A screen's paint runs once per band: keep it pure** (scope: `frame.c`, every paint passed to `frame_send`, `src/ui/`;
  2026-12-03): it draws from the view struct and menu only, starts with `gfx_clear`, changes no state and reads no FPGA
  register, or the bands of one frame disagree. Cost grows with work done before the clip rejects it (the generator's
  64-bit layout arithmetic runs five times); skip what lies outside the band early (`gfx.c` does for glyph rows, text
  lines and lines). `test_ui_bands` compares every preview screen band by band with the whole frame.
- **A screen may have 8,192 colour runs, no more: no dotted fills, no text over patterns** (scope: everything drawn in
  our layer under stock's FPGA; 2026-12-19): past it the panel shows the top of the frame again at the bottom. The dotted
  strips shipped that way to v0.19.0 although a checkerboard had already come back garbled on 2026-12-02: the previews
  looked right, and nobody counted. `ui_preview` counts now; add a new screen or overlay there with its widest texts and
  everything else on. What follows a signal (references, user waves) isn't bounded: `docs/internals.md` "Run limit".
  Our own gateware keeps every pixel; the rule stays while stock's is supported.

- **SCPI over USART0 cost 1,792 B of static RAM** (scope: `uart_scpi.c`, 2026-11-30): the line ring 1,028 B (as the
  loader's), a 512-byte reply buffer (USB's size, so the same replies fit in place) and a 256-byte TX ring; headroom
  above the stack reservation is about 5.9 KB. The ring and the shared `line_rx.c` came from the loader without
  changing its binary (checked: `loader_a.bin` hash identical), so no `LOADER_VERSION` bump. A screenshot over BLE
  (a PNG since 2026-11-30, 2-10 KB) takes under a second and holds USB and screen redraws off meanwhile.
- **Horizontal position: stock's float steps decide the last count** (scope: `timebase.c` `timebase_trigger`,
  `timebase_pan`; 2026-11-30): `f0` is the nominal samples per column (rate x time per column: 2.5 at 500 ns with two
  channels, where `1E` is 3), `f4` its f32 inverse; products go through `volatile` floats so the Cortex-M4's fused
  multiply-add cannot change them; the stopped window start is computed in double and rounded to f32 once (all
  f32 gave 998 where stock gives 999). `tests/hpos_cases.h` is emulated stock, not the scope: regenerate it with
  `tools/gen_hpos_cases.py` only after changing its case lists. 4K isn't modelled (stock halves the rate there).
- **A tap acts on press; a hold or a repeat is a later event from `keyev.c`, and the hold takes back what its tap did**
  (scope: `keyev.c`, `main.c` `key_event`, `scope_keys.c` `sk_hold`, `scope_ui.c` `scope_ui_hold`; owner's OpenOSC key
  scheme, 2026-11-30). `keys.c` reports the key down at every 20 ms scan (so release is seen; it only looked as if it
  could not because `main.c` never used it), and the owner wanted no delay on taps. Hold is 1 s (OpenOSC's), arrows
  repeat after 0.4 s every 80 ms and have no hold. F1 (channel), F2 (channel), F3 (sweep), F4 (cursor line) and Play
  (Run/Stop) change something on their tap, so the hold restores it first. A release needs 30 ms of the key not being
  seen (a missed scan is not one); a press that only woke the dimmed screen is cancelled for hold and repeat. The old
  "same arrow within 0.4 s doubles the step" is replaced by the repeat count (`sk_step`). Untested on the scope (host
  tests only): check with `:SYSTem:KEY F1,1200`, `RIGHT,1000` and the real keys.
- **Auto Setup measures, so it waits and is bounded** (scope: `autoset.c`; owner, 2026-11-30): a round is a change, then
  the window's time twice over (0.3-2.5 s) before max, min and frequency are read, at most 8 rounds and 15 s; it never
  touches positions, coupling, edge or CH2 on/off (but a trigger kind other than Edge, or either edge: it sets Edge, rising, as OpenOSC,
  kept on success, given back with its direction otherwise; provisional, 2026-12-19: chosen for the owner, to confirm),
  makes at most one attenuator change per channel and round and restores V/div, timebase and sweep when cancelled or
  without a signal. Its tests use a model of the measurement registers (periods and span from the timebase's window),
  which is only as good as that model: the FPGA's own counts at slow or fast timebases and in roll mode (100 ms/div and
  slower) are not checked on the scope.
- **The power key's hold ends in the dark, the other shutdowns lit** (scope: `main.c` `power_off`, `powermgr_blank`; owner, 2026-11-30,
  OpenOSC #245): backlight reg `0xAD` = 0 (stock's own value when its backlight timer runs out) once the hold box is full, then the
  settings write; auto off and the battery cut-out keep their "Powering off" / "Battery low" box as a warning. No shutdown is refused
  after that point, so nothing relights. Duty 0 being fully dark is from stock's code, not yet seen on the scope.
- **One progress bar in the firmware** (scope: `ui_progress_bar`, `ui_progress_box` in `src/ui/widgets.c`; owner,
  2026-11-30): the power-off box, Auto Setup and the loader's update box use it, so every progress indication,
  including any new one, must too, with the same look.
- **A new settings field may take spare bytes without a `VERSION` bump** only if older records read it as its
  default (scope: `struct settings`; the horizontal position took the last four, 0 = centre, as `trig_ac` did):
  the layout is byte-identical, so the rule above (a changed layout gives the defaults) is not touched.
- **`usb_clock_init()` leaves USBDPSC bit 2 (RCU_CFG0 bit 31) alone** (scope: `usb.c`), as GD's driver did and
  the library swap kept. Were the bootloader ever to set it, USBD would not get 48 MHz; it hasn't so far.
- **Main image and loader share one USB VID:PID; change them together, with a `LOADER_VERSION` bump** (scope: `usb.h`,
  the flasher's `webusb.ts`, host tools' ID lists; 2026-12-11): a browser's WebUSB grant is per VID:PID, so an update
  that hands over to a loader on other IDs needs a second permission prompt mid-update. The loader only takes new IDs
  when its version rises (an equal one is never rewritten): V24 had OpenOSC's 0483:572A, V25 is back on 1209:0002, and
  a V24 left in the spare slot stays there until a later loader replaces it (the tools no longer look for 0483:572A).
- **Keep `scpi.c` free of `strtod`/`strtol`/`printf`** (scope: `scpi.c`): newlib's `strtod` pulled in its stdio
  syscall stubs and their link warnings (2026-11-29). It parses and formats numbers itself; the host test checks
  both against the host's libc.
- **The trigger level is kept in microvolts, as stock keeps it** (scope: `scope.c`, `cal_trig*`, `oscfmt_level`,
  `scope_set_trigger_uv`; 2026-11-30): a count is 0.4 mV at 10 mV/div, so whole mV lost counts (3 mV asked at 10 mV/div
  is 7 counts and 2.80 mV, which 20 mV/div turns into 3 counts). Stock's level text has three significant digits
  (`0.00mV`, `2.80mV`, `20.0mV`, `480mV`, `1.40V`, `12.0V`), emulated; tests: `test_scpi.c`, `test_scope_vdiv.c levels`.
  Negative levels reply garbage in stock below 1 V (`4295V` for -5 mV): not copied.
- **A sample's count goes by the channel's range, a row of the screen by its V/div** (scope: anything that turns counts, rows or a
  level into volts, `struct scope_channel` `range`/`rec_range` against `uv`; 2026-12-21): since fine V/div the two differ by up to 2.5 times,
  and at a step they are equal, so a wrong choice passes every test at 1-2-5. Test new vertical code at a fine V/div with a position other than 0.
- **The saved trigger level is a count, not mV** (scope: `settings_level.c`, `struct settings` `trig_mv`; 2026-11-30): the
  int16 of mV at the tip overflowed past 10 V and made the whole record invalid at the next boot. It now holds
  `0x4000 + 128 + counts` of the source's V/div (exact, whatever the probe; at a fine V/div of its nearest step, the exact count beside it); older records (|mV| <= 10000, below
  0x4000) still load. `tests/test_settings_level.c` round-trips every probe and range.
- **Keep float steps in `cal.c` as written, and build its host test with `-ffp-contract=off`** (scope: `cal.c`,
  `tests/CMakeLists.txt`, `scope_boot_check.py`): the values must be bit-exact with stock's single-precision
  steps, and a fused multiply-add (clang on arm64 contracts by default) changes the last bit (2026-11-29).
- **The FPGA colours its layer from the palette registers** (scope: `gfx_palette`, `lcd_palette`): the scope
  screen's screenshots showed the CH1 trace in `C2` and the grid in `C7` and `CD`, exact stock values. Keep those,
  and `C3` (likely the CH2 trace), at stock's values; `test_ui` checks them (2026-11-29). Palette and reasons:
  `docs/internals.md` "UI toolkit". Other registers may colour FPGA features not used yet (reference waveforms, XY).
- **`lcd_init()` sends the panel driver's setup at every boot** (scope: `lcd.c`, reg `0xFC`): stock's app sends
  48 register writes to the LCD panel's driver before its first frame (`080410A0`), the bootloader none, so a
  power-up into our images left the panel on its defaults. Seen then: lower contrast and a faint ghost of image
  2's digits that the FPGA read-back didn't show (owner, 2026-11-29; whether the setup cures both is to be
  confirmed by eye). A flash by probe resets only the core, so the panel keeps its earlier setup: power-cycle
  before judging the picture. Details: `docs/re/bringup-notes.md` section 6.
- **Copy stock's per-pass FPGA writes, and test after a power cycle** (scope: `scope_hw_stock.c` `stock_poll`, anything
  stock's loop rewrites; `out/firmware/emu-idle.log`). FPGA registers survive `mcuflash.py`'s core reset, so
  values stock left behind hide missing writes: without D6-D9 a sine read 3-7x its frequency only after a power
  cycle (2026-11-29). ADC0 setup hid the same way.
- **Screen read-back: after `A0` = 1, wait for `A4` to drop before waiting for it to rise** (scope:
  `debug_scpi.c` `shot_read`). Polled at once, `A4` still showed the last load, and five of 40 blocks came back
  as the previous block's pixels; SWD (`fpgashot.py`) is too slow to see this. Also send no LCD frame during a
  shot (2026-11-30).
- **Check screen geometry and stock's read sequences against read-back data, not the code's intent** (scope:
  `scope_screen.h` centre and cursor columns, `deepread.c`, `scope_window`). On 2026-11-30 the screen centre was
  1 px off the FPGA's grid, the deep read's per-block discards dropped samples, and the window start missed
  by 7 columns; the owner's bench script `deepcheck.py` and screenshots over USB settled each in minutes. Menu ops also
  got id 0 for submenu rows, which `op_enabled` refused: give the toolkit's own checks the fake's real rules.
- **A read while running is another acquisition than the drawn one** (scope: `deepread.c`, `decode_scpi.c`, anything
  that matches a record to the screen): every read or stop restarts it, so a signal with several trigger edges lands
  on another edge than the display shows. Check alignment stopped, or with one trigger edge per repeat
  (`docs/internals.md` "Deep read and decode alignment", 2026-11-30).
- **Stock's measurement replies are its screen text converted back** (scope: `oscfmt_measure`): hence 4
  significant digits, a leading space on frequency and times, and times in picoseconds only in stock's us
  display range (0802E608 multiplies the shown number by 1e3/1e6/1e9 for ms/us/ns). Ours are picoseconds
  throughout, which is what `tools/host/hds25s.py` assumes (2026-11-29).

- **A settings ring numbers its records past every header it holds, torn ones included** (scope: `settings_log.c` rings,
  C1; found by the double-cut import test, 2026-11-30): the scan reads only the two units whose first record has the
  highest sequence, so a new record that ties with a torn one's number (the torn header survives a cut) can fall out
  of them and the unit boots with older settings. `tests/test_settings_log.c` `ring_torn_numbers` holds it.
- **The data flash is probed by JEDEC `C8 40 17` and written only after a read-back of the superblock** (scope:
  `dataflash.c`): another ID, an empty bus, a region that is not blank or not ours, or a program that does not read
  back (block protect) writes nothing, and the settings are then not kept; `:DEBug:DFLASH?` shows the state, the
  status registers, the write times and the CRC-32 of the newest record in the ring.
  No SPI timing is measured on the scope yet (`docs/todo.md`, C1 checks).
- **zoyi_gui decodes the screenshot with `QImage::fromData(data, "BMP")`, which rejects a PNG** (scope: `DISP:DATA?`; 2026-11-30,
  checked with PyQt 5.15: a PNG with a BMP hint gives a null image): the app needs a BMP, so `DISP:DATA?` is not built on `DISP:DATA? PNG`'s
  PNG. A 4-bit top-down BMP of the screen (38,518 bytes, rows streamed in blocks of 6) would do it.
- **`fsck_msdos -n` and `diskutil mount readOnly` on a raw image check a synthesised FAT** (scope: `vfat.c`; 2026-11-30): `hdiutil attach
  -imagekey diskimage-class=CRawDiskImage -nomount` on `build-host/vfat-out/full.img`, then those two; the scope is not needed.
- **Check trigger positions with an edge taken at the trigger level, one edge a record** (scope: the owner's bench script `tbcheck.py`,
  `WAV:PRE`, `scope_window`; 2026-12-02): a sine's nearest crossing hides whole periods (the record was 250 samples off
  and passed), and the middle of what the screen shows moves when a slow edge is only partly on it (20 columns at 5 ns/div).
- **The FPGA reads the fine delay `24` as 8 bits** (scope: `record_trigger` in `scope_hw_stock.c`, `cal.c`; 2026-12-02): a negative
  value moves the record's trigger by `24 & 0xFF` samples, and which timebases have it depends on the position and the
  unit's calibration, so a table per timebase fitted at one position fails at others. Fit records against the registers.
- **A record in flash needs a check written in its own program step, after its data** (scope: `mlog.c` rows, and any
  appended record; 2026-12-03): "value first, time last" was not enough, since a cut can tear any bytes of one program
  (the fake chip's scatter model) and a partly programmed time still reads as a plausible one. A CRC word programmed
  second makes a torn row read as torn, so the log ends at its last whole row.
- **Write the buzzer register (FPGA `AB`) = 1 only when it is off** (scope: `beep.c`, any new sound; 2026-12-07, heard on
  the unit): a second 1 while it sounds restarts the sound, so a held tone renewed per meter frame came out as a beep,
  then the tone. `beep_play` skips the write while on. U15 itself is silent in the diode test.
- **Judge an old layout's slot by its own size** (scope: `tools/re/mcuflash.py` `_slot_ok`, `flasher/src/swd/gd32.ts`
  `slotOk`, any future migration image; 2026-12-10): with V3's 32 KB slots the tools' check of a V1 `install.bin` read
  the header at V3's offset inside V1's 48 KB slot and would have called a V1 image unknown. The header is the slice's
  last page, and M3 compiled `slots.c` again with V2's `SLOT_SIZE` rather than copying it (`slots_v2.c`, tag
  `layout-v2-migration`).
- **Where an old slot stops being valid depends on the new loader's size** (scope: any future layout migration; M3's
  `test_migrate`, tag `layout-v2-migration`; 2026-12-10): V3 slot A's header erase kills V2's B' at once, but V2's A' lasts until slot A's image pages reach A''s
  header, 14 KB in: the real 23 KB loader gets there, the tests' 3 KB fake does not. Either way the V2 stage 0 boots
  something (A', or M3 itself), so the tests accept both.
- **A probe may halt the MCU by itself, so hold the watchdog at contact, not at your own halt** (scope: every SWD tool,
  `tools/re/swd_guard.tcl`, `flasher/src/swd/gd32.ts` `contact`; 2026-12-19): yapicoprobe *likely* stops each newly
  detected target and never starts it again; the bootloader's watchdog then switched an HDS242S off 19 s later, in
  read-only sessions that never sent `halt`. Start a core found halted again, but not in an unfinished write.
- **OpenOCD prints a command's output only at top level** (scope: Tcl procs in our OpenOCD scripts; 0.12, 2026-12-19): inside
  `catch` or a proc `mdw` returns its text instead, so a wrapper has to `echo` it.
- **Volts over SCPI are at the probe tip: give the probe factor back before the V/div, the position and the trigger level**
  (scope: every script that borrows settings; 2026-12-19): the other order left CH1 ten times out (100 V/div instead of
  10). `HDS25S.kept(...)` has the order, and reads back what it set.
- **A vector check doesn't tell where an image is linked** (scope: anything that starts or sends an image, `update.c` `linked_here`, `oscupdate.py`; 2026-12-24): two boards' images lie 2 KB
  apart, so an image linked for one, written at the other's address, still has a stack in RAM and a reset handler inside the image, and passes. Ask for a positive tag naming the address
  (`struct app_tag`); accept a missing one only where the untagged images belong.
- **On a read-protected GD32F303 the flash size (`0x1FFFF7E0`) faults as the flash does; `FMC_OBSTAT` and the device ID read** (scope: anything that identifies the MCU over SWD; issue #15, 2026-12-28):
  the size, asked first, ended the tools with a read error in place of the refusal. The fakes fault there too now.
- **`tools/re/swd_guard.tcl` must work when sourced alone** (scope: that script; 2026-12-24): `docs/hardware/README.md` uses it without our tools, and a variable only they set stopped `let_go` with the
  core still halted. New settings get a default in the script and a case in `test_swd_guard.py` `GuardAlone`.
