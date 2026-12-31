# OpenOSC and FreeHDS: UI and commands compared

OpenOSC is the open firmware of the ZT703S/ZT706S (bve/OpenOSC, GPL-3.0). Goal (owner): follow its UI and its SCPI command
set as closely as our hardware allows; OpenOSC's command set is our only dialect. Part 1 compares the UI and keys,
part 2 every command. Written 2026-11-30 from OpenOSC's sources, docs, wiki and screenshots (read, not copied) and ours;
merged from two files on 2026-12-01. Statements marked **(guess)** are not checked against code or the scope. Our commands
are in [scpi.md](scpi.md).

Part 1 **read at:** OpenOSC main `83af8b8` (2026-11-30 13:51 UTC, after release v0.22.10). Since then OpenOSC keeps one fixed menu
structure (#201) and shipped 20:1 and 200:1 probe presets (our owner decision stands).
Part 2 **Read at:** OpenOSC main `2ada125` (2026-11-30 23:01 UTC, "Add the OpenOSC Upstar badge", release v0.22.13, highest issue/PR
number #250), wiki `d96b22b` (2026-11-30 22:38 UTC). Full hashes: `2ada12550e5ab25838b4df0f14e29ecc9b02e5d8` and
`d96b22b28a8df2dc611f748c04a25231db0ce7b5`. Later commits are reviewed daily by the owner's `upstream-pr` job: one
PR per day, its review kept as [upstream/](upstream/)`<date>-openosc.md`; a merged PR is taken in, a closed one dropped.
What to port: [upstream/porting.md](upstream/porting.md). Before the PRs, the server's reports were taken in by hand:
2026-12-03 covered `189f140` to `f0690ae` (OpenOSC 0.23.3): `SYST:SET`, `<menu>:CONT`,
`ANAL:ACT`, `SYST:CAL:ZERO|ABOR|STAT?`, the fuller `SYST:CAP?`, the Mode tap and hold, no battery cut-out while charging;
then 2026-12-04, `f0690ae` to `1c4cbbd` (OpenOSC 0.23.9): the meter's voltage warning and its `SYST:DMM:CONT` rows, held
arrows on the Scale card at 500 ms, `SYST:SET` `scope.keys.keep_offset` and `generator.reference_output` (fixed `true`
here). Not taken then: `SYST:WIRE:RSSI?` (the bridge stayed transparent; taken 2026-12-06, the BLE level from the bridge). PR #1 (2026-12-05, from `1c4cbbd`) was the first.

Licence: OpenOSC is GPL-3.0, and so is this repo (chosen so OpenOSC code can be reused, with notices kept); descriptions
here are our own words. Effort: S = under a day, M = a few days, L = a week or more. Priority (part 1): P1 = do first,
P2 = next, P3 = later, P4 = optional or probably never.

## Part 1: UI and keys

### Status

The study was written before the key work; the tables below describe "Ours" as it was then. **Built and merged
2026-11-30** (current behaviour: [user-guide.md](user-guide.md)): the arrow modes with cards (F1 Scale, F2 Position,
F3 Trigger, F4 Analyze/Cursor), the key event layer (hold, repeat, release) and `:SYSTem:KEY`, long-press actions,
Auto Setup on AUTO, System = Settings, the horizontal position, the shared progress bar. These are top-10 items 1, 2
and 5 and most of 6; item 3 (per-channel readouts) is not built, 9 in part (the table view, Decode > View, 2026-12-03; no split view or decoder cards), 4 (meter panel) is done as Settings with a Meter page (System on the meter), 8 in part (auto hold, the jack hint, trend span on Left/Right), 10 in part (battery percent in the header), 7 in part ("Run first" and similar toasts).

### Decided already (not up for change here)

- **Scope arrow-key modes from OpenOSC** (built): F1 Scale (Up/Down V/div, Left/Right time/div), F2 Position (Up/Down
  channel zero, Left/Right pan), F3 Trigger (Up/Down level, Left/Right pretrigger). Parts of OpenOSC's design that go
  with it: press the same F-key again to switch channel (F1, F2) or cycle Auto/Normal/Single (F3), cards that show
  what the arrows do, F4 Analyze/Cursor, long-press actions.
- **Meter**: big reading is the default view; F1-F4 are OpenOSC's groups (owner, 2026-12-05): V, Res/Cap, A, mV or mA.
  OpenOSC's CH1/2 for the trend was replaced: HOR changes between the big and the trend view, Up/Down step the range,
  Left/Right set the trend's span in its view (owner, 2026-12-29; Down/Up were the trend's from 2026-12-03); the key hint line is gone.

### Top 10 changes to make first

| # | Change | Effort | Priority | Why |
|---|---|---|---|---|
| 1 | **Key event layer**: short press, hold (1 s), repeat (after 0.4 s, every 80 ms), power-hold progress bar; `:SYSTem:KEY <name>[,<ms>]` for scripts | S | P1 | Enabler for most items below; our keys have no hold or repeat today (the 0.4 s double-step is a workaround) |
| 2 | **Scope cards and long-press actions** that go with the decided arrow modes: card text "Scale CH1 / 2V 20us", "Position / CH1 DC x1", "Trigger / CH1 AUTO", "Analyze"; hold F1 probe, hold F2 home view, hold F3 level 50 % (and pretrigger 50 %), F4 steps the cursor line | M | P1 | Same design, same muscle memory; coordinate with the other agent (see "Knock-on effects") |
| 3 | **Per-channel measurement readouts** (two per channel, channel-coloured, in the footer row) instead of the overlay panel that hides the trace | M | P1 | OpenOSC's most visible scope idea; our footer goes free once V/div moves to the F1 card |
| 4 | **Meter panel and a way to Settings from the meter**: Range Auto/Manual, Statistics, Bar, Display, Hold, Reset statistics, plus brightness/auto-off | M | P1 | Today the meter has no menu and its System key only toggles a debug line, so brightness and auto-off are reachable only from the scope |
| 5 | **Auto Setup on AUTO** (tap starts, tap cancels) and move the generator output toggle elsewhere | M-L | P2 | Handheld users expect it; OpenOSC Quick profile; needs the owner's decision on the Auto key (it is the generator toggle now) |
| 6 | **Contextual panels** (the panel of the selected control) with our dedicated keys as shortcuts, System = Settings | M | P2 | OpenOSC's structure (5-12 row panels) is shorter than our 10-entry tree; needs an owner decision on key roles |
| 7 | **"Action unavailable" and usage toasts** that say why a key did nothing (Position while stopped, current path, decode needs Run...) | S | P2 | We have many muted or limited features; silent keys read as bugs |
| 8 | **Meter extras**: HOLD modes (Manual, Delayed, Stable, Auto), mAh charge counter in DC current, jack hint (`COM+V`, `COM+mA`), trend span on Up/Down | S-M | P2 | All MCU-side, no hardware limit; the charge counter fits the owner's battery work |
| 9 | **Decoder table and split view**, F1-F4 decoder cards (Proto, View, Jump, Scope), UART format rows (data bits, parity, stop, idle) | M | P2 | A table needs no alignment with the trace, which fixes the running-mode mismatch we documented |
| 10 | **Settings additions**: battery display Icon/Volts/Percent, battery gain and offset trim, idle backlight level, uptime in the header | S | P3 | Our battery reading is unverified and runs about 0.1 V high; volts display and a trim make that visible and fixable |

Next after these (in the tables): colour schemes (High contrast, Daylight, Amber) by palette swap; generator
frequency steps on the 1-2-...-9 grid and a Hz/kHz/MHz unit key; Mode hold for scope/generator; Bode first as a
host tool; X-Y and MATH only as MCU-drawn full-screen views, later; no FFT on the scope (owner 2026-12-17).

### Hardware limits that decide what can be adopted

| Limit | Effect on the UI |
|---|---|
| Stock FPGA bitstream draws graticule and trace (x 10-311, y 19-220) | We cannot restyle the grid, add persistence, density, glow, square grid or X-Y drawing; the MCU can only overlay opaque pixels (non-zero values) |
| 4 bits per pixel, 13 usable colours; the same palette registers colour the FPGA trace and grid | Themes are palette swaps only (cheap); no anti-aliased fonts, no per-element RGB themes with 13+ colours |
| 8K record (4000 or 8000 points), deep read stops/restarts the acquisition | No 64K-512K record choice, no Zoom & Pan beyond the FPGA's own window (research item), MATH/decode only on stopped or short reads |
| Measurements come from FPGA registers (12 items per channel) | Footer readouts are possible; OpenOSC's computed items (duty, pulse count, AC RMS) and counter are not, unless computed from the 8K read |
| Edge trigger only under stock's gateware (its trigger word) | No Pulse width, Runt, Rise/fall, Video trigger types there, no noise-reject row (already removed, stock has none); under our gateware ([gateware-firmware.md](gateware-firmware.md#trigger-kinds-and-holdoff)) pulse, runt, slope, window, timeout, Nth edge and holdoff, no video |
| Keys: 18 plus power | Key layer built 2026-11-30 (hold, repeat, release); the power-hold progress bar is the shared progress box |
| Generator through FPGA, 1 Hz-10 MHz, amplitude and offset set | No on-device AWG editor, Level profiles or DAC-code rows (the host's tables over SCPI are built, F8); amplitude and offset rows stay |
| Meter chip U15: commands step range upward (0x03), no per-key group model | Range Down is "step until the frames show it" (as `RANG` does); current stays a deliberate two-press |
| No file system we may use (`1:` is off limits) | No on-device CSV, screenshots, sessions, waveform files, theme JSON, AWG files; use USB/BLE and host tools |
| RAM about 31 KB above the stack reservation since the bands (2026-12-03; 0.6 KB before) | Table views and decode lists may have buffers of their own; still check `arm-none-eabi-size` |

### Keypad mapping

OpenOSC has 13 keys: F1-F4, MENU, Up/Down/Left/Right, MODE, HOLD/SAVE, AUTO/RANGE, REL (power on hold). We have 18
plus power, so five of ours have no OpenOSC counterpart.

| OpenOSC key (short / hold) | Our nearest key | Notes |
|---|---|---|
| F1-F4 | F1-F4 | Scope: Scale, Position, Trigger, Analyze/Cursor. Meter: function groups. Generator: Wave, Frequency, Params, Output. Holds need item 1 |
| MENU (panel of the selected control / Settings) | System (and Measure) | Our System opens the whole tree today. See item 6 |
| Arrows (repeat 0.4 s, then 80 ms) | Arrows | Repeat needs item 1 |
| MODE (cycle; hold 1 s: scope <-> generator) | Mode | Same cycle already; hold needs item 1 |
| HOLD/SAVE (scope Run/Stop, meter Hold, generator output; hold: screenshot) | Play/Pause (and Save) | Ours: Play/Pause = Run/Stop, meter Hold, generator output. Save takes a screenshot into the scope's data flash (20 PNGs, 2026-11-30), on any screen |
| AUTO/RANGE (scope Auto Setup or Zoom&Pan hold; meter range step, hold: autorange) | Auto (scope/generator), Measure (meter range step), Auto (meter autorange) | Our Auto is the generator toggle on the scope today |
| REL (scope footer pages, meter REL; hold: power) | Trig on the meter (REL); Power | No footer pages needed if readouts fit (item 3) |
| none | CH1/2 | Scope: CH2 on/off today; meter: none (the trend is on HOR, 2026-12-29) |
| none | HOR | Scope: next timebase today (duplicates F1 Left/Right once Scale mode exists); meter: current guard (decided) |
| none | Trig | Scope: edge toggle today; meter: REL |
| none | Back | Scope: cursor select today; menus: leave. With F4 cycling the cursor line, Back is free again |
| none | Measure | Scope: measurement menu; meter: range step |
| none | Save | Screenshot (PNG) into the data flash, on every screen |

### Per-area comparison

#### 1. Scope screen layout

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Status bar | Left pill with run state in colour (TRIG'D green, AUTO amber, STOP/HOLD/SINGLE red); trigger summary (edge icon, channel number, level); fps or sample rate (optional); record-memory bar with trigger position; USB; battery. 20 px | One state pill (`AUTO`/`TRIG` green, `WAIT` orange, `STOP` red), trigger summary, sample rate, record map (window and trigger, no size caption: always 8000), `B`, `U`, `G` (room kept for all three), battery percent and icon (2026-12-06). 20 px | Yes, all MCU | Keep ours; it already follows closely. Optionally fold the trigger state into the pill (TRIG'D/AUTO/WAIT/STOP) to free about 40 px | S | P4 |
| Record bar | Shows how much of the memory budget this capture uses and where the trigger sits | None; record is a fixed 8K | Fixed record, so little to show | Skip | - | P4 |
| Plot area | Own renderer, full control of grid (full/major/axes/none, brightness), square grid | FPGA grid and trace, MCU overlays only | No | Keep ours (hardware) | - | - |
| Channel readouts | Per channel, two measurements in a channel-coloured strip under the status bar (frequency and Vpp by default; REL cycles pages to 3-4) | See-through strip along the grid's bottom (up to 8 items in even columns; Source Both a strip per channel), the trace showing through; V/div, coupling, probe per channel in the top bar (2026-12-04) | Yes: FPGA registers for each channel, refreshed at 2 Hz (reading both channels doubles the reads, **guess**: cheap) | Adapt: put two readouts per channel in our footer row (x 0-159 CH1, 160-319 CH2, 7x13 font fits about 22 chars per channel), channel-coloured; drop the overlay box; show V/div on the F1 card instead. Measure key keeps choosing the items | M | P1 |
| Soft keys | Four two-line cards at the bottom: title and value (`Scale CH1` / `2V 20us`), selected card outlined and tinted with the channel colour; in menus the cards show what the key does now | One-line keys as the footer, values alone (timebase, trigger point, edge and level; channels in the top bar, 2026-12-04); menus use two-line 30 px cards over the footer | Yes (cards are overlay pixels). A 30 px card from y 210 covers only the grid's bottom 10 px | Adapt: keep our strip height but use OpenOSC's card semantics (title + value, selected state, channel tint); consider two-line cards if the footer readouts move into them; reopened 2026-12-05 in [ui-look.md](ui-look.md) | M | P1 (with decided arrow modes) |
| Cursors readout | Small strip at the plot's bottom left: `dT 500ns 1/dT 2MHz`; markers labelled A, B (a, b for level) | Strip above the measurements with T1 or T2 (from the trigger), dT, 1/dT, V1, V2, dV; markers tagged T1, T2, V1, V2 (2026-12-04) | Yes | Keep ours (more information); adopt A/B labels only if wanted | S | P4 |
| Fonts | IBM Plex Sans (proportional, antialiased) 11-24 px, mono and 7-segment faces for digits | X11 misc-fixed 6x10, 7x13 bold, own 36x64 seven-segment | 4 bpp: no antialiasing | Superseded 2026-12-05: Plex at 1 bit looks almost the same at 12 px ([ui-look.md](ui-look.md)) | - | - |
| Frame rate counter | Optional "Top bar counter" (Off, FPS, Sample rate) | Sample rate shown always | Yes | Keep ours | - | - |
| Battery in status bar | Icon with 5 bars, optional volts or percent, red when low, `+` when charging | Icon, green, yellow under 40 %, red under 3.80 V; percent on the scope and meter | Charging detection unknown (VBUS sense not checked, **guess**) | Adopt the Icon/Volts/Percent choice (item 10); charging mark only if VBUS can be read | S | P3 |

#### 2. Scope keys and menus

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| F1 Scale | Select; Up/Down V/div, Left/Right time/div (1-2-5); again: other channel; hold: Probe picker | F1 opens Channel 1 menu; Left/Right CH1 V/div directly; HOR next timebase (wrapping) | Yes; V/div 10 mV-10 V (the attenuator relay is pulsed as stock does); timebase 35 steps | **Decided.** Note the limits on the card, hold F1 = probe picker (needs item 1) | S | P1 |
| F2 Position | Select; Up/Down channel zero, Left/Right pan; again: other channel; hold: Home view (centre zeros, reset zoom/pan) or Reset zoom & pan (setting) | F2 opens Channel 2 menu; position only in the menu, only while running | Position works only while running (stopped display shift `6E`/`6F` not decoded); pan = horizontal position, stock model in `horizontal-position.md` | **Decided.** Pan while stopped is not possible yet: say so with an "unavailable" toast; hold F2 = zero both positions (S) | S-M | P1 |
| F3 Trigger | Select; again: cycle Auto, Normal, Single; Up/Down level (steps double up to 8x when held); Left/Right pretrigger 1 % (5 % held); hold: level to signal midpoint and pretrigger 50 % | F3 opens Trigger menu; Up/Down level 0.2 div; Trig key toggles edge | Sweep modes yes; level midpoint from (max + min) / 2 of the FPGA readings (yes); pretrigger = stock horizontal position, only known at 1 ms/div so far | **Decided** for the mode; adopt midpoint (S). Pretrigger waits on the horizontal-position work (M) | S + M | P1 / P2 |
| F4 Analyze / Cursor | Analyze menu when cursors are off; with cursors on, tap steps A, B, a, b; hold: configurable panel (default Cursor settings) | F4 Gen menu; cursors move with arrows and Back selects 1/2/both | Yes | Adopt: F4 = Analyze/Cursor and tap steps the cursor line; arrows move it; frees Back. Generator reachable by Mode or menu | S | P1 |
| Run/Stop | HOLD key | Play/Pause | Yes | Same | - | - |
| AUTO key | Quick: tap = Auto Setup (tap again cancels), hold 2 s = Zoom & Pan; Classic: tap = reset pan, hold = Auto Setup (setting) | Generator output on/off | Auto Setup is MCU logic (steps V/div and time/div from Vpp and frequency); limited by the V/div range | Adopt Auto Setup on a tap (see item 5), generator toggle moves to Generator screen/F-card and a menu item. Owner decision needed | M-L | P2 |
| Zoom & Pan | Hold AUTO; Up/Down zoom, Left/Right pan on the held record | None | Likely via the FPGA window registers on a stopped record (our decode work shows the window arithmetic), but stock's stopped redraw is unproven (**guess**) | Research first; do not promise | L | P3 |
| Menu structure | MENU opens the panel of the selected control (Channel from Scale/Position, Trigger from F3, Analyze from Cursor); panels have 5-12 rows with pages; hold MENU = Settings | System opens one tree: Channel 1, 2, Timebase, Trigger, Acquire, Measure, Decode, Generator, Display, System (10 entries) | Yes | Adapt: System = Settings (Display, Power, Calibration, About); Measure, Trig, HOR, CH1/2 and the cards open their own panel; keep the tree reachable from Settings or hold System. Owner decision (stock's per-key menus may be the reference) | M | P2 |
| Menu look | Title with page counter, rows name left/value right, selected row outlined, popup list with current value marked `<`, F4 Back card | Title or breadcrumb with `n/10`, rows name/value, selected row blue with orange bar, card keys Open/Back/Edit | Yes | Already follows; adopt the `<` current marker in choice lists if ours lacks it | S | P4 |
| Menu keys | MENU or Right opens/steps; F4 or Left goes back (setting "Left key in menus": Back or Step); list choice applies at once; numbers apply on MENU | Right/F1 opens/steps, Left/F2 steps back, Back/F4 leaves; changes apply as made | Yes | Keep ours; no need for a Left-key setting | - | - |
| Number editing | Left/Right (and Up/Down) step the value; MENU keeps, F4 restores | Digit editor: Left/Right pick digit, Up/Down change, F2 sign, F1 apply, Back restores | Yes | Keep ours (better over wide ranges) | - | - |
| Timebase/V-div display | On the Scale card; status bar has no `H` | `H` in status bar and V/div in footer | Yes | Move V/div to the card with item 3; keep `H` | S | P1 |
| Probe | 1:1, 10:1, 50:1, 100:1, 500:1, 1000:1, 10000:1 (`X10K`), hold F1 | 1X, 10X, 100X (software, as stock) | Software only | Add 50, 500, 1000, 10000 (S); hold F1 | S | P3 |
| Channel on/off | Channel panel (Enabled) | CH1/2 key toggles CH2 | Yes | Keep the key, also add Enabled to the panel | S | P3 |
| Pan direction, Swap CH1/CH2, shortcut settings | Settings > Display rows | None | Yes | Skip until arrow modes exist; add Pan direction if users ask | S | P4 |
| Interleave, run profiles, record memory | Performance page | Not applicable | No | Skip | - | - |

#### 3. Measurements and cursors

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Items | Frequency, period, Vpp, RMS, AC RMS, mean, min, max, duty, pulse count, hardware counter, amplitude/top/bottom, 4 per channel, "screen" or "full record" | Freq, Period, Pk-pk, Max, Min, Mean, RMS, Rise, Fall (live); Span, Counter, Duty muted | FPGA registers give the live set | Keep ours; unmute Duty if the registers have it (check) | S | P3 |
| Item selection | Analyze > Measurements: CH1 readout 1-4, CH2 readout 1-4 | Measure menu: source channel, item toggles | Yes | Adapt to two items per channel (item 3) | S | P1 |
| Time/level cursors | Time A/B, level a/b, F4 steps lines, arrows move, double step on hold, readout strip | Time 1/2, voltage 1/2, arrows move 1 px, doubling within 0.4 s, Back selects | Yes | Adopt F4-step and key repeat (items 1 and 2); keep our readout | S | P1 |
| Frequency counter overlay | Hardware counter with averaging and timed edges | Not used | HDS25S has FPGA frequency register only (counter register meaning **unknown**) | Skip | - | P4 |
| Auto-scaling of readout units | Unit prefix changes only after a clear change of the value | Plain formatting | Yes | Adopt: hysteresis on prefix changes (flicker fix) | S | P3 |

#### 4. Trigger UI

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Mode cycle | F3 again: Auto, Normal, Single; the menu's words on the card (`CH1 Auto`); held record: staged for next Run | Trigger menu Sweep row (Auto/Normal/Single); toast on Trig edge | Yes | Adopt via F3 (decided arrow mode) | S | P1 |
| Types | Edge, Pulse width, Runt, Rise/fall, Video | Edge under stock's gateware; under ours also Pulse, Runt, Slope, Window, Timeout, Nth edge, UART (2026-12-23; no Video) | Stock's trigger word unknown beyond edge (**guess**: no); ours qualifies in the gateware | Done under our gateware (2026-12-19) | - | - |
| Level | Up/Down with acceleration; limit pulses the arrow, warning triangle; `(min)`/`(max)` in menu | Up/Down 0.2 div, clamp +-4 div | Yes | Adopt acceleration (item 1) and a limit hint (S) | S | P2 |
| Set level to 50 % | Hold F3 and menu action | None | Midpoint from FPGA max/min (**guess**: good enough when a signal is present) | Adopt | S | P2 |
| Pretrigger / centre trigger | Left/Right on card, Center trigger action | Horizontal position muted ("known only at 1 ms/div") | Depends on `horizontal-position.md` work | Adopt when the position model is done | M | P2 |
| Source, edge, coupling | In the trigger panel | Menu rows Source, Edge, Coupling (DC/AC) | Yes | Same; keep | - | - |
| Noise reject | Row, on by default | Under our gateware, off by default (2026-12-20); stock has none | No | Done | - | - |
| Trigger marker | Arrow at the right edge, mark on top edge | Same (T at right, triangle top, both in the trigger source's colour) | Yes | Same | - | - |

#### 5. Decode UI

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Entry | Analyze > Decoder (Protocol, View, Update, line-specific rows) | System > Decode (Protocol, Source, Baud) | Yes | Move under the new Analyze (F4) with item 6 | S | P2 |
| Protocols | UART, RS-232, RS-485, I2C, SPI, LIN, CAN, CAN FD, DMX512 | UART, I2C, SPI, RS-232, RS-485, LIN, CAN, CAN FD, Modbus RTU, 1-Wire, MDIO, IR, WS2812 | 8K record: UART/I2C/SPI fit (RS-232, UART inverted, RS-485 on CH1 - CH2, LIN, CAN, CAN FD, Modbus RTU, 1-Wire, MDIO, IR and WS2812 done 2026-12-10); DMX512 packets too long for 8K at its rate (**guess**) | Add RS-232 (idle polarity row exists in SCPI), LIN and CAN later | S, M | P3 |
| UART format | Data bits 5-9, parity none/even/odd/mark/space, stop 1/1.5/2, bit order, idle level, autobaud button | Baud (Auto or fixed) in menu; format and polarity only over SCPI | Yes | Add the rows to the menu | S | P2 |
| Views | Wave + annotations, Split (wave over table), Decoder only (table with `t,us ID DATA ST`, cov %, event count, age) | Strip of boxes above the soft keys; running: frames listed in order from the left (not aligned to the trace) | Table and detail are MCU text over the opaque plot area; Split likely feasible by moving the channel position to the top half (**guess**) | Adopt a table view first (no alignment needed, works running), then Split | M | P2 |
| Cards while decoding | F1 Proto, F2 View, F3 Jump (to event on the held record), F4 Scope | The usual scope cards | Yes | Adopt for the decoder screen only | S | P2 |
| Event detail | MENU on a row shows the event's full detail | None | Yes | Adopt after the table | S | P3 |
| Export | Save CSV to flash drive | `DEC:DATA?` (CSV) over SCPI | No storage | Keep SCPI/host | - | - |
| Status | `cov100% 9ev age3s`, "rate? MENU" hint | Tag `UART 9600` or reason; `CAL` flag | Yes | Adopt coverage and age text in the table header | S | P3 |

#### 6. Meter screen

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Top bar | Pill `LIVE`/`HOLD`/`REC`, fps, USB, battery | Pill with function (`DC V`), `AUTO`/`MANUAL`, `HOLD`, `REL`, link state, USB, battery % | Yes | Keep (the function pill is useful); optional state pill for consistency with the scope | S | P4 |
| Function selection | F1 voltage group (DC/AC per press), F2 Ω/continuity/diode/capacitance, F3 current group, F4 mV/mA/Type K; each card shows its whole group with the current member highlighted | The same groups since 2026-12-05 (no Type K; Hz after AC V); cards: the unit over the active member or the group | Chip supports all; current only from F3 or F4-in-current (safety rule) | **Done** (owner, 2026-12-05) | S | P3 |
| Reading size | Large (default) unit above digits, 72/80 px when bar and statistics are off; Normal layout available | Big view default: digits across the width at one height for every reading (about 110 px, width 0.8 of the height zoom, 0.7 for a reading too wide for that; a 5-digit reading's leading 1 a narrow half digit), the unit with its prefix at 2x under their right end, above the Min/Avg/Max row (2026-12-26; at that row's right before); trend view on Down (70 px digits) | Yes | Already aligned: same idea as their large layout | - | - |
| Jack hint | `COM+V`, `COM+mA` beside the reading | Current: red status bar, `CURRENT` and the jack (`A jack`, `mA jack`) in the state row; none otherwise | Yes | Adopt a small jack hint (S); keep the band | S | P2 |
| Range line | `Range 2.5V` (limit in the function's unit), AC frequency, `AUTO`/`MANUAL` | Range label after `AUTO`/`MANUAL` in the status bar (no function row since 2026-12-03) | AC frequency: U15 measures it after `05` (AC Hz on F2, confirmed on the unit 2026-12-01) | Done | - | S | P4 |
| Ranges | Up/Down change manual range; AUTO/RANGE short = manual then next; hold 2 s = autorange | Measure = range step (command 0x03), Auto = autorange | Chip steps upward only; Down = repeated steps (as `RANG` does) | Adopt Up = same as Measure; Down only if the wrap cost is acceptable (up to 5 steps, 500 ms each); keep keys | S | P3 |
| Hold | Manual, Delayed (countdown), Stable, Auto (re-arming); settings in panel | Manual only (Play/Pause), freezes trend | MCU-only (statistics exist) | Adopt all four modes with a Hold page in the meter panel (item 8) | M | P2 |
| REL | REL key toggles | Trig toggles | Yes | Same | - | - |
| Statistics | MIN/MAX/AVG with units, reset action, accumulates through OL and range changes, Statistics display (large digits + stats) | Min, Avg, Max in the reading's unit and decimals, at fixed places; Back clears them and the trend; a range chosen by hand restarts them, autorange keeps them | Yes | Keep; add Reset to the meter panel | S | P2 |
| Bar graph | Scale numbers aligned to the active range, units optional | None: removed 2026-12-03 (owner: U15 converts about twice a second, so a bar is no faster than the digits) | Yes | Skip | S | P2 |
| Trend | Span selectable with Up/Down; session log to file | 60 s fixed, autoscaled, OL marks | Span yes; files no | Adopt span steps (60 s, 5 min, 30 min within RAM, **guess**: trend buffer is borrowed from the record buffer) | S | P3 |
| Analog dial view | Dial with ticks, selectable by Left/Right | None | MCU drawing | Optional; only if the owner wants it | M | P4 |
| Charge counter | mAh in DC mA/A, signed, pauses over gaps over 2 s | None | Yes | Adopt (integrate readings) | S | P2 |
| Type K | Junction source, units | F1 group: DC V, DC mV, °C (types K, J, T, E; junction from the MCU sensor plus an offset, or fixed; normal and high-resolution views; °C or °F) | Yes | Built 2026-11-30 (`user-guide.md`, "Thermocouple mode") | - | - |
| Logging | CSV to storage, session log | None on device | No storage | Host side: `hds.py dmm` streams already | - | - |
| Menu | MENU opens a panel (Range, Display, Appearance, Layout, Statistics, Bar, Relative, Hold, Logging, Serial) | None; System = debug line | Yes | Adopt a small panel (item 4); move the debug line into it | M | P1 |
| Reading states | `LIVE`, `NO VALUE`, `OVERLOAD`, `INVALID`, `NO DATA/STALE` | `STARTING`, `STALLED`, `NO LINK` (nothing while up), `OL` | Yes | Keep | - | - |

#### 7. Generator screen

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Layout | Big `SET FREQUENCY 1.00000 kHz`, `Applied` actual frequency, preview, hardware note; arrangeable blocks | Preview first (two periods, scaled to the signal, High/Low/Period, the open-circuit amplitude at 50 ohm), then rows Shape, Frequency, Amplitude, Offset, Output | Our generator has amplitude and offset, so rows are needed | Keep rows; adopt "Applied" only if the set and actual frequency differ (**guess**: check at high frequency) | S | P4 |
| Cards | F1 Wave, F2 Frequency, F3 Params, F4 Output | F1 Shape (next), F2 Freq edit, F3 Ampl edit, F4 Output | Yes | Adopt names (Wave, Frequency, Params, Output) and F3 = Params panel (duty/symmetry, offset); small change | S | P3 |
| Frequency steps | Left/Right step on the 1-2-...-9 x 10^n grid; Up/Down duty or amplitude | Left/Right change shape, Up/Down select row; digit editor on Right | Yes | Adapt: Left/Right on the Frequency row steps the decade grid (reversible); keep row selection | S | P3 |
| Frequency editor | Digit by digit, F2 cycles Hz/kHz/MHz, MENU applies | Digit editor, F2 sign | Range 1 Hz-10 MHz: unit key is helpful | Adopt the unit key (S) | S | P3 |
| Output | F4 or HOLD; output off at start (option: restore) | F4, Play/Pause or Auto; always off at start | Yes | Keep (output-off rule is ours, owner safety) | - | - |
| Background running | Keeps running while scope/meter shown, `GEN` note on scope | Same, `GEN` in status bar | Yes | Same | - | - |
| Probe compensation square | While output is OFF, scope screen drives 1 kHz square | Not needed | The HDS25S has its own compensation terminal: 3.3 V, 1 kHz square, always on, independent of the generator (checked 2026-12-02, after power-on and with the generator at other settings) | Skip | - | - |
| AWG, layout editor | CSV or SCPI tables, block order | SCPI tables only (F8, 2026-12-11) | No storage for CSV files | SCPI built; no editor | - | P4 |

#### 8. Settings and system menu

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Entry | Hold MENU (works on every screen); header shows `Up HH:MM:SS` | System > System page inside scope menu only | Yes | Hold System (item 1) opens Settings from any screen; add uptime | S | P1 |
| Display | Brightness, top bar counter, battery display, clock indicator, pan direction, left key, swap channels, scope shortcuts, tooltips, menu contrast, appearance | Brightness (1-10) | Yes | Add battery display and menu contrast (palette) first | S | P3 |
| Power | Backlight timeout, idle level, auto power off, wake on measurement, power-off hold (1/1.5/2 s), generator at startup, battery gain and offset | Dim after (Never/30 s/1/5 min, duty 60), Auto off (Never/10/30/60 min), Power key hold | Yes; wake on measurement is MCU logic | Add idle level and battery trim (item 10). Skip wake on measurement unless wanted (S, P4) | S | P3 |
| Calibration | Zero (hardware PWM and software), gain wizard, interleave | None; unit's own record used read-only | Calibration writes forbidden (never touch `0x0807D000-0x0807FFFF`) | Skip, host tools only | - | - |
| About/Storage/Restore | About, storage, restore settings (asks first) | About (box), restore defaults asks first | Yes | Same | - | - |
| Language | English, Chinese, Russian, Spanish with font packs | English | Flash budget, font packs need storage | Skip | - | P4 |
| Files and USB | USB controller Enabled/Disabled/Auto, Remote lock, screenshots, waveforms | USB always on | USB mode choice likely possible; files no | Optional: USB Remote lock to stop keys during scripts (our `:KEY` already works) | S | P4 |

#### 9. Colours, themes, fonts

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Schemes | Current, High contrast, Daylight, Amber, custom RGB per element, theme JSON; separate Multimeter looks (Custom, Hybrid) | One palette (13 colours), FPGA trace and grid colours kept at stock | Palette registers `C0`-`CC` also recolour the FPGA layer; schemes are a table swap | Adopt High contrast, Daylight and Amber as built-in palettes in Display (apply live). No JSON | S | P3 |
| Menu contrast | Theme or High contrast (black, white text) | Not offered | Palette | Fold into the High contrast scheme | S | P3 |
| Per-channel colour | CH1 yellow, CH2 cyan, MATH green, cursor orange/pink, generator orange | CH1 yellow, CH2 light blue, cursors pink, accent orange | Same | Same look; keep | - | - |
| Trace brightness, density, persistence, glow | Per-channel brightness, colour-graded density, persistence (250 ms to 10 s, infinite) | Under our gateware, infinite persistence of the highest and lowest level (Off, Infinite) since 2026-12-20; none under stock's | Stock's FPGA draws the trace; a fading one needs about 30 ERAM9K in ours | Skip the rest | - | - |
| Meter digit faces | Seven-segment, IBM, mono, numeric, 52-80 px | Own 36x64 seven-segment (big view 1.9x tall) | Yes | Keep | - | - |

#### 10. Toasts, dialogs, notices

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Notice model | Tooltips by kind: Done, Unavailable, Usage, Progress, Advisory, Critical; each switchable except Critical; text says what happened or why not | One toast (1.5 s) for what the screen doesn't show (limits, refusals, results; owner 2026-12-05: none for a value on screen); message box for About; power-off box; low-battery toast and box | Yes | Adopt "Unavailable" and "Usage" messages (item 7); skip the per-kind settings | S | P2 |
| Hold progress | Bar that starts at 0.5 s and fills to the power-off hold time; release cancels | Power key held 1-2 s then a box | Needs item 1 | Adopt the bar | S | P2 |
| Confirmations | Confirm with F3, cancel F2/F4 (Recovery); settings restore asks first | Restore asks first: F1 Restore, any other cancels | Yes | Same idea | - | - |
| Auto-off warning | Notice 20 s before idle power-off and low-battery power-off | Low-battery box 10 s before cut; no idle warning documented | Yes | Add a 20 s warning before auto-off (any key cancels) | S | P3 |

#### 11. Power and battery indication

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Indicator | Bar icon (5 levels), red when low, `+` when charging, optional V or % | Green icon, yellow under 40 %, red under 3.80 V; percent on the scope and meter | Charging detection unverified | Add the V/% choice and trim (item 10) | S | P3 |
| Low battery | Notice "power off in 20 s", then off | Toast at 3.80 V, box and clean off below 3.68 V for 10 s | Yes | Keep; thresholds stay **unverified** (our AGENTS note) | - | - |
| Backlight idle | Timeout and idle level | Dim after, fixed duty | Yes | Add idle level (item 10) | S | P3 |

#### 12. Mode switching between instruments

| Aspect | OpenOSC | Ours | Hardware? | Recommendation | Effort | Prio |
|---|---|---|---|---|---|---|
| Cycle | MODE: scope, meter, generator; closes an open panel | Mode: scope, meter, generator | Yes | Same | - | - |
| Hold | Hold MODE 1 s: scope <-> generator; from meter: scope | None | Needs item 1 | Adopt | S | P3 |
| State kept | Generator runs on; scope and meter state kept | Same; scope run state kept; meter volts first on leaving | Yes | Same | - | - |
| Remote lock | USB Remote locks MODE and keys | `:KEY` works any time | Yes | Optional | S | P4 |

#### 13. SCPI naming where users see it

| Aspect | OpenOSC | Ours | Recommendation | Effort | Prio |
|---|---|---|---|---|---|
| Scope/meter set | Rigol DS-style names and an OWON XDM1041 profile, so PC software works | Owon HDS stock names (`:HORizontal:SCALe`, `:CHn:SCALe`, `:DMM:*`, `:FUNCtion:*`) | Keep stock names (compat with stock software and the host tools); a profile for ngscopeclient is possible later (**guess**: HDS is its own driver there) | - | P4 |
| Key injection | `SYSTem:KEY <name>[,<ms>]` with names `F1`..`F4`, `MENU`, arrows, `MODE`, `HOLD`, `AUTO`, `REL`, `*OPC?` when handled | `:KEY <n>` (1-18 numbers) | Add `:SYSTem:KEY <name>[,<ms>]` beside it once holds exist (item 1) | S | P1 |
| Decoder | `DECode` extensions, `TRIG:MODE` etc. | `:DECode:*`, `:TRIGger:*` stock-like | Keep; names fine | - | - |
| Status | `*IDN?`; USB TMC and CDC | `*IDN?` `FreeHDS,HDS25S,...` (never OpenOSC's, owner 2026-12-11); vendor interface and CDC | Same | - | - |

### Knock-on effects of the decided scope arrow modes

These touched other keys. As built (2026-11-30): F4 is Analyze and the generator output moved to the generator screen,
the Play/Pause hold and Settings > Generator (points 1, 5); the arrows follow the selected mode and cursors sit on F4
(points 2, 3); AUTO is Auto Setup; HOR stays a wrap-around next-timebase shortcut (point 4); System opens Settings,
Measure the Measure page, Trig toggles the edge, CH1/2 toggles CH2, Back closes what is open and Save takes a screenshot
(point 6). The original list:

1. **F4 Gen card goes** (F4 becomes Analyze/Cursor). The generator output toggle needs a new home on the scope
   screen: Generator screen only, or Mode hold, or a menu item. The `GEN` flag in the status bar stays.
2. **Left/Right and Up/Down** lose their direct meaning (CH1 V/div and trigger level) and follow the selected
   card instead.
3. **Cursors** move to the F4 card; Back stops selecting cursor lines.
4. **HOR (next timebase)** duplicates F1 Left/Right; HOR could instead select a horizontal-position mode (stock's
   HOR menu adjusts it with Left/Right, `horizontal-position.md`) or stay as a wrap-around shortcut.
5. **Auto key** is the generator toggle today; OpenOSC makes it Auto Setup (item 5).
6. **System, Measure, Trig, CH1/2, Back, Save** have no OpenOSC counterpart; their roles are the open design
   question (item 6). Suggested starting point: Measure opens the Measurements panel, Trig opens the Trigger
   panel, CH1/2 stays channel on/off (with a toast), System opens Settings, Back leaves panels and cancels,
   Save stays reserved.

### Conflicts with owner decisions already made

- Meter big view default, CH1/2 trend, HOR guard for current, F3 Res/Cont/Diode icons: no conflict. OpenOSC's
  function groups differ (it selects current directly on F3, which our safety rule forbids) and we keep ours.
  Its "Large reading when bar and statistics are off" is the same idea as our big view.
- Scope arrow modes: no conflict, but see the knock-on effects above, which need decisions.
- Our rule "generator output starts off" stays against OpenOSC's optional restore-last.

## Part 2: SCPI commands

### How to read this

- **A command** is one row of the tables below, counted by its `n` column: a header with its query form and its short aliases
  (`TIM:SCAL`, `TIM:MAIN:SCAL`) is one; a row that bundles siblings says how many. `*OPC` and `*OPC?` count as two.
- **Ours:** `same` (the header and the behaviour match), `equiv` (the same function under another name or reply format; the
  name is given), `missing`.
- **Rec:** `-` nothing to do, `alias` (a new name for something we have), `add` (new function, no hardware obstacle),
  `n/a` (the hardware or a design decision rules it out), `usbdev` (in progress on the `usbdev` branch).
- **usbdev** marks what the parallel task builds for zoyi_gui: the brief's own list (`SYST:CAP?`, `WAV:FRAM?`, `WAV:ENV?`,
  `WAV:MEAS?`, `WAV:POIN:MODE`, a CDC serial port, a USB drive) and, as I read it, every command zoyi_gui sends to read or
  change a setting of the scope, meter or generator (grep of zoyi_gui `19d4f79`, 2026-11-30: `CHAN<n>:`, `TIM:`, `TRIG:`,
  `ACQ:SRAT|MDEP|ROLL`, `RUN|STOP|SING`, `WAV:` set-up and read, `CONF:`, `SYST:DMM:` settings, `SOUR:`, `OUTP`,
  `SYST:MODE|PAR|REM`). The branch had not merged when this was written, so check the row against its `scpi.md` when it
  lands. Telemetry and diagnostics that zoyi_gui polls but that are not settings (`MEAS:FCNT`, `SYST:DMM:RES?`, `SYST:PERF?`,
  ...) are not marked usbdev; their rows say "zoyi_gui polls it".
- **Hardware:** the HDS25S has Owon's stock FPGA bitstream (edge trigger only, 4000 or 8000 points a record, 12 measurement
  items per channel from FPGA registers, a hardware counter, no 512K records, roll from 100 ms/div by itself), the U15 meter
  chip, and a generator with a 8192 x 14-bit table engine. Our own FPGA design is not assumed
  (`re/fpga-own-design.md`, tag `v0.9`).

### Status after the switch (2026-11-30, overnight)

OpenOSC's command set is now the firmware's only dialect (owner): stock's Owon forms (`:HORizontal`, `:CHn`, `:TRIGger:SINGle`,
`:DATa:WAVe`, `:DMM:*`, `:FUNCtion:*`, `:CHANnel`, `:MODe`, `:RUNNing`, `:DEBug:SCReen?`) are gone and the host tools speak the
new names. Done from the ranked list below: 1 (`AUT`; `AUTO` is the meter's, as in OpenOSC's DMM profile), 2, 3, 4, 5, 7 (the
renames: `DEC:STAT`, `DEC:RES?`, `DEC:DATA?`, `DEC:UART:BITS|PAR|STOP`, `DEC:SPI:SCLK|BITO`; thresholds and RS-232 not), 8,
11 in part (`SYST:DMM:HOLD:MODE MAN|AUTO`), 16 in part (`RATE`, `SOUR:VOLT`, `SYST:DMM:PACK?`, `SYST:DMM:TEMP:CJUN`) and 17.
Ours where OpenOSC has none: [scpi.md](scpi.md). The "Dialects" paragraph and the clashes table below describe the state
before the switch; the tables' `Ours` column was not redone row by row.

### Summary

OpenOSC has **191 commands** (116 table rows) in main at `2ada125`; counted by the rule above, from `src/scpi/*.cpp` and its
docs (`SYST:CAP?`, `WAV:SPEC?` and `BODE:*` are in test builds only and are not counted).

| Ours | Commands | Of which |
|---|---|---|
| same | 11 | nothing to do |
| equivalent under another name | 74 | 50 in progress (usbdev), 5 fine as they are (our loader, the bridge link, the screen), 8 need an alias, 11 need new function behind the name |
| missing | 106 | 13 in progress (usbdev), 33 not applicable (hardware or design), 5 aliases, 55 worth adding |

By recommendation: **63 in progress on usbdev**, 66 add, 13 alias, 33 not applicable, 16 nothing to do. So 79 of 191 are
ours to do (66 new behaviour, 13 names), most of them small: by effort 32 are S, 18 S-M, 22 M, 6 M-L and 1 mixed. The 33
not applicable are almost all the trigger types, the ZT703S generator levels, the file system, the interleave and
performance switches, and the parallel mode. Counts are of commands, not of effort: the decoder (G2-G19, 31 of the 79) and
the arbitrary generator are the large items.

**Dialects.** OpenOSC speaks two: a Rigol DS1000-style scope (`CHAN1:SCAL`, `TIM:SCAL`, `TRIG:EDGE:LEV`, `WAV:DATA?`) with
`*IDN?` `DS1052`, and an Owon XDM1041-style meter (`CONF:VOLT:DC`, `MEAS?`, `READ?`) with `XDM1041`; SOUR/OUTP and
`SYST:` are shared. We speak stock Owon HDS (`:CH1:SCALe`, `:HORizontal:SCALe`, `:DMM:*`, `:FUNCtion:*`, `:MODe`), because
`hds.py` and the owner's rule (part 1 section 13) want stock names. Most of the
`equiv` rows are therefore a name and reply-format alias layer, which the usbdev task starts for what zoyi_gui sends.

### Ranked: missing and worth adding

Only items with no hardware obstacle, not in progress on usbdev, ordered by what a script or desktop client gains per day of
work. IDs point into the tables.

| Rank | Item | Why | Hardware | Eff | IDs |
|---|---|---|---|---|---|
| 1 | `:AUToscale` (and `AUTO` as its short form) | Auto Setup exists behind the AUTO key and `:SYSTem:KEY AUTO`; a named command is what VISA tools and scripts look for | MCU logic (`autoset.c`) | S | B5 |
| 2 | Meter in one query: `SYST:DMM:RES?`, `SYST:DMM:RANG:LIST?`, `READ?`, `MEAS?` and `FUNC?` aliases | Function, value, status, range, hold, relative, sequence and time in one reply instead of several round trips; zoyi_gui polls the first two; over BLE a round trip waits for the radio's connection interval, so fewer is better | U15 frames, all fields exist | S-M | E2, E6, E7, E9, E10 |
| 3 | Status registers and sync: `*ESR?`, `*STB?`, `*ESE`, `*SRE`, `*OPC`, `*WAI`, `SYST:VERS?` | Many VISA wrappers read `*ESR?` or `*STB?` after every write; today they get `-113` and an error-queue entry | MCU only | S | A4, A5, A7 |
| 4 | Counter value and quality: `MEAS:FCNT?`, `CHAN<n>:FCNT?`, `MEAS:FCNT:QUAL?` | Our `:MEASurement:CHn:FREQuency?` hides whether the counter or the screen gave the number; expose the filtered counter and the agreement group size as a quality word; zoyi_gui polls the first and the third | Counter registers `41`-`48`, `ctrfilter.c` | S-M | B25, B26 |
| 5 | `DISP:DATA?` as a 4-bit BMP in a definite block | Scopehal, zoyi_gui and generic tools expect a block; our PNG has no length up front (made on the fly, `:DEBug:SCReen?`), a 4-bit BMP of 320x240 is 38,518 bytes (54 header, 64 palette, 38,400 pixels) known in advance. Over BLE the PNG (2-10 KB) stays far cheaper than 38.5 KB, so keep both | FPGA read-back as now | M | A12 |
| 6 | Arbitrary generator `SOUR:ARB:DATA`, `:SRAT`, `:POIN?`, `:SOUR?` | Built 2026-12-11 ([scpi.md](scpi.md#arbitrary-waveform)): OpenOSC's limits of 1024 points fit RAM twice (2 KB each, staged then swapped), so `DATA?` reads back; the table is filled step and hold. USB only | Table engine `8B` = 0, `84` data | M | F8, F9 |
| 7 | Decoder over SCPI as OpenOSC names it: `DEC:STAT`, `DEC:RES?`, `DEC:DATA?` (CSV block), the UART framing nodes (`BITS`, `PAR`, `STOP`, `BITO`), manual thresholds and hysteresis, then RS-232 | The first four are renames and one new reply; thresholds expose what auto-detect picks today | 8K record | S-M | G2-G4, G11, G15, G16 |
| 8 | Idle settings `SYST:POW:TIM`, `SYST:DISP:TIM`, `SYST:DISP:DIM` | The menu already has the three values; scripts on battery want them | settings only | S | A13 |
| 9 | `SYST:REM ON|OFF` remote lock | Keys ignored while a script runs, a notice on screen; ours lets the panel and `:KEY` race | key layer | S-M | A8 |
| 10 | Grouped `ACQ:STAT?` and `ACQ:SETT?` | Eleven and twenty-six replies in one line; worth it over BLE, but only after the Rigol-name aliases exist | MCU only | S-M | B22 |
| 11 | Hold modes `SYST:DMM:HOLD:MODE` MAN, DEL, STAB, AUTO and their eight settings | We have manual and auto hold only; Delayed and Stable are the UI work first (part 1 item 8) | MCU arithmetic | M | E12, E13 |
| 12 | ~~Thermocouple types N, R, S, B~~ | Dropped 2026-12-01: the temperature function was removed (owner) | - | - | E18 |
| 13 | SPI word nodes (`DEC:SPI:BITS`, `WORD`, `PAUS`, `POIN`), RS-485, LIN | Protocol work on the 8K record; RS-485 needs both channels and a difference | 8K record, two-channel read | M each | G14, G17, G18 |
| 14 | CAN and CAN FD decode with its six settings | Largest decoder; sample-point logic and bit stuffing; the 8K record limits long frames at slow rates | 8K record | M-L | G19 |
| 15 | Per-file delete `MMEM:DEL` (`MMEM:CAT?` and `MMEM:DATA?` for the screenshot list: done 2026-12-03) | The Save list's own delete is planned (OpenOSC issue review D1, tag `v0.9`) | data flash slots | S | A24, A25 |
| 16 | Stubs for scopehal-style clients: `TIM:VERN`, `CHAN<n>:BWL`, `RATE`, `CHAN<n>:RANG`, `SOUR:VOLT`, `SYST:DMM:PACK?`, `SYST:DMM:TEMP:CJUN` | Cheap names that stop `-113` from client start-up sequences; each accepts only what the hardware has | - | S | B15, C5, C7, E8, E17, E19, F4 |
| 17 | `FUNC2 FREQ` / `MEAS2?` (frequency on AC volts) | U15's `05` byte is approved and already toggles cleanly; zoyi_gui sends `FUNC2` (usbdev covers the setting, the reading is the missing part) | U15 `05` | S-M | E3 |
| 18 | `WAV:VIEW?` | A min/max preview in at most 1024 buckets; falls out of `WAV:ENV?` | 8K record | S | D8 |

Not worth doing, with the reason in the tables: qualified triggers under stock's gateware (pulse, runt, slope, video:
its trigger word is edge only; our gateware has them but video, under our gateware ([gateware-firmware.md](gateware-firmware.md#trigger-kinds-and-holdoff))), `ACQ:MDEP` beyond 8000, `ACQ:INT` switch, `SYST:CLOC:MODE` (the ADC clock is fixed), `SYST:PAR` parallel use
(screens are exclusive and simultaneous use is unproven), the generator's ZT703S level and square-drive nodes, `OUTP:STAR REST`
(the output starts off by the owner's rule), and everything file-based except the screenshots.

### Name and reply clashes to settle first

These affect the usbdev work and every alias above. Same header, different behaviour:

| Header | OpenOSC reply | Ours | Consequence |
|---|---|---|---|
| `TRIG:STAT?` | `TD`, `WAIT`, `RUN`, `AUTO`, `STOP` | `AUTo`, `TRIG`, `STOP` (stock) | The short forms are the same header, so a Rigol client already reaches ours and reads the wrong words |
| `TRIG:SWE?` | `AUTO`, `NORM`, `SING` | `AUTo`, `NORMal`, `SINGle` | Same, and a client comparing case-sensitively misses it |
| `TRIG:EDGE:SOUR?` | `CHAN1` | `CH1` | `CHAN1` as an argument must be accepted too |
| `TRIG:EDGE:LEV?` | a number in volts | stock text with units (`480mV`) | Clients parse a float |
| `:DMM:...` | none (`DMM:` is only the parallel-mode prefix) | our own tree: `:DMM:MEAS?`, `:DMM:RANGE` | `DMM:CONF:VOLT:DC` and ours coexist only if the alias table owns the longer paths |
| `*IDN?` | `OpenOSC,DS1052|XDM1041,...` | `FreeHDS,HDS25S,...` | Keep ours, never OpenOSC's (owner, 2026-12-11); the OpenOSC command level is `SYST:CAP?` `OPENOSC=`, which the owner's panel fork reads ([panel.md](panel.md)) |
| overload | `1E+9` (Owon's sentinel) | `9.9e+37` in volts and amperes, `0` in ohms | Pick per dialect with the alias, not globally |
| error codes | `-222` range, `-224` keyword, `-221` state, `-230` no data, `-241` hardware | `-224` for any bad value, `-200` for the rest | An alias layer needs the finer codes only if a client reads them |

Settle one rule before adding more aliases: the alias answers in OpenOSC's format when the Rigol name was used and in stock's
format when the stock name was used, and both accept both words in a set. `Header::word`-style matching of values (`CHAN1` or `CH1`) is
the cheap half; the reply format needs a dialect flag per table entry (S per command, M for the table machinery).

### Hardware limits that decide

| Limit | Effect on this list |
|---|---|
| Edge trigger only under stock's gateware (trigger word `31`/`32`) | There `TRIG:MODE`, `POL`, `WHEN`, `TIME:*`, `LEV:LOW|HIGH`, `VID:*` cannot be offered; under our gateware ([gateware-firmware.md](gateware-firmware.md#trigger-kinds-and-holdoff)) all but `VID:*` are |
| Records of 4000 or 8000 points (`1A`), one rate (`14`) | `ACQ:MDEP` beyond 8000, `WAV:` ranges to 524,288 and `WAV:ENV?` up to that many buckets are limited to 8000; 4000 halves the rate and is not modelled |
| Roll by itself from 100 ms/div (`26`) | `ACQ:ROLL ON|OFF` sets Auto or Normal; `FORCe` (ours) rolls from 20 ms/div (done 2026-12-01) |
| Interleave by stock's own rule (`14` = 2 on one channel) | `ACQ:INT` cannot be switched; its state follows from the timebase and channels |
| 12 measurement items per channel from FPGA registers | `WAV:MEAS?`'s 15 fields (duty, rising edges, AC RMS, amplitude, top, bottom) are computed from the 8K record on the MCU (usbdev) |
| ADC clock fixed at 125 MHz | No performance profiles (`SYST:CLOC:MODE`) |
| Coupling DC, AC, GND (reg 29, done 2026-12-01) | `CHAN<n>:COUP` takes all three |
| Generator table engine, 14-bit, 8192 entries; output off at start (owner) | Arbitrary waveforms yes; `OUTP:STAR REST` no |
| No file system we may use (`1:` is off limits) | `MMEM:` only for our own screenshot slots; no LOGS, CAPTURES, DECODE or FRA folders |
| RAM about 31 KB above the stack reservation since the bands (2026-12-03) | Blocks (arbitrary data, preview) up to a few KB may be buffered; larger ones stream |
| U15 meter chip: range steps only upward, current only by a deliberate command | `CONF:CURR:*` and `CONF:MCUR:*` are deliberate commands, so they satisfy the current rule; nothing selects current unasked |

### Command by command

Columns: ID, the OpenOSC header (short form), `n` commands in the row, what it does, ours, the hardware, the recommendation
and its effort. A row's `Ours` text names our command and its differences.

#### A. IEEE 488.2 and system

| ID | OpenOSC | n | What it does | Ours | Hardware | Rec | Eff |
|---|---|---|---|---|---|---|---|
| A1 | `*IDN?` | 1 | Identity `OpenOSC,<DS1052 or XDM1041>,<serial>,<version>` by profile | same: `FreeHDS,HDS25S,<serial>,<version>` on purpose (owner, 2026-12-11: never OpenOSC's; `SYST:CAP?` `OPENOSC=` gives the command level) | yes | - | - |
| A2 | `*CLS` | 1 | Clears the error queue and event bits | same | yes | - | - |
| A3 | `*OPC?` | 1 | Waits for a meter change, a generator confirm or a Single capture, then `1` | same header; answers `1` at once (our commands finish before they reply; a Single is polled with `:TRIGger:STATus?`) | yes | - | - |
| A4 | `*OPC`, `*WAI` | 2 | Set the operation-complete event; wait | missing | yes | add (no-ops, as `*OPC?`) | S |
| A5 | `*ESR?`, `*STB?`, `*ESE`, `*SRE` | 4 | Event status and status byte registers with masks | missing (the error queue is the only status) | yes | add: event bits from the error class, MAV from a pending reply | S |
| A6 | `SYST:ERR?` (`SYST:ERR:NEXT?`) | 1 | Pops the 8-deep error queue | same (`:SYSTem:ERRor?`); our codes are coarser (`-224` for out-of-range) | yes | - | - |
| A7 | `SYST:VERS?` | 1 | The SCPI version, `1999.0` | missing | yes | add | S |
| A8 | `SYST:REM` | 1 | Remote mode: panel keys locked, screen live | missing (keys and `:KEY` race) | yes | add | S-M |
| A9 | `SYST:MODE` | 1 | Screen: SCOPe, DMM, GENerator (a different meter profile reconnects USB) | equiv: `:MODe OSC\|DMM\|AG` | yes | usbdev | - |
| A10 | `SYST:PAR` | 1 | Scope, meter and generator served by one session | missing; our commands work on the screen that is up | unproven: scope and meter at once (the feature wishlist (tag `v0.9`)) | n/a (a fixed `0` answer to zoyi_gui's poll is S) | - |
| A11 | `SYST:KEY` | 1 | A panel key, optional hold in ms | same: `:SYSTem:KEY <name>[,<ms>]`, the same names, plus `:KEY <n>` | yes | - | - |
| A12 | `DISP:DATA?` (`HCOP:DATA?`) | 1 | The screen as a 320x240 BMP in a definite block | equiv: `:DEBug:SCReen?`, a PNG with no block header | yes | add: 4-bit BMP block (zoyi_gui sends it) | M |
| A13 | `SYST:POW:TIM`, `SYST:DISP:TIM`, `SYST:DISP:DIM` | 3 | Auto power-off minutes, backlight timeout seconds, dim percent | missing (menu items Auto off, Dim after exist) | yes | add | S |
| A14 | `SYST:PERF?` | 1 | Uptime, core clock, capture and flush counters | missing; `:DEBug:STATus?` is the nearest (loops, flags) | their pipeline | n/a (zoyi_gui polls it; a fixed line is S) | - |
| A15 | `SYST:MEM?` | 1 | The GUI heap's total, used, peak, free | missing; we have static RAM only | no heap | n/a | - |
| A16 | `SYST:STAL?` | 1 | Main-loop passes of 50 ms or more | missing; `status.loops` and the log | their pipeline | n/a | - |
| A17 | `SYST:BOOT?` | 1 | Milliseconds of each boot stage | missing; boot lines are in `:DEBug:LOG?` | yes | n/a | - |
| A18 | `SYST:WIRE:STAT?` | 1 | Counters of the link to the Wireless Module | equiv: `:SYSTem:UART:BAUD?` (the bridge link) | yes | - | - |
| A19 | `SYST:CAL:FACT?`, `SYST:CAL:FACT:FORM?` | 2 | The factory record as read, and its format | missing; the record stays untouched (`:SYSTem:TRIM:UNIT?` gives a tag) | yes | n/a | - |
| A20 | `SYST:CLOC:MODE` | 1 | Performance profile 200, 280, 360 | missing | no: ADC clock fixed | n/a | - |
| A21 | `SYST:REC` | 1 | Restart into Recovery (USB drive) | equiv: `:SYSTem:LOADer` (our loader, by UART or USB) | yes | - | - |
| A22 | `SYST:REC:INST` | 1 | Install a staged image from Recovery | equiv: `:LOADer:*` and `oscupdate.py` | yes | - | - |
| A23 | `MMEM:UPL:DATA`, `MMEM:UPL:END?` | 2 | Firmware upload in 512-byte blocks, checked at the end | equiv: `:LOADer:PUT`, `PUT?`, `END?` ([loader-and-updates.md](loader-and-updates.md)) | yes | - | - |
| A24 | `MMEM:CAT?`, `MMEM:DATA?` | 2 | List and read finished files in SCREENSHOTS, LOGS, CAPTURES, DECODE, FRA | screenshots only (our `:SAVe:SHOT:LIST?`/`DATA?` retired) | screenshots only | done (2026-12-03) | S |
| A25 | `MMEM:DEL` | 1 | Deletes one file | equiv in part: `:SAVe:SHOT:CLEar` clears all slots | yes (slot erase) | add per-file | S |
| A26 | `SYST:WIRE:BUZZ`, `?`, `:STOP` | 3 | A melody (up to 16 Hz,ms pairs) on the Wireless Module's buzzer; `available,playing` | same names: `0,0`, a checked melody refused `-221` (2026-12-07) | no: the beeper has one pitch | - | - |

#### B. Scope control, trigger and timebase

| ID | OpenOSC | n | What it does | Ours | Hardware | Rec | Eff |
|---|---|---|---|---|---|---|---|
| B1 | `RUN` | 1 | Starts acquisition | equiv: `:RUNNing RUN` | yes | usbdev | - |
| B2 | `STOP` | 1 | Stops it | equiv: `:RUNNing STOP` | yes | usbdev | - |
| B3 | `SING` | 1 | Single capture | equiv: `:TRIGger:SWEep SINGle` | yes | usbdev | - |
| B4 | `TFOR` (`TRIG:FORC`) | 1 | Forces a trigger | same | yes (FPGA reg `30`) | done | - |
| B5 | `AUToscale` | 1 | Starts Auto Setup | missing as a command; the AUTO key does it (`:SYSTem:KEY AUTO`) | yes (`autoset.c`) | add | S |
| B6 | `TRIG:STAT?` | 1 | TD, WAIT, RUN, AUTO or STOP | equiv: `:TRIGger:STATus?` (`AUTo`, `TRIG`, `STOP`) | yes | usbdev (see clashes) | - |
| B7 | `TRIG:SWE` (`TRIG:EDGE:SWE`) | 1 | AUTO, NORM, SING | equiv: `:TRIGger:SWEep` | yes | usbdev | - |
| B8 | `TRIG:EDGE:SOUR` | 1 | CHAN1 or CHAN2 | equiv: `:TRIGger:EDGe:SOURce` (`CH1`) | yes | usbdev | - |
| B9 | `TRIG:EDGE:SLOP` | 1 | POS or NEG (ours also `EITHer`, under our gateware, 2026-12-20) | equiv: `:TRIGger:EDGe RISe\|FALL` | yes | usbdev | - |
| B10 | `TRIG:EDGE:LEV` | 1 | Level in volts at the probe tip | equiv: `:TRIGger:EDGe:LEVel` (stock text) | yes | usbdev | - |
| B11 | `TRIG:EDGE:NREJ` | 1 | Noise reject on or off | same under our gateware (2026-12-20); stock has none (`ON` `-241`) | yes, TRG_HYST | done | - |
| B12 | `TRIG:POS` | 1 | Trigger position, 0-100 % of the record | equiv: `:HORizontal:OFFSet` (same knob, in divisions) | yes | usbdev | - |
| B13 | `TIM:SCAL` (`TIM:MAIN:SCAL`) | 1 | Time per division, seconds | equiv: `:HORizontal:SCALe` (29 steps, 5 ns-10 s: wider) | yes | usbdev | - |
| B14 | `TIM:OFFS` (`TIM:MAIN:OFFS`) | 1 | Horizontal position in seconds | equiv: `:HORizontal:OFFSet` (divisions, 0.04 steps) | yes | usbdev | - |
| B15 | `TIM:VERN` | 1 | Vernier on or off (accepted, no effect, for scopehal) | missing | no vernier | alias (accept, answer `0`) | S |
| B16 | `ACQ:MDEP` | 1 | Points per channel; sets the record budget | equiv: `:ACQuire:DEPMem?` (`8K`, fixed) | 4000 or 8000 only | usbdev (query as 8000) | - |
| B17 | `ACQ:SRAT?` | 1 | Planned sample rate | missing; derived from timebase and channels (the header's rate) | yes | usbdev | - |
| B18 | `ACQ:ROLL` | 1 | Auto roll on or off | done 2026-12-01: ON Auto (from 100 ms/div), OFF Normal, FORCe Roll from 20 ms/div | yes | done | - |
| B19 | `ACQ:FRAM?` | 1 | Sequence number of the newest frame | missing; a read restarts the acquisition, so a counter of our reads | yes | usbdev (as far as `WAV:FRAM?` needs it) | - |
| B20 | `ACQ:PROG?` | 1 | Capture progress | `NAN` on purpose ([panel.md](panel.md)) | our gateware only | n/a | - |
| B21 | `ACQ:INT`, `ACQ:INT:STAT?`, `ACQ:INT:MATC?` | 3 | Interleave switch, state with blocker bits, gain profile match | queries built 2026-12-21, always `AUTO` and the state; `MATC?` missing, our trims are `:DEBug:ILV` | no switch | done | - |
| B22 | `ACQ:STAT?`, `ACQ:SETT?` | 2 | Nine and twenty-six replies in one `\|` line | built 2026-12-21 | yes | done | S-M |
| B23 | `TRIG:MODE`, `TRIG:POL`, `TRIG:WHEN`, `TRIG:TIME:LOW`, `TRIG:TIME:UPP`, `TRIG:LEV:LOW`, `TRIG:LEV:HIGH` | 7 | Trigger type (edge, pulse, runt, slope, video) and its qualifiers | same under our gateware but video (2026-12-19); edge only under stock's | ours only | n/a | - |
| B24 | `TRIG:VID:STAN`, `TRIG:VID:SYNC`, `TRIG:VID:LINE` | 3 | Video trigger standard, sync, line | missing | no | n/a | - |
| B25 | `MEAS:FCNT?` (`MEAS:COUN?`), `CHAN<n>:FCNT?` | 2 | The hardware counter's frequency for the trigger channel, and per channel | equiv: `:MEASurement:CHn:FREQuency?` (counter and screen merged, no quality) | yes (counter registers `41`-`48`) | add (zoyi_gui polls it) | S-M |
| B26 | `MEAS:FCNT:QUAL?` | 1 | Quality word (CLEAN, FILTERED, UNVERIFIED, UNCERTAIN, CHANGING) and filter count | missing; `ctrfilter.c` holds the group size | yes | add (zoyi_gui polls it) | S-M |

#### C. Channels

| ID | OpenOSC | n | What it does | Ours | Hardware | Rec | Eff |
|---|---|---|---|---|---|---|---|
| C1 | `CHAN<n>:DISP` | 1 | Channel on or off (never the last one off) | equiv: `:CH#:DISPlay` | yes | usbdev | - |
| C2 | `CHAN<n>:COUP` | 1 | AC or DC | done 2026-12-01: DC, AC and GND (reg 29) | yes | done | - |
| C3 | `CHAN<n>:PROB` | 1 | Probe ratio 1, 10, 50, 100, 500, 1000, 10000 (the 20 and 200 ratios arrived in v0.22.12) | equiv: `:CH#:PROBe 1X\|10X\|100X\|1000X` (owner: no other ratios) | software | usbdev | - |
| C4 | `CHAN<n>:SCAL` | 1 | Volts per division | equiv: `:CH#:SCALe` (10 mV-10 V) | yes | usbdev | - |
| C5 | `CHAN<n>:RANG` | 1 | Full range, eight times the scale | missing | yes | alias | S |
| C6 | `CHAN<n>:OFFS` | 1 | Offset in volts | equiv: `:CH#:OFFSet` (position in divisions, 0.04 steps) | yes | usbdev | - |
| C7 | `CHAN<n>:BWL` | 1 | Bandwidth limit, only OFF accepted | done 2026-12-01: ON and OFF (reg 2E, about 20 MHz) | yes | done | - |

#### D. Waveform data

| ID | OpenOSC | n | What it does | Ours | Hardware | Rec | Eff |
|---|---|---|---|---|---|---|---|
| D1 | `WAV:SOUR`, `WAV:FORM`, `WAV:MODE`, `WAV:STAR`, `WAV:STOP`, `WAV:POIN` | 6 | Source, byte format, raw mode, window, point reduction | equiv in effect: `:DATa:WAVe:SCReen:CH#?` (600 values, pairs) and `:DATa:WAVe:DEPMem:CH#?` (8000) | 8000 points, not 524,288 | usbdev | - |
| D2 | `WAV:PRE?`, `WAV:DATA?` | 2 | Preamble and the samples as a block | equiv: the screen header and data above | yes | usbdev | - |
| D3 | `WAV:SEQ?`, `WAV:SNAP` | 2 | Frame number; release the held frame | missing | yes | usbdev | - |
| D4 | `WAV:POIN:MODE` | 1 | Stride or min/max per bucket | missing | yes | usbdev | - |
| D5 | `WAV:FRAM?` | 1 | Enabled channels of one acquisition in one block | missing | yes | usbdev | - |
| D6 | `WAV:ENV?` | 1 | The whole record as min/max pairs | missing | yes (8000 points) | usbdev | - |
| D7 | `WAV:MEAS?` | 1 | Fifteen measurements of the window or the record | missing; ours are `:MEASurement:CHn:<item>?` live | computed from the record | usbdev | - |
| D8 | `WAV:VIEW?` | 1 | Min/max preview of the window, 100-1024 buckets | missing | yes | add (after `WAV:ENV?`) | S |
| D9 | `WAV:KEY?`, `WAV:TIM?`, `WAV:EVEN?` | 3 | Record identity for decode matching; timing check; comparator event offset | missing | their software trigger | n/a | - |

#### E. Multimeter

The meter commands work only while the meter screen is up (stock's rule, [AGENTS.md](../AGENTS.md)).

| ID | OpenOSC | n | What it does | Ours | Hardware | Rec | Eff |
|---|---|---|---|---|---|---|---|
| E1 | `CONF:VOLT:DC\|AC`, `CONF:CURR:DC\|AC`, `CONF:MVOL:DC\|AC`, `CONF:MCUR:DC\|AC`, `CONF:RES`, `CONF:CAP`, `CONF:CONT`, `CONF:DIOD`, `CONF:TEMP` | 13 | Select the function | equiv: `:DMM:CONFigure ...`, `:DMM:CONFigure:VOLTage DC\|AC`, `...:CURRent`, ranges `mV`, `mA` by `:DMM:RANGE` | yes; current is a deliberate command, which is allowed | usbdev | - |
| E2 | `FUNC?` | 1 | Current function name | equiv: `:DMM:CONFigure?` (our names) | yes | alias | S |
| E3 | `FUNC2`, `MEAS2?` | 2 | Secondary display: frequency on AC volts | missing in SCPI (U15's `05` is built, not exposed) | yes: `05`, owner-approved, once per switch | usbdev for `FUNC2` (zoyi_gui sends it); the reading add | S-M |
| E4 | `AUTO` | 1 | Automatic range (in the meter profile) | equiv: `:DMM:AUTo ON\|OFF` | yes | usbdev | - |
| E5 | `RANG` | 1 | Manual range by index 1-8 | equiv: `:DMM:RANGE <label>` (labels, not indices) | yes | usbdev (index to label by function) | - |
| E6 | `MEAS?` (`MEAS1?`, `FETC?`) | 1 | Latest reading, honours hold and relative | equiv: `:DMM:MEAS?` (`%.4e`; overload `9.9e+37`, not `1E+9`) | yes | alias | S |
| E7 | `READ?` | 1 | The next new reading, up to 2 s | missing; U15 sends frames about 30 a second, converting twice a second | yes | add | S-M |
| E8 | `RATE` | 1 | Reading rate, only `F` | missing | fixed | alias (accept `F`) | S |
| E9 | `SYST:DMM:RES?` | 1 | Function, value, status, secondary, range index, auto flag, hold, relative, sequence, time in us | missing | all fields exist in our meter state | add (zoyi_gui polls it) | S-M |
| E10 | `SYST:DMM:RANG:LIST?` | 1 | Full-scale values of the present function's ranges | missing; `:DMM:RANGE?` gives the label | yes | add (zoyi_gui polls it) | S |
| E11 | `SYST:DMM:HOLD` | 1 | Hold on or off | equiv: `:DMM:HOLD` | yes | usbdev | - |
| E12 | `SYST:DMM:HOLD:MODE` | 1 | Manual, Delayed, Stable, Auto | missing; ours has manual and auto (`:DMM:HOLD:AUTO`) | yes (MCU) | add (Delayed and Stable first in the UI) | M |
| E13 | `SYST:DMM:HOLD:DEL`, `STAB`, `BAND`, `REAR`, `COUN`, `ZERO`, `ARM`, `STAT?` | 8 | Hold timing, band, rearm, minimum readings, zero threshold, arm, state | missing; our auto hold has a fixed dead band | yes | add with E12 | M |
| E14 | `SYST:DMM:REL` | 1 | Relative on or off | equiv: `:DMM:REL` | yes | usbdev | - |
| E15 | `SYST:DMM:STAT?` | 1 | Count, min, max, average, quantity, sequence | equiv: `:DMM:STATistics?` (`<min>,<max>,<avg>,<count>`) | yes | usbdev | - |
| E16 | `SYST:DMM:STAT:RES` | 1 | Reset statistics | equiv: `:DMM:STATistics:CLEar` | yes | usbdev | - |
| E17 | `SYST:DMM:PACK?` | 1 | The newest raw meter-chip packet in hex | missing | U15 frames, yes | add | S |
| E18 | `SYST:DMM:TEMP:TYPE` | 1 | Thermocouple type B, E, J, K, N, R, S, T | not offered: temperature removed 2026-12-01 (owner; the MCU sensor cannot serve as cold junction, nor can the board sensor on PC3, which sits by a part that heats: dropped 2026-12-04) | no | - | - |
| E19 | `SYST:DMM:TEMP:CJUN` | 1 | Manual junction -50 to 100 degC, or `NONE` | equiv: `:DMM:TEMPerature:CJ:FIXed` with `CJ:SOURce` | yes | alias | S |
| E20 | `SYST:DMM:TEMP:UNIT` | 1 | C or F for the screen; readings over SCPI always degC | equiv: `:DMM:TEMPerature:UNIT` (ours also converts the readings) | yes | usbdev | - |
| E21 | `DMM:<command>` prefix | 1 | A meter command from the scope profile in parallel mode | missing | parallel use unproven | n/a | - |

#### F. Generator

| ID | OpenOSC | n | What it does | Ours | Hardware | Rec | Eff |
|---|---|---|---|---|---|---|---|
| F1 | `SOUR:FUNC` | 1 | SIN, SQU, TRI, HALF, POS, RAMP, ARB | equiv: `:FUNCtion SINe\|SQUare\|RAMP\|PULSe\|ARB` (TRI a shape of its own since 2026-12-14; ARB plays the host's table, F8, or a library shape, `SOUR:ARB:WAVE`, 2026-12-04); no HALF, POS | table shapes possible | usbdev for the names we have | - |
| F2 | `SOUR:FREQ` | 1 | Frequency (the repetition rate for ARB) | equiv: `:FUNCtion:FREQuency` (sine 25 MHz, square and pulse 10, ramp 1) | yes | usbdev | - |
| F3 | `SOUR:PULS:DCYC` | 1 | Duty in percent | equiv: `:FUNCtion:DTYCycle` | yes | usbdev | - |
| F4 | `SOUR:VOLT` | 1 | Amplitude in volts (ZT706S only) | equiv: `:FUNCtion:AMPLitude` | yes | alias | S |
| F5 | `OUTP` | 1 | Output on or off | equiv: `:CHANnel ON\|OFF` | yes | usbdev | - |
| F6 | `OUTP:STAR` | 1 | Output at power-on: OFF or REST | missing | no: output always starts off (owner) | usbdev for the poll (fixed `OFF`, `REST` refused) | - |
| F7 | `SOUR:LEV:PROF`, `LEV:LOW`, `LEV:HIGH`, `LEV:PATH?`, `SOUR:SQU:DRIV` | 5 | The ZT703S DAC's level profile, codes, path, square drive (`-241` on the other model) | missing | no: other DAC | n/a | - |
| F8 | `SOUR:ARB:DATA` (set and query) | 1 | Load or read back 2-1024 codes (0-4095) as a block of int16 | same (2026-12-11), USB only (USART0 reads lines) | yes: 8192 x 14-bit table, step and hold | built | M |
| F9 | `SOUR:ARB:SRAT`, `ARB:POIN?`, `ARB:SOUR?` | 3 | Sample rate, point count, source (NONE, FILE, REM) | same (2026-12-11); rate 1 S/s-20 MS/s; no `FILE` | yes (DDS step sets the rate) | built | S |

#### G. Protocol decoder

Ours is `:DECode:*` ([scpi.md](scpi.md)): a query such as `:DECode:UART?` captures and replies with the bytes. OpenOSC's is a
state machine you set up, then read the last result.

| ID | OpenOSC | n | What it does | Ours | Hardware | Rec | Eff |
|---|---|---|---|---|---|---|---|
| G1 | `DEC:PROT` | 1 | UART, I2C, SPI, LIN, CAN, CANFD, RS232, RS485, DMX512 or OFF | same for OFF, UART, I2C, SPI, RS232, RS485, LIN, CAN, CANFD, MODBUS, ONEWIRE, MDIO, IR, WS2812 (`:DECode:PROTocol`; those ten from 2026-12-10); DMX512 missing, and MAVLINK, SBUS, CRSF, DSHOT (OpenOSC 0.23.20, G20), SDI12, DCF77 (not taken, owner 2026-12-14) | 8K record | - | - |
| G2 | `DEC:STAT` | 1 | Decoder on or off, keeping its protocol | missing; `PROTocol OFF` ends it | yes | alias | S |
| G3 | `DEC:RES?` | 1 | Status, event counts, lost, clipped, samples, rate, hash | equiv: `:DECode:STATus?` (other fields) | yes | add | S-M |
| G4 | `DEC:DATA?` | 1 | The events as a CSV definite block | equiv: `:DECode:LIST?` (semicolon text) | yes | add | S-M |
| G5 | `DEC:SAVE` | 1 | Saves the CSV on the device | missing | no file system | n/a | - |
| G6 | `DEC:UART:BAUD` | 1 | Baud 50 to 20,000,000 | same (50 to 10,000,000, or AUTO) | limited by record rate | - | - |
| G7 | `DEC:UART:POL` | 1 | Idle high or low | same | yes | - | - |
| G8 | `DEC:UART:SOUR` | 1 | Channel (shared by UART, RS-232, LIN) | same (`CH1`/`CH2` against `CHAN1`/`CHAN2`) | yes | - | - |
| G9 | `DEC:I2C:SDA` | 1 | SDA channel; SCL the other | same | yes | - | - |
| G10 | `DEC:SPI:MODE` | 1 | SPI mode 0-3 | same | yes | - | - |
| G11 | `DEC:UART:BITS`, `PAR`, `STOP`, `BITO` | 4 | Data bits 5-9, parity none/even/odd/mark/space, stop 1/1.5/2, bit order | equiv: `:DECode:UART:FORMat 8N1` (5-8 bits, N/E/O, 1-2 stop, LSB first only) | yes | add the four names, then 9 bits, mark, space, 1.5 stop, MSB first | S-M |
| G12 | `DEC:SPI:SCLK` | 1 | Clock channel | equiv: `:DECode:SPI:CLK` | yes | alias | S |
| G13 | `DEC:SPI:BITO` | 1 | Bit order | equiv: `:DECode:SPI:ORDer` | yes | alias | S |
| G14 | `DEC:SPI:BITS`, `WORD`, `PAUS`, `POIN` | 4 | Word size 4-16, word start by pause or by point, pause time, first point | missing | yes | add | M |
| G15 | `DEC:THR:CHAN1`, `CHAN2`, `DEC:HYST:MODE`, `DEC:HYST` | 4 | Thresholds and hysteresis per channel (auto or manual) | missing; levels are detected (`:DECode:STATus?` shows them) | yes | add | S-M |
| G16 | `DEC:RS232:THR` | 1 | RS-232 threshold | missing; RS-232 itself decodes (inverted UART, 2026-12-10) at the threshold found from the signal | yes | add with G15's manual thresholds | S |
| G17 | `DEC:RS485:SOUR`, `POL`, `THR` | 3 | RS-485 and DMX512 source (difference or one channel), polarity, threshold | same for `SOUR` and `POL` (2026-12-10, RS-485; an 8 KB second record buffer); `THR` missing with G15's manual thresholds | two-channel record, then a difference | add `THR` | S |
| G18 | `DEC:LIN:BAUD`, `CHEC`, `SOUR`, `LENG` | 4 | LIN baud, checksum, channel, data length per ID | same (2026-12-10); `BAUD` and `SOUR` are UART's settings, `BAUD AUTO` too, and an ID of unknown length (0) ends in its checksum when the response is 2-9 bytes | yes | - | - |
| G19 | `DEC:CAN:SOUR`, `BITR`, `SAMP`, `FD:BITR`, `FD:SAMP`, `THR` | 6 | CAN and CAN FD rates, sample points, source, threshold | same for `SOUR`, `BITR`, `SAMP`, `FD:BITR`, `FD:SAMP` (2026-12-10; `BITR AUTO` ours); `THR` missing | yes, frames limited by the 8K record | add `THR` with G15 | S |
| G20 | `DEC:PROT MAVLINK\|SBUS\|CRSF\|DSHOT`, `DEC:SBUS:POL NORM\|INV`, `DEC:DSHOT:MODE NORM\|BID` | 6 | Drone-link decoders: MAVLink v1/v2 (UART baud and polarity, 8N1), SBUS (100 kbaud 8E2, idle low unless `POL NORM`), CRSF (420 kbaud 8N1), DShot (bit rate detected; `BID` also reads the ESC's replies); events carry 16-bit values or payloads: our `dec_item` holds 32-bit values (CAN IDs, CRCs, WS2812 colours) but no payloads | missing (`-224`; the two nodes are undefined headers) | yes, at 4+ samples a bit, frames limited by the 8K record | owner's call (new protocols and menu rows; payload items for MAVLink and CRSF) | L |

### Commands of ours that OpenOSC lacks

One line each (all in [scpi.md](scpi.md)).

- `:DATa:WAVe:SCReen:HEAD?`, `:CH#?` and `:DATa:WAVe:DEPMem:CH#?`: stock's screen header and data (300 max/min pairs) and the 8000-point record; OpenOSC reads waveforms by `WAV:*` only.
- `:MEASurement:CHn:<item>?`: twelve live FPGA measurements by name, one query each; OpenOSC's `WAV:MEAS?` works on a held record only.
- `:CH#:OFFSet`, `:HORizontal:OFFSet` in divisions, and `:TRIGger:COUPling DC|AC` (`LFReject` too under our gateware): trigger coupling has no OpenOSC command.
- `:FUNCtion:OFFSet`, `:SYMMetry`, `:DTYCycle` (ramp and pulse), `:FUNCtion:UART <baud>,"<text>"` (a serial-decode test signal), `:DEBug:GEN:FREQuency`: generator offset and symmetry have no OpenOSC command.
- `:DECode:UART?`, `:DECode:I2C?`, `:DECode:SPI?`: one-shot capture and decode in a query; `:DECode:STATus?` and `:DECode:LIST?` as the screen's own record.
- `:DMM:RANGE <label>`, `:DMM:HOLD:AUTO`, `:DMM:TREND:SPAN`, `:DMM:TEMPerature:RESolution`, `:DMM:TEMPerature:CJ:SOURce|FIXed|?`: meter functions OpenOSC has in the menu only.
- `:SAVe:SHOT:CLEar`, `STATus?`: the Save key's PNGs in the data flash (listed and read with OpenOSC's `MMEM:CAT?`, `MMEM:DATA?`).
- `:SYSTem:TRIM:*` (RUN, STATe?, MESSage?, ABORt, CLEar, UNIT?, RESults?): Self calibration without the front panel.
- `:SYSTem:LOADer*`, `:SYSTem:UART:BAUD?`, `LOG?`: loader and bridge link control.
- `:KEY <n>[,<ms>]`: numbered keys beside the names.
- `:DEBug:*`: `STATus?`, `LOG?`, `SCReen?` (PNG), `DFLASH`, `DFLASH:ETEST`, `FPGA`, `WINDow?`, `ILV`, `ILV:D0`, `ILV:CLEar`, `TEMP?`, `TEMP:OFFSet`, `BENCH?`, `LOADer:CUT`: the development and bring-up tools; OpenOSC's nearest are `SYST:STAL?`, `SYST:BOOT?` and `SYST:PERF?`.

### Outside upstream: fletto2's test builds

zoyi_gui `19d4f79` also sends names that are not in OpenOSC main at `2ada125`, only in fletto2's test builds (its README
says so): `SYST:CAP?` (a `KEY=value` list of the firmware's data kinds), `WAV:SPEC?` (FFT bins), `BODE:STAT?` and
`BODE:DATA?` (a sweep done by the meter). Not counted above.

| Name | Ours | Rec |
|---|---|---|
| `SYST:CAP?` | built; in OpenOSC main since `f7d649d` (2026-12-03 review) | done |
| `WAV:SPEC?` | missing on purpose: no FFT on the scope (owner 2026-12-17) | n/a |
| `BODE:STAT?`, `BODE:DATA?` | missing | host tool instead (OpenOSC issue review note 10, tag `v0.9`) |

## Sources

Part 1:

OpenOSC (https://github.com/bve/OpenOSC, GPL-3.0):

- `README.md` (local copy in the session scratchpad), wiki pages Controls, Menu-Map, Oscilloscope, Multimeter,
  Signal-Generator, Settings-Menu (https://github.com/bve/OpenOSC/wiki).
- `docs/SCOPE_TRIGGERS.md`, `docs/DMM_SESSION_LOGGING.md`.
- `src/application/instruments/scope_keys.cpp`, `meter_keys.cpp`, `meter_hold.cpp`, `generator_keys.cpp`,
  `generator_editor_keys.cpp`, `analyze_keys.cpp`, `decoder_keys.cpp`, `editor_keys.cpp`, `layout_keys.cpp`;
  `src/application/power_policy.cpp`, `run_mode_switch.cpp`; `include/openosc/platform/input.hpp` (key list);
  `include/openosc/settings/scope_keys.hpp`; `include/openosc/ui/components/soft_keys.hpp`.
- `src/ui/screens/scope_screen.cpp`, `meter_screen.cpp`, `generator_screen.cpp`; `src/ui/components/battery_indicator.cpp`;
  `src/ui/settings/catalog.cpp`.
- Screenshots `.github/images/*.png` (scope, scope-readouts, menu, multimeter, multimeter-large, multimeter-analog,
  multimeter-charge, multimeter-hold-modes, generator, decoder-split, decoder-uart, scheme-daylight,
  settings-uptime and others).

Ours (~/Projects/Repos/FreeHDS):

- `docs/user-guide.md` (scope, meter, generator, keys tables, menus, power), `docs/internals.md` (UI toolkit), `AGENTS.md` (rules, hardware limits).
- UI previews in `build-host/ui-preview/` (scope, scope-cursors, scope-decode, menu-root, menu-trigger,
  menu-edit, meter, meter-big, meter-current, gen, toast), rebuilt for this study with `ui_preview`.
- Real screenshots in `out/screens/` (git-ignored) (`final.png`, `decode-115200-50us-stopped.png`,
  `meter-trend-after.png`), `src/keys.h` (key list) and `src/keyev.h` (hold, repeat).
- `docs/re/horizontal-position.md`, `todo.md`.

Part 2:


OpenOSC at https://github.com/bve/OpenOSC (GPL-3.0), read 2026-11-30 at `2ada125`: `src/scpi/engine.cpp`, `common.cpp`,
`system.cpp`, `scope.cpp`, `channel.cpp`, `waveform.cpp`, `meter.cpp`, `generator.cpp`, `arbitrary.cpp`, `decode.cpp`,
`decode_settings.cpp`, `upload.cpp`, `errors.cpp`, `header.cpp`; `docs/SCPI_DESKTOP.md`, `docs/AWG.md`,
`docs/SCOPE_TRIGGERS.md`; wiki pages SCPI Reference, USB and Remote Mode, Third-Party Applications at `d96b22b`.
zoyi_gui: https://github.com/fletto2/zoyi_gui at `19d4f79` (`core/framepump.cpp`, `ui/dmmpanel.cpp`, `ui/mainwindow.cpp`,
`ui/genpanel.cpp`). Ours: [scpi.md](scpi.md), `src/scpi.c`, `src/osc_scpi.c`, `src/meter_scpi.c`, `src/decode_scpi.c`,
`src/debug_scpi.c`, `src/modes.c`, `src/shots_scpi.c`, [re/fpga-registers.md](re/fpga-registers.md),
the feature wishlist (tag `v0.9`).
