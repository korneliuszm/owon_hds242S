# User guide

Screens, keys, menus and settings of the FreeHDS firmware, for Owon's HDS25, HDS242 and HDS272 (with or without
the generator, S; a model without it has no Generator screen or row; [models.md](models.md)). Other docs: [scpi.md](scpi.md) (commands),
[loader-and-updates.md](loader-and-updates.md) (install and update), [internals.md](internals.md) (how it works),
[development.md](development.md) (build and tests). Previews of the screens are rendered by the host build
(`development.md`, "UI previews"). From a computer: Fyfar's [OpenOSC Panel](https://github.com/Fyfar/openosc-panel) in
the browser, over USB or Bluetooth, as built from the fork that takes FreeHDS,
[jlpoltrack/openosc-panel](https://github.com/jlpoltrack/openosc-panel) ([panel.md](panel.md)).

## Keys

One diagram per screen, each key drawn in place with what a tap does and, in orange, what a hold of 1 s does (greyed
keys do nothing there). The tables below say the same in words. The diagrams are generated from
`tools/gen_key_svg.py` ([development.md](development.md), "Tools").

![Scope screen keys](keys-scope.svg)

![Meter screen keys](keys-meter.svg)

![Generator screen keys](keys-gen.svg)

![Menu keys](keys-menu.svg)

![Number editor keys](keys-edit.svg)

![Prompt and running-job keys](keys-prompt.svg)

![Power-on keys](keys-power-on.svg)

## Modes

A tap of Mode switches between the scope and the meter (from the generator, back to the scope); holding it 1 s opens the generator (from the generator, the meter), as OpenOSC #293. The tap acts when the key is let go, so a hold never switches twice. `SYST:MODE SCOP|DMM|GEN` picks one. The scope boots into
the screen last shown (stored settings, below), the scope without them. The Play/Pause key's light (red, or green) shows
the screen's state ("Key light" below). What each switch does to the hardware, compared with stock, is in
[internals.md](internals.md#mode-switching-versus-stock).

Every SCPI command answers in every mode, with two limits: meter changes (function, range, autorange) are refused off
the meter screen, so a current path is never selected without its red band showing, and deep reads and decodes are
refused off the scope screen (the meter's trend borrows their record buffer). `RUN` or `STOP` off the scope sets
the state the scope returns to.

### Key light

The Play/Pause key's light is red unless the firmware pulls it green (`src/led.c`):

| Screen | Pattern |
| --- | --- |
| Scope | Green while acquiring, red when stopped. Normal waiting for a trigger: red, a short green flash per trigger. Single armed: a slow blink (1 s, half green) until it fires |
| Meter | Green while readings arrive (red after 2 s without: the meter chip has stopped answering). Held (Hold or auto hold): a double blip every 2 s, so a frozen reading is not taken for a live one. **Voltage warning: red and green alternating at 8 Hz** |
| Generator | Green while the output is on |
| Any, low battery | Three short flashes of the other colour every 10 s |

The loader alternates red and green every 250 ms (an update or recovery), stage 0 faster when it has nothing to start;
no screen's pattern repeats those.

## Scope screen

- Status bar: the state pill (`AUTO` or `TRIG` green, `WAIT` in Normal or Single orange, `STOP` red), the trigger's edge,
  source and level in the source's colour (each channel's V/div, coupling and probe are on the F1 and F2 cards); then,
  each in a fixed place, the sample rate (`500kS/s`, `18MS/s`: whole from 10 up unless an exact half, one decimal below; of the capture on screen, so a stopped scope shows the rate it
  captured at), the record map (the whole record outlined, the part on screen grey, the trigger a `T` in its source's colour;
  none while rolling), the one-letter pills in room kept for all three: `B` (blue, on every screen) while a Bluetooth
  host has sent a command in the last 10 s (the bridge's own clock sync aside), `U` once a USB host has configured the
  device, `G` (green) while the generator is on; and the battery's percentage and icon (`?`: no reading yet), as on
  the meter.
- Left margin: a numbered marker per channel at its 0 V level. Right margin: the trigger level (`T`, in the source's
  colour). Top edge of the grid: the trigger point, at the centre for offset 0 and `h` columns left of it for `h`
  (triangle at the grid's edge when it is beyond it); none while rolling.
- Measurement strip (along the grid's bottom, a panel the traces show through on every other row; solid when the screen is crowded; Display > Readouts): the Measure menu's items for one
  channel after its numbered tag, in even columns over as few rows as fit them (with Source Both a strip per channel), refreshed at 2 Hz;
  `----` when the FPGA has no value, `>`/`<` when clipped at the screen's edge, `~` before Freq and Period when the value is uncertain (the counter and the screen's own period disagree, or the counter's reads had no majority: the digits are still four, but the last ones may be wrong; the SCPI replies carry no mark; under FreeHDS's own FPGA design it never shows). Default: Freq, Pk-pk, Max, Min of CH1.
- `CAL` at the grid's top right when the calibration record looked wrong.
- V/div (Channel menu, F1 Up/Down, `CHAN<n>:SCAL`): stock's ten ranges, 10, 20, 50, 100, 200, 500 mV, 1, 2, 5 and 10 V
  per division at the BNC, for both channels. Crossing between 200 mV and 500 mV switches the input attenuator relay (a click, about
  0.1 s; the key press waits for it); every other step is electronic. With FreeHDS's own FPGA design also any V/div between them:
  Channel > Fine on (each channel has its own), Up/Down and the V/div row step 1.0, 1.1 ... 9.9 of each decade (2.1 V, 2.2 V), and
  `CHAN<n>:SCAL` takes any value to three digits (`2.35V`). It magnifies the next coarser step's trace, so a sample's steps show up to
  2.5 times as tall, readings are as fine as at that step, and a signal needs up to 1.2 divisions of swing to trigger instead of half a division. Off goes back to the nearest
  step. Checked on an HDS242S ([gateware-firmware.md](gateware-firmware.md#fine-vdiv)).
- Probe (Channel menu, `CHAN<n>:PROB`): 1X, 10X, 100X or 1000X, software only (stock has the first three); **10X on both channels at a fresh start and after Restore defaults** (before 2026-11-30: 1X), and the choice is kept with the other settings. The ranges stay 10 mV-10 V at the
  BNC; everything shown or replied for that channel is at the probe tip (V/div, soft keys, menus, measurements, trigger
  level, `CHAN<n>:SCAL`, cursors), so 10X reads 100 mV to 100 V per division, 100X 1 V to 1 kV and 1000X 10 V to 10 kV (the screen writes `10kV`, `2.5kV`; SCPI stays in volts). The trigger level reaches 4 divisions, 40 kV at 10 kV/div; the saved level is kept in counts, so it holds at any probe. Changing the probe
  keeps the trigger's counts, so its level reads 10 times higher at 10X.
- Vertical position (Channel menu, `CHAN<n>:OFFS`, in volts): +-4 div, 0.04 div per step; the ground marker follows and a trigger
  level pushed past +-4 div is pulled back. Stopped, it moves the stored trace with FreeHDS's own FPGA design; with Owon's it is
  refused (the stored record would not move with it).
- Horizontal position (Timebase > Position, `TIM:OFFS` in seconds, Left/Right in F2 and F3 mode): the trigger point
  moves left (positive) or right of the centre, 0.04 div per column, 25 columns a division. Limits: half a record right
  of the centre (-8 div at 1 ms) to 5 M samples of delay left of it; past one the value is clamped. Running, only the
  trigger point moves; stopped, Left/Right pan the stored record (100 ns/div and slower). At 5-50 ns/div, after a
  timebase change while stopped, and while rolling, the stored offset waits for Run (toast `at Run`); with FreeHDS's own FPGA
  design a stopped record pans at every timebase. Rolling
  (100 ms/div and slower), the offset is ignored as in stock: keys and menu do nothing, no marker. The offset is kept
  as a time from the Trig point's place (below), so a timebase change recomputes the columns and going back restores them. *Not checked on the scope yet*
  ([horizontal-position.md](re/horizontal-position.md), "Checks on the scope").
- Trig point (Timebase > Trig point, `TIM:REF`): 10 %, 50 % (the default) or 90 % of the screen from the left. Choosing
  one moves the trigger point there, and it stays there when the timebase changes: 10 % shows mostly what follows the
  trigger, 90 % what led up to it. Left/Right still move it from there; the position keeps counting from the centre, so
  10 % reads 4.80 div and 90 % -4.80 div. Home view, Trigger 50 % and Auto Setup bring it back. While rolling, it
  applies when the roll ends. A stopped zoom (below) still draws about the middle of the screen. *Not checked on the scope yet.*
- **Zoom (FreeHDS's own FPGA design):** stopped, the timebase (F1 Left/Right, HOR, the menu, `TIM:SCAL`) draws the stored record
  wider or closer about the middle of the screen, down to a fraction of a sample a column, where it draws straight lines
  between the samples, and up to 256 samples a column. Past that the timebase waits for Run (toast `at Run`) and the trace
  shows as it was taken. Measurements are of the part on
  screen; the sample rate stays the record's. Run captures at the timebase shown. With Owon's design a timebase changed
  while stopped waits for Run.
- Cursors (Analyze > Cursors): two time cursors and two voltage cursors in pink over the grid; the selected line(s)
  solid, the others dotted, tagged `T1`/`T2` and `V1`/`V2`. A strip above the measurements (`Cur`) shows dT, 1/dT, V1,
  V2 and dV for the Measure menu's source channel. With the cursors on and more than the screen can hold (a decode strip
  or a toast beside several measurements), the measurement strip is left out until there is room.
- Rise and fall time (Measure menu, `:MEASure:CHANnel<n>:RTIMe?`/`FTIMe?`): 10-90 % (with FreeHDS's own FPGA design of maximum to minimum, overshoot included), within +0.3 to +1.3 % of ramps with
  known slopes from 2 us to 10 ms/div; `?` when the edges are faster than a sample (a square at 1 ms/div).
- Timebases: stock's 1-2-5 steps from 5 ns to 10 s per division (a screen at 10 s/div takes 2 minutes; stock's 20 s
  to 1000 s are dropped), every one checked on the scope (internals: [Timebases](internals.md#timebases)). With FreeHDS's own
  FPGA design also any between them: Timebase > Fine on, the arrows and the Scale row step 1.0, 1.1 ... 9.9 of each decade
  (3.4 us, 3.5 us; whole ns below 100 ns), and `TIM:SCAL` takes any value to three digits (`3.47us`). Off goes back to the
  nearest step. Checked on an HDS242S ([gateware-firmware.md](gateware-firmware.md#fine-timebases)).
- With FreeHDS's own FPGA design, from 0.22.0's image, the trace at the fastest timebases (100 ns/div and faster with one
  channel, 200 with both) is the sin(x)/x curve through the samples, not straight lines between them: a 40 MHz sine looks and
  measures like a sine. The screen's readings, `WAV:VIEW?` and new references are of the curve; saved waveforms and what a computer
  reads (`WAV:DATA?`), decoding and Span Record stay the samples. **Choose Settings > Display > Interpolation > Linear for fast
  edges**, those with fewer than about two samples in them, above all with both channels on (8 ns a sample): there the curve rings, also
  *before* the edge, where the signal is still flat, and Maximum, Minimum and Pk-pk include it: by computation some 12 % of a 5 ns
  step with both channels on, 4 % with one, under 3 % of an 11 ns one. A trace near the top or bottom of the screen may show `>` for
  it. The lines go from sample to sample and add nothing, so they also show what was really sampled, and
  they keep the most captures a second with a short record (`ACQ:MDEP`: 30,000 against 8,600). Checked on an HDS242S
  ([gateware-firmware.md](gateware-firmware.md#interpolation)).
- Soft keys: for 4 s after an F-key or arrow, OpenOSC's cards over the grid's lowest half division, a title over a
  value; otherwise one line under the grid, which then shows whole: the values alone (without `CH1`, which the key's
  colour says). F1 `Scale CH1` (the selected channel's V/div and the timebase, `1V 5ns`; to two digits where the pair is too wide, the V/div
  first: `0.5V` for 500 mV, `89mV 8.9ms` for 88.8 mV and 8.88 ms), F2 `Position` (the channel, its coupling and probe, `CH1 DC 1X`), F3 `Trigger` (the source and sweep,
  `CH1 Auto`, `Roll` while rolling), F4 `Analyze` (`Menu`, which it opens;
  with the cursors on `Cursor` and the selected line, `T1` ... `V1+2`). The card that owns the arrows is filled in the
  colour of what it moves (F1 and F2 the selected channel's, F3 the source's). An open menu replaces them with its
  cards; Auto Setup shows a progress box.
- The top bar: the run state, the trigger's edge, source and level in the source's colour (each channel's scale,
  coupling and probe are on F1 and F2 for the selected channel; Up/Down selects), the sample rate, the record map,
  one-letter pills (`B` a BLE host lately, `U` USB, `G` the generator's output on), and the battery's percentage and
  icon. Left/Right move the trigger point: the toast tells
  where, and the record map's grey window shows which part of the record is on screen.
- A toast (1.5 s) tells what the screen doesn't already show: a limit reached, a refusal (`Force: Run first`), a result, a
  hint; a value you can watch change (V/div, timebase, trigger level and edge, sweep, CH2, the generator's output) gets none. Over a menu on the scope screen it takes the cards' place meanwhile; System > About (the firmware and both loader slots' versions, the time) shows a message box until any key.

## Scope keys

Keys follow OpenOSC's scheme (behaviour only, our own code): F1-F4 each pick a **mode** that owns all four arrows, and
tapping the same F key again cycles something inside it. The mode is Trigger at boot, kept over trips to the other
screens and not stored. The selected channel (CH1 or CH2, CH2 only while it is on) is used by F1 and F2.

**Colours** mean the same on every screen (owner's review, 2026-11-30): green running, on or OK (RUN, generator `GEN`
and `ON`, link, battery); red stopped, frozen or danger (STOP, the meter's HOLD and AUTO HOLD, current mode, errors,
battery low); orange focus and caution (selection, titles, toasts, OL); yellow and blue the channels (yellow is
also the meter's own colour); violet math, reference and the meter's REL; pink cursors. Readings themselves keep the
text colour: the tags, bars and bands carry the state.

**Key events.** A tap acts at once, on press (on the meter screen F1 and F2 act when let go, so that their hold, current,
never first switches V and mV). A key other than an arrow held for 1 s is a hold (F1-F4 and Play have one on the scope:
it takes back what the tap changed, then does its own work). An arrow held 0.4 s repeats every 80 ms, and the
step doubles every 4 repeats (1, 2, 4, 8, 16, then 25 = a division); on Scale (V/div, time/div) a held arrow steps
once every 500 ms instead (OpenOSC #280). A press that only woke the dimmed screen starts no
hold or repeat. In menus a repeat moves only Up/Down and the number editor; the generator screen is the same. A hold
while a menu or the message box is open, or Auto Setup runs, does nothing. Holds and repeats are *not yet checked on
the scope* (host tests only). `:SYSTem:KEY` sends them: `F2,1200` is a hold, `RIGHT,1000` a hold-to-repeat
([scpi.md](scpi.md#debug-commands)).

| Key (no menu open) | Tap | Hold (1 s) / repeat |
|---|---|---|
| F1 | Scale mode: Up/Down the selected channel's V/div (Up = larger, 10 mV-10 V at the BNC, the toast says `limit` at the ends; with Channel > Fine the next fine one), Left/Right the timebase (previous/next of stock's steps, or with Timebase > Fine the next fine one; stopped, it zooms the stored record, with Owon's FPGA design it applies at Run). Again: CH1 / CH2 | Probe of the selected channel: 1X, 10X, 100X, 1000X, 1X... (toast) |
| F2 | Position mode: Up/Down the selected channel's vertical position (+-4 div, 0.04 per press; with Owon's FPGA design running only), Left/Right the trigger point. Again: CH1 / CH2 | Home view: trigger point to its place (Timebase > Trig point, the centre by default), both channel positions to 0, toast `View centered` (stopped with Owon's FPGA design: only the trigger point, `Trig point centered` or `at 10%`) |
| F3 | Trigger mode: Up/Down the trigger level (0.2 div of the source; stopped with [segments](#segments), the segment shown), Left/Right the trigger point. Again: sweep Auto, Normal, Single; stopped, the choice keeps the stored trace and waits for Run (toast `Single at Run`) | Level to 50 % (middle of the signal's extremes, exactly 0 V when that is within half a count of it; AC: 0 V) and the trigger point to its place |
| F4 | **Analyze.** Cursors off: the Analyze menu. Cursors on: Analyze mode, the arrows move the selected cursor line; again: T1, T2, T1+2, V1, V2, V1+2 | The Analyze menu, with the cursors on |
| Up, Down, Left, Right | The mode's value: one step | Repeat: steps 1, 2, 4, 8, 16, 25 (the level steps up to 8 times as far); Scale: one step per 500 ms |
| AUTO | **Auto Setup**; tapped again, or Back, cancels it | - |
| Back | Closes what is open, innermost first: a running Auto Setup (settings back), the decode table (Decode > View back to Strip, the waveform shown), the cursors (the arrows return to the mode before), a toast. In a menu: leaves it | - |
| Measure | Measure menu | - |
| System | Settings | - |
| Play/Pause | Run / stop | Generator output on / off |
| CH1/2 | CH2 on / off (turning it off while selected selects CH1) | - |
| HOR | Next timebase (wrapping); stopped, it zooms the stored record, with Owon's FPGA design it applies at Run | - |
| Trig | Trigger edge rise / fall (with FreeHDS's own FPGA design also either, for Edge and Runt) | - |
| Mode | The meter (at the key's release) | The generator |
| Save | **Screenshot** into the scope's flash, on any screen (menus and prompts too): toast `Saved 3/20`; see [Screenshots](#screenshots) | - |
| Power, held 1 s | A "Hold to power off" box fills while the key is down (release cancels); when it is full the backlight goes off at once and the settings are written unseen, then the scope switches off | - |

The trigger point is the horizontal position: Left moves it left of the centre (1 column, 0.04 div, per press), Right
right (more of the record before it); a held arrow accelerates up to a division per repeat (the same for the vertical
position), and a repeated step stops at the trigger point's place (Timebase > Trig point). A toast gives the value, `limit` at an end, `at Run` when it waits
for Run; stopped, Left/Right pan the stored record instead and, with Owon's FPGA design, the channel positions refuse ("Run first"). Rolling,
the trigger point is fixed. With our FPGA image a Stop leaves the last picture, every capture of its frame in it, until you
move or zoom the trace or change V/div; then the last capture alone is shown.

## Cursors, Analyze menu and Auto Setup

**Cursors** (Analyze > Cursors, or F1 in the Analyze menu): two time lines and two voltage lines. F4 (cursors on) gives
Analyze the arrows and steps the selected line T1, T2, T1+T2, V1, V2, V1+V2 (the F4 card shows it). Time lines move
with Left/Right, voltage lines with Up/Down, 1 column or count per press, accelerating when held; a pair keeps its
distance. F1-F3 give the arrows to their mode with the cursors still drawn, F4 gets them back at the same line, Back
closes the cursors.

**Analyze menu** (F4 with the cursors off, or held with them on; F1-F3 jump to the first three rows): Cursors,
Measure, Decode, Auto Setup, Home view, Trigger 50 %, Force trigger, Readouts.

**Auto Setup** (AUTO; run on the scope with a 40 MHz sine, 2026-11-30, when 500 mV was the lowest range: 10 ns/div,
500 mV, trigger at the middle, under a second). It sets the sweep to Auto and first looks at the screen at 100 ns and 2 us/div, where a period from
83 kHz to 60 MHz shows twice at 250 MS/s: the counter at 1 ms/div (500 kS/s) takes 40 MHz for 416 Hz. Then it
picks V/div for each channel that is on so the peak-peak fits in 6.4 of the 8 divisions and the trace stays on the screen at the channel's position (with no signal at the range it started on, it looks again at 50 mV and 10 mV/div and the starting timebase, so a 20 mVpp signal found from 1 V/div), and the timebase for about
2.5 periods of the trigger channel (below) in the 12 divisions; the trigger stays on the channel selected as its source when that channel has a signal (only if it has none does it go to the larger one, as OpenOSC does) at the middle of
its signal (AC: 0 V) and the trigger point to its place (Timebase > Trig point); never 5 ns/div (2.4 periods of a 20 times interpolated trace).
It stops when a round changes nothing (usually the third), after 8 rounds or 15 s; the toast says `Auto CH2 1V 200us 1kHz`. With no signal (under 5 counts, 0.2 div) V/div, timebase and sweep come
back, the trigger level goes to 0 V (an old level could miss the next signal), and the toast says so. AUTO, Back or Mode cancels and restores V/div, timebase and sweep. Positions, coupling,
edge and CH2 on/off are never touched (with FreeHDS's own FPGA design, a trigger type other than Edge, or either edge, becomes Edge, rising, and comes back
with its edge when Auto Setup is cancelled or finds no signal), and it takes at most one attenuator relay change per channel and round. The algorithm:
[internals.md](internals.md#auto-setup).

The generator output is not on AUTO: use the generator screen (F4, Play/Pause, Auto), `OUTPut`, Settings >
Generator, or hold Play/Pause on the scope.

## Settings and menus

System opens **Settings**: Channel 1, Channel 2, Trigger, Timebase, Acquire, Measure, Decode, Display, Reference,
Generator, System. F1-F3 jump to Channel 1, Channel 2 and Trigger (from System, F3 is two presses); the others by Up/Down and
Right. Every page is two levels deep at most. The Measure key opens the Measure page and F4 the Analyze menu; the
generator has its own screen (Mode held) and the hold on Play/Pause.

Keys in menus: Up/Down select (wrapping); Right or F1 opens a submenu, steps a choice forward, flips a switch, starts
editing a number or runs an action; Left or F2 steps a choice back (Left on other rows leaves the page); Back or F4
leaves, closing the menu at the top. The Settings and Analyze pages' F1-F3 jump to their rows instead (their cards say
so). Editing a number: Left/Right pick the digit (it starts one below the value's leading digit: 480 mV in 10 mV
steps), Up/Down change it (clamped), F2 changes the sign, F1 applies, Back/F4 restores the old value. The generator's Frequency editor (here and on the generator screen) starts on the **1-2-...-9 grid**: Up/Down step 1, 2 ... 9 x 10^n Hz
(900 Hz, 1 kHz, 2 kHz ... 9 kHz, 10 kHz ...; a step back returns to the same value, a value off the grid goes to its neighbour in the
direction pressed, and the shape's limit stops it: 25 MHz for every shape); Left multiplies by ten and Right divides by ten (a decade, within the same limits), and F2 (`Digits`) switches to
the digit editor for an exact value (the cards say which). Changes apply as
they are made, through the same setters SCPI uses, and a change over SCPI redraws any open menu. Play/Pause, Auto,
CH1/2, HOR and Trig keep their direct meaning with a menu open; Measure and System switch to their menu.

| Menu | Live | Shown, not yet settable (muted) |
|---|---|---|
| Channel 1, 2 | V/div (10 mV-10 V at the BNC, named at the probe tip), CH2 Display (CH1 is always on), Coupling (DC, AC, GND: GND reads 0 V whatever is connected; F2 names it), Probe (1X, 10X, 100X, 1000X), Position (+-4 div; stopped, only with FreeHDS's own FPGA design), BW limit (about 20 MHz: a 25 MHz sine drops about 5 dB), Fine (FreeHDS's own FPGA design: V/div and Up/Down step between the steps, above; muted with Owon's) | |
| Timebase | Scale (5 ns-10 s), Position (0.04 div steps, +-10000 div in the editor, the limits clamp it; muted while rolling), Trig point (10%, 50%, 90% of the screen), Mode (Auto: roll from 100 ms/div, as stock; Roll: from 20 ms/div; Normal: never, slow timebases sweep and trigger), Fine (FreeHDS's own FPGA design: Scale and Left/Right step between the steps, above; muted with Owon's) | |
| Trigger | Source (with CH2 on; with FreeHDS's own FPGA design also Gen, [below](#trigger-out)), Edge, Level (whole counts, within +-4 div: 0.4 mV at 10 mV/div, shown to 3 digits; the editor's Up/Down move it at least one count, 40 mV at 1 V/div, so every press applies), Trigger 50 % (as the F3 hold; closes the menu), Sweep (stopped, it keeps the stored trace and acts at Run), Coupling (DC or AC; below), Force trigger (also in Analyze: one frame now without a trigger, so a waiting Single capture completes and Normal shows what is at the input; only while running), Save on Single (a [screenshot](#screenshots) of each Single capture that finishes by itself, below). Only with FreeHDS's own FPGA design ([gateware-firmware.md](gateware-firmware.md#trigger-kinds-and-holdoff)): Type first (Edge, Pulse, Runt, Window, Slope, Timeout, Nth edge and, with an FPGA image that has it, [UART](#uart-trigger)) and only its rows: Pulse width and Slope a When (Greater, Less, Inside, Outside, Any) with Lower and Upper times (1 ns to 1 s, in steps of the trigger's sample, 8 ns or 4 ns; the one the condition doesn't use greyed; Inside and Outside take them in either order); Runt none (it has no width condition); Runt, Window and Slope a Level 2, drawn as a hollow `T` beside the first (Up/Down move the first; the top bar shows the type's sign in place of the edge); the Edge row named for what it picks (Polarity, Window Enter/Exit, Stays High/Low), with Either (a double arrow in the top bar) for Edge's edge and Runt's polarity, back to rising with another type; Timeout a Time, Nth edge an Idle time and a Count; Coupling also LF reject, and Noise reject (both below); and Holdoff (0 off, up to 1 s: a trigger counts only that long after the last). In Auto the scope's own trigger waits the type's time and the holdoff more, so a long timeout still triggers for real; slow timebases that would roll take triggered records with any type but Edge; Auto Setup sets Edge, rising (given back when it finds no signal or is cancelled). With Owon's design these rows are not shown and a stored type is kept for later | - |
| Acquire | Mode (Sample, Peak: the FPGA keeps each interval's extremes, so a 10 us pulse shows at 50 ms/div; the record then holds them too, which shifts its mean); with Owon's FPGA design the record is always 8K. Only with FreeHDS's own FPGA design (in development, [gateware-firmware.md](gateware-firmware.md)): Mode Hi-res (each value the mean of the samples in its interval, 3 at 10 us/div, 25 at 100 us/div, 250 at 1 ms/div: less noise, for a shorter record of 8000 values a channel), not shown with Owon's design; at its fastest timebases, about 10 to 50 us/div, a small signal's period, duty, widths and rise and fall times stay blank, its frequency still reads. Mode Average (from the FPGA image after the first) shows the mean of the last Averages captures (2x to 32x, 8x at first), each lined up at its trigger: noise falls by the square root of the number (32x: 5.7 times) at every timebase and without losing bandwidth, but the signal must repeat and trigger, and it takes a while to follow a change. The record is 8000 values a channel. Single stops by itself once all are in, Stop keeps those so far; any change of a setting starts again, and while the trace rolls or Auto finds no trigger nothing is averaged. Segments and Show: see [Segments](#segments). In the other modes the record then always uses the whole memory, at a higher sample rate than Owon's: 32K values running and 64K for a Single with one channel, half of each with two. A Single writes over the record shown, so Stop lets a Single under way finish, however long it takes, and stops then with its record: meanwhile the top bar shows `WAIT`, as for a Single armed; a second Stop stops at once, with no record; Stop also waits for a Single's trigger, however late; a message says why (`Waiting for trigger: Stop again to end`, or `Waiting for capture: ...`), and Save on Single saves that record. Running, Stop is at once and keeps the last record. The decoder waits for a Single's record, and after a setting for one begun after it; references keep what the screen shows | |
| Measure | Source (with CH2 on: CH1, CH2 or Both, a CH1 and a CH2 panel side by side with the first 4 items ticked, measured on the screen, CH1's alone while CH2 is off), Frequency, Period, Peak-peak, Amplitude (`Amp`: top minus base, the FPGA's or the record's with Span Record; with FreeHDS's own FPGA design the trace's two levels without overshoot, as on a Keysight 4000X, and for a sine, a triangle or noise the peak-peak), Maximum, Minimum, Mean, RMS, Rise time, Fall time, Counter (`Ctr`: the gate counter at 5 digits, e.g. `1.0000kHz` (more would show the scope's own clock error); `----` below about 4 Hz or without a signal), Duty (positive width over the period, in %), Span (Screen; Record: stopped, max, min, pk-pk, amplitude, mean and RMS come from the whole record, read once a stop, and the panel title says `CH1 Record`; running, the screen as always) | |
| Generator (the S models; Settings > Generator; the screen is Mode held) | Output, Shape, Wave (Arb's library shape, or User: a waveform loaded over USB), Frequency (1 Hz-25 MHz for every shape), Amplitude (10 mV-5 Vpp), Offset (+-2.5 V; amplitude and offset stay at 1 Vpp, 0 V with a fallback record), Load (High-Z or 50 Ω: amplitude and offset are set and shown at the load; Gen Out is a 50 Ω source, so at 50 Ω the open-circuit output is twice the figures and the limits halve, 2.5 Vpp and +-1.25 V; changing the load keeps the figures, as stock, `OUTP:LOAD`) | |
| Display | Grid (On/Off: the frame and the grid dots together, as the FPGA draws them in one colour), Readouts (measurement strip), Cursors (also in Analyze). With our FPGA image also Persistence (Off, Infinite: the highest and lowest level each column has reached stays behind the trace, dimmed, until you change the timebase, V/div, position, trigger or channels; off while rolling) and Clear display (starts it again; after a Stop it also shows the last capture alone), and Interpolation (Sinc, the default, or Linear: the trace between the samples at the fastest timebases, [above](#scope-screen); muted with an FPGA image that can't) and Thin trace (On/Off, off by default: the traces one pixel thick instead of three; noise still shows in full, so a noisy trace stays thicker; muted with an FPGA image that can't) | |
| Reference | Source (CH1, or CH2 while on), Slot (R1-R4), Save, Clear, R1-R4 (Off, Fixed, Follow; muted while empty): [below](#reference-waveforms) | |
| System | Brightness (1-10; `SYST:SET "display.brightness"` in percent, 10-100), Colors (Standard or High contrast: black background, white text, saturated accents, on every screen at once; the traces and grid keep their colours, which the FPGA draws; `SYST:SET "scope.appearance.scheme","current"\|"high_contrast"`), Dim after, Auto off, Wake on (what restarts those two timers besides a key: Keys only, Meter, Scope or Both; Meter: a reading that moves a tenth of its range, an autorange step, or OL turning into a value (leads put on a part; the only change continuity and diode count), not in mV or hold; Scope: a triggered capture while running; only the screen on show counts, as OpenOSC #169), Key beep (50 ms a key press, off by default), Restore defaults (asks first: F1 Restore, any other key cancels), Self calibration (it runs DC coupled without the BW limit and puts both back), Trim results, Reset trims (asks first), FPGA image ([below](#fpga-image)), About | |

Frequency and period come from the FPGA's **gate counter** (whole cycles of the input over a 125 MHz clock, gated about
67 ms), whatever the timebase: 25 MHz reads right at 1 ms/div, 20 Hz at 1 us/div (measured 2026-12-01). Below about 4 Hz,
or with no signal, it has no count and the period counter on the samples is used, with the screen's period as a check
(`~` marks a value they disagree on; Owon's FPGA design only). Stopped, they keep the count taken with the frozen trace.

Trigger page row moves (for `:SYSTem:KEY` sequences): Trigger 50 % is row 4, after Level, so Sweep and Coupling are
one row lower than before; it is still in Analyze as well. Scripts need no row walks for Trigger 50 %, Home view and
Single: `ANAL:ACT TRIGGERMIDPOINT`, `CENTERCHANNELS` plus `RESETPAN`, `ARMSINGLE` ([scpi.md](scpi.md#menu-rows)).

Trigger coupling is DC or AC, as in stock, and with FreeHDS's own FPGA design also LF reject. Each channel keeps one
level for DC and one for the others, so
switching brings back that coupling's level (AC starts at 0 V). AC removes the signal's mean before the comparator
(checked on the loopback, with the position moved too). With FreeHDS's design AC takes out what is slower than about
10 Hz, and **LF reject** what is slower than about 39 kHz: hum or a slow swing under a fast signal doesn't move the
trigger. A signal slower than that no longer reaches the level: use DC or AC for it. Only the trigger sees the coupling,
the trace stays as it is.

**Noise reject** (only with FreeHDS's own FPGA design, every trigger type; off by default) keeps noise on a slow edge
from triggering: before the next edge counts, the signal has to move about a division away from the level, twice the
usual. A signal smaller than that no longer triggers, and its frequency then comes from the screen, not the counter.

### Segments

With FreeHDS's own FPGA design (from the image after the first): **Acquire > Segments** 2, 5, 10, 25, 50, 100 or 200 splits the memory
into that many records, each of one trigger and at least the screen's width. Between them nothing is stored, so events far
apart, or closer together than the screen could follow, are all kept, at a higher sample rate than one long record would have: at 1 us/div
250 MS/s up to 10 segments, 125 at 25, 62.5 at 50, 16 MS/s at 200 (one channel).

- **Single** takes that many and stops. **Run** goes on and always keeps the newest; Stop keeps all that are complete. Only real triggers
  count, also with the sweep Auto, and nothing rolls. The line at the top left counts: `12/25`, then `25 of 4120` once the oldest are
  given up.
- **Stopped,** Up and Down in Trigger mode (F3) step through them, 1 the oldest. The line shows which one, its time after
  the first held and after the one before, `7/25  12.3456ms  +43.210us`. Measurements, cursors, zoom, decoding and a saved CSV are of the
  one shown. **Show All** (the row below) draws them all, the chosen one bright and the others dim.
- Segments and Average replace each other. Auto Setup and Self calibration put segments aside meanwhile. After a power-on they are off, with
  the number kept.
- To a PC: `python tools/host/hds.py segments` writes every segment as a CSV and a list of their times.

### UART trigger

With an FPGA image that has it (0.24.0's or newer; tested on an HDS242S), **Trigger > Type UART** triggers on what a serial line says:

- **Event:** a **Start** or **Stop** bit, **Data** (a byte), a **Parity error**, or a **Framing error** (a stop bit that is low; a break too).
- **Compare** and **Value**, for Data: the byte is equal, not equal, greater or less. The value is set in hex digits; **Base ASCII** shows it as the
  character where it prints.
- **Burst** and **Idle:** only the Nth byte after a silence of at least Idle counts (1 to 4096; 1 us to 10 s). Burst 0 is OFF: any byte.
- **Level** goes between the line's two voltages; Trigger 50 % finds it. There is no Coupling: the trigger is DC.

The baud rate, data bits, parity and polarity are those of [Serial decode](#serial-decode) (RS-232 there means a line that idles low; bits, parity and
polarity have no menu row but SCPI commands), so set up the decoder first and check that it reads the line. With its Baud on Auto the trigger takes the rate the decoder
found last (choosing Auto again starts afresh). In Normal a rate that is no longer the line's never triggers, so nothing new comes to find another in: after 3 s
without a trigger a message says so, and Force trigger brings a capture to find it in (again, if that one fell in a pause of the line). The message comes once for each rate. Until there is a rate the top bar says `No baud` in place of the level and each start bit triggers, so that there is something to decode. **Set the
baud rate yourself where you know it**: a line that sends only a few different bytes can look like a slower one. `Too fast` means above 15.6 Mbaud, `No parity` that
Parity error is chosen with no parity bit set: that never triggers.

The trigger point is in the middle of the bit that decided: the stop bit, or the start bit for Start. After a change of the format the trigger
needs a short pause on the line (12 bits) or 16 good bytes to find its place. On a line that never pauses and sends letters or digits alone it can
find a wrong one and trigger on bytes that weren't sent, until a pause of one byte.

### Trigger out

With FreeHDS's own FPGA design (from the image after the first), **Trigger > Trigger out** gives a pulse for each trigger the scope takes, to start
another instrument. **Output** chooses where:

- **Comp**, the probe compensation terminal, 3.3 V: the pulse at once, in place of its 1 kHz. Signal **Gen cycle** gives the generator's rhythm
  instead, high while its waveform is above its middle (a library or loaded shape: in the first half of its period). The terminal falls at once
  but rises late and slowly (measured on an HDS242S: some 1.4 us late, then 1.5 us to two thirds into a 1X probe), so time from its falling
  edge: Inverted gives a low pulse at once, about 1.4 us longer than Width. A high pulse shows only from about 2 us of Width, and the
  generator's rhythm only up to some 200 kHz.
- **Gen Out**, 0 V to 1.8, 2.5 or 3.3 V (Level; half of it into 50 Ω): in place of the generator. Choosing it switches nothing on: the pulse
  comes only with the generator's own Output (its screen, its menu row, Play/Pause held, `OUTP ON`), and the generator's screen says so. With the
  output on, choosing Gen Out, its Level or Inverted is refused: `Switch Gen Out off first`. The generator's settings are kept, and changes to
  them wait until another Output is chosen; then it is off. The pulse grows to its level in about 2 s
  (3.5 s just after the generator was on) and goes in 0.7 s, so that the output never leaves 0 V to the level chosen. On the way the pause between
  pulses may stand up to an eighth of the level above 0 V, still a low; Inverted, it rises slowly from low to high, and an input may count
  several edges: connect it, or start counting, once the output is up.

Width is 8 ns to 500 us (5 us at first: the terminal shows a high pulse only from about 2 us); Inverted turns the signal round. The pulse comes about 0.3 us after the crossing (measured on an HDS242S).
Auto's own triggers give none. Nothing of this is kept: after each power-on the terminal has its 1 kHz and Gen Out is the generator's, off.

**Source Gen** (Trigger > Source) triggers on the generator's cycle, however small or noisy the circuit's answer on the channels is: with Average it
brings out a response below the noise. Edge and Nth edge only, with neither level nor coupling, and not while Gen Out carries the trigger out. After
a power-on the source is the channel again.

## Self calibration

Trims found with stock's FPGA design and with FreeHDS's own are kept apart, and each is used only with its own: after a change of
design run both steps once.

Settings > System > **Self calibration** trims this unit's own errors, in two steps, each with a prompt (F1 starts it, F2
skips it, Back or any other key quits). It needs no terminators and sends nothing stock's factory calibration does
(AGENTS.md); about 30 s a step by the waits it makes (not timed on the scope). Not run on the scope yet (todo.md has the test plan).

1. **Zero** (prompt "Disconnect both inputs"): no cable from Gen Out (its off level is not 0 V: -8.7 counts at 10 mV/div on
   this unit), best a 50 ohm terminator on each BNC or each probe tip on its ground clip; open BNCs work but pick up hum. The
   generator output is turned off. Per range, 10 mV to 10 V, CH2 is turned on and both channels are read at position 0 at
   10 ms/div, starting from stock's registers (any earlier zero trim is cleared first, so a wrong one cannot make it refuse).
   After every range or trim change it waits (1 s), and between records 0.4 s, so each record is a fresh one. The mean of the
   first 100 ms of a record (a whole number of 50 and of 60 Hz periods) is the reading; the routine moves the position DAC
   (`50`/`51`) until a 0 V input reads 0 (within 0.3 count, up to 4 corrections) and keeps the step as that range's zero trim,
   so the trace, the measurements and the trigger all read from the right zero. Refused, with nothing stored: a clipped input;
   a record with more than 10 counts peak-peak (30 at 10-50 mV/div, where an open BNC picks up mains hum: there it is read
   three times and the means must agree within 0.3 count); a mean more than 20 counts from 0. The box names the channel and
   range. A step takes about 30 s.
2. **Image** (prompt "Connect Gen Out to CH1"; a plain BNC cable, a 50 ohm feed-through on it is fine). CH2 is turned off
   (250 MS/s needs one channel), the generator gives a 31.25 kHz sine of about 6 divisions at each range (up to its 5 Vpp)
   and per range the routine finds the `5A` trim (+-24) that minimises the image at 125 MHz - 31.25 kHz that the two ADC
   halves' gain difference makes (about -43 dB stock; this unit's hand-found trims bring it to -62..-70 dB;
   [internals.md](internals.md#self-calibration)). A range where the tone is under 20 counts (5 V and 10 V from 5 Vpp, 2 V
   through a feed-through) takes the nearest measured range's trim, marked `c`; `*` marks a trim at its limit (2 V:
   the gain difference is more than 24 steps). No signal, a clipped one, or no range with 20 counts is refused with
   nothing stored; the generator is off afterwards and its own settings are back.

While a step runs the progress box shows it (Back cancels everything: trims and every setting come back); after the
second step, **Trim results** shows per range the offset each zero trim removes (mV at the BNC, from the stored trim),
the `5A` trim and the image after it (dB below the tone, from the last run since power-on, else `--`). **Reset trims**
(asks first) sets all zero and `5A` trims to zero, which are stock's registers. The zero trim fixes what is read from the mean (Mean, RMS, the position and the trigger level) but not Vpp, Max or Min, which
include the noise (kept per range: `:SYSTem:TRIM:RESults?`). The trims are kept over power-off (not touched by Restore
defaults), are the ones `:DEBug:ILV` shows, and carry a tag of this unit made from its calibration record: trims from another
unit (a copied flash) are ignored at boot and refused by every command. A refused or cancelled run leaves nothing behind:
the next one starts from the stored trims; commands: [scpi.md](scpi.md#self-calibration).
The screen is used meanwhile: the scope's settings, positions, CH2, timebase, sweep and the generator are put back
after each step, and a screen or power change, or the loader, cancels it the same way.

## FPGA image

The scope can run FreeHDS's own image in its FPGA instead of stock's. A release carries it as `freehds-fpga-<version>.fpga`:
take it with the same release's `app.bin`. It has run on an HDS242S; on the HDS25S it is untested. The browser flasher
(https://jlpoltrack.github.io/FreeHDS/) sends it with nothing to download: **Update over USB**, then **Update to
<version>** gives the scope the latest release's firmware and FPGA image, whichever it lacks, says so when it has both,
and shows the install until it is done, through the scope's restart with the new image (**Use my own files instead**
takes a build of your own). After **Restore Stock** on the scope it sends no FPGA image unless you click **Install our
FPGA image anyway**. Or with
`python tools/oscupdate.py app.bin freehds-fpga-<version>.fpga` (or `--ble`; the `.fpga` file alone works too). Both only
hand it to the scope's firmware, which installs it.

The scope then **installs it by itself**, within seconds: it keeps a copy of stock's image, the first time also tests putting that back, writes
FreeHDS's and checks it. This takes a minute or two, and you can go on using the scope; a notice shows how far it is. Leave the scope on if you can: switched off,
it starts with stock's image and goes on next time. The first time, with stock's design still in the FPGA (it can't load another), it asks you at the end to
**switch the scope off and on**; a later update restarts the scope with it at once (it waits only for a save or a running meter log). It waits while the generator is on or the battery is low, and says so if it can't install.

Settings > System > **FPGA image** (scope screen) shows what the FPGA runs and what is stored:

- **F1 Install FreeHDS**, then F1 again: installs the stored image now, with a progress box; meanwhile the keys do nothing.
- **F2 Restore Stock**, then F1: stock's image back from the copy, and it stays (also over Restore defaults) until you install again or send a newer image. F1 Load now starts
  the scope over with it.

If the screen stays dark after the scope was switched on with a new image, leave it on for two minutes: it puts stock's image back by itself. Then
switch it off and on. From a computer: `python tools/oscupdate.py --fpga-stock` (or with `--ble`).

## Generator screen

System opens the **System** page the other screens share (Brightness, Colors, Dim after, Auto off, Wake on, Key beep, Restore defaults, About);
the screen itself shows every generator setting.

Status bar with `GEN`, `ON`/`OFF`, shape (a library shape by its name) and the frequency to the hertz, and `50Ω` with
that load; a preview of two periods scaled to the signal (the smallest of +-20 mV ... +-5 V in 1-2-5 steps that holds
both levels) with the levels and the period above and below it, and at 50 Ω the open-circuit amplitude (twice the
figures: what an unloaded jack carries); rows Shape, Frequency, Amplitude, Offset, Duty (pulse),
Symmetry (ramp) or Wave (Arb), Load, Output; card keys. Changes apply as they are made (Timed's times with Apply).

Shapes: Sine, Square, Ramp, Pulse, Triangle, Arb and Timed. **Triangle** rises and falls for half the period each; the
ramp's own Symmetry is kept apart from it (`SOUR:FUNC TRI`).

Shape **Timed** is a pulse given by its two times instead of a frequency and a duty: **High time** and **Low time**, each
1 µs to 9999.999 s, exact to 8 ns. For 1 s every 30 s set 1 s and 29 s; for 1 ms every 10 ms, 1 ms and 9 ms (the
period, their sum, stands in the status bar and under the preview). F2 edits the high time and F3 the low one; in the editor
F2 changes the **unit** (µs, ms, s) and keeps the number, and the time plays only once Apply is pressed, so no value on the
way reaches the circuit. Switching the output on starts with the high time (under Owon's FPGA design with the low one). A new time counts from the next edge; a
shorter one in place of more than 1 s brings that edge at once. Amplitude, Offset and Load are the other shapes': for
0 V and 5 V set 5 Vpp and an offset of 2.5 V (`SOUR:FUNC TIM`, `SOUR:TIM:HIGH`, `SOUR:TIM:LOW`).

Shape **Arb** plays a library shape, chosen on the Wave row (Left/Right): StairUp, StairDn, StairUD (eight or five steps),
ExpRise, ExpFall, Log, Sinc, Gauss, Lorentz, HSine (half-wave rectified sine), AmpALT and AttALT (ten cycles under a rising or
falling envelope), BesselJ and BesselY (J0 and Y0 over about 30 radians). They are stock's list (its `ARB_X2` left out),
computed by the scope (our formulas, not stock's tables), up to 25 MHz as every shape. Each fills the amplitude from its lowest
to its highest point, so Offset sets the middle of those two, not the shape's zero (`SOUR:FUNC ARB`, `SOUR:ARB:WAVE`). Changing the shape leaves the output as it is, here, in Settings > Generator and with `SOUR:FUNC` (stock's `:FUNCtion` and its menu switched it on).

Arb also plays a **waveform of your own**, drawn or loaded in the Arbitrary workspace of Fyfar's OpenOSC Panel or sent
with OpenOSC's `SOUR:ARB:DATA` ([scpi.md](scpi.md#arbitrary-waveform)): 2 to 1024 points, played over USB only (BLE
can't carry the upload). It shows as Wave **User, N points**, the preview draws it, and the Frequency row becomes
**Sample rate** (1 S/s to 20 MS/s; F2 edits it): the waveform repeats at the rate divided by its points. Point value 0
is the low level and 4095 the high one, so Amplitude and Offset work as for the other shapes. Left/Right on the Wave row
goes from the library to User and back while a waveform is loaded. It stays until power-off and isn't saved: after a
restart Arb plays its library shape.

| Key (generator) | Does |
|---|---|
| Up, Down | Select a row (a held arrow repeats; so do the arrows in the number editor) |
| Right | Shape or Wave: next; Load: High-Z or 50 Ω; Output: on/off; a number: edit it in place (number editor as in the menus) |
| Left | Shape or Wave: previous; Load: High-Z or 50 Ω |
| F1 | Next shape |
| F2, F3 | Edit frequency (a waveform of your own: its sample rate; Timed: F2 the high time, F3 the low one; Up/Down on the 1-2-...-9 grid, Left/Right a decade, F2 for digits: see Settings and menus), amplitude |
| F4, Play/Pause, Auto | Output on / off |
| Mode | The scope (at the key's release); held: the meter |

## FFT

On the HDS242S (V12 board) **Analyze > FFT > Show** replaces the waveform with a spectrum of CH1 or CH2: 0 Hz to half the sample rate across 300 columns, a 7-division plot of 10 dB each (or linear volts). Settings: source, window (Hann, Blackman, rectangular), points (1K, 2K, 4K), unit, and the top level (Auto, or a fixed dBV or volts). The pink marker sits on the peak and its frequency and level show at the top right; Left/Right move it, Up/Down change the top level. F1-F3 hand the arrows back to the menu. Back closes the view. The spectrum refreshes about twice a second while running, once when stopped. Timebases of 20 ms/div and slower have no record to read ("too slow"). Settings are not kept over power-off. Commands: [scpi.md](scpi.md#fft).

## X-Y and component tester

HDS242S (V12 board) only: **Analyze > X-Y > Show**.

**X-Y** draws CH1 across and CH2 up, 25 pixels a division each way. Each channel's V/div and position work as usual and scale and move the figure. Two sines of related frequencies give Lissajous figures. A very dense picture (noise) is drawn as points. Back closes the view.

**Component** shows the current-voltage curve of a part, driven by the generator through a series resistor:

```
Gen Out ----+---- resistor ----+---- part ----+
            |                  |              |
           CH1                CH2          ground (Gen Out, CH1, CH2)
```

- CH1 goes on Gen Out, CH2 on the joint of the resistor and the part. All three grounds are one: connect them to the part's other end.
- Use direct leads (1x), not 10x probes: the tester takes both channels as 1x.
- Test only parts that are out of circuit, and discharge a capacitor first.
- Up/Down choose the resistor you fitted (100 ohm, 1k, 2k, 10k, 100k), Left/Right the test frequency (50 Hz, 500 Hz, 5 kHz). Play holds the curve. Back and F1-F3 leave.

The voltage is across the part (500 mV a division), the current through it (the scale shows at the top right). Under them: Open, Short, R, C, L, R with C or L, or Diode with the voltage across it at the most current each way. Treat the values as estimates (about 5-10 %).

The generator gives at most 2.5 V each way, so a Zener or a blue or white LED that needs more reads as Open in that direction. Small capacitors need the higher frequencies and resistors; the cable's own capacitance (about 100 pF a metre) is part of what is measured.

While it runs, the tester sets the generator (sine, 5 Vpp, 0 V, High-Z), both channels (on, 1 V/div, DC, 1x, bandwidth limit, position 0), the timebase and Auto sweep, and gives everything back when you leave. Nothing of it is saved.

## Serial decode

Not in stock. System > Decode chooses the protocol (Off, UART, I2C, SPI, RS-232, RS-485, LIN, CAN, Modbus, 1-Wire, MDIO, IR, WS2812), its source channel (UART or RS-232
data, I2C SDA or SPI clock; the other line on the other channel) and the UART baud (Auto or 1200-921600), the same settings as the
`DEC:*` commands (OpenOSC's names; `DEC:DATA?` gives the last decode as CSV). While a protocol is on, the scope screen decodes the record every 500 ms (each read stops the
acquisition briefly) and shows a strip above the soft keys: a tag with the protocol and baud, or why nothing decoded,
then a box per frame with the value in hex (I2C addresses with `R`/`W`), red on a framing or parity error. For UART,
RS-232 and RS-485, Decode > **Show as** shows the bytes in ASCII or decimal instead ([below](#serial-decode)). Stopped,
each box sits under its frame; a frame that starts under the tag is drawn from the tag's end on, its box open there (one that
ends under it isn't shown: move the trace, or use the table). Running, the frames are listed in order from the left instead, because the capture is
another acquisition than the drawn one ([why](internals.md#deep-read-and-decode-alignment)); stopping or starting
decodes at once. RS-232 is UART on a line inverted as the standard has it (a mark below 0 V), whatever
`DEC:UART:POL` says; its threshold is found from the signal, as for the others.
RS-485 decodes UART too, by default across the pair: A on CH1 and B on CH2, ground clips on both, DC coupled (Input
`CH1-CH2`). The two may sit at different V/div, probes and positions; the difference is taken in volts. Input `Receiver`
decodes a transceiver's RO pin on the Source channel instead.
LIN reads the bus wire on the Source channel at the Baud set (Auto finds it; most buses run at 19200 or 9600): each
frame shows its ID (`ID12`), the data bytes and the checksum (`CKBB`), red when the ID's parity or the checksum is
wrong. The checksum is taken as LIN 2's enhanced one; `DEC:LIN:CHEC CLAS` sets LIN 1's. A frame that starts before
the record does is skipped, as its break isn't seen.
CAN reads a transceiver's RXD pin on the Source channel (Input `Receiver`), or the bus itself with CANH on CH1 and
CANL on CH2 (Input `CH1-CH2`). Bit rate Auto finds the rate; the timebase must give 4 samples a bit or more (the tag
says "too slow" otherwise). Each frame shows its ID (`ID123`, 29-bit IDs in 8 digits, `R` a remote frame), the data bytes and the CRC
(`CK1A2B`), red on a stuff error or a wrong CRC; `DEC:DATA:RAW?` adds `-` when no node acknowledged it. A frame that
starts before the record does is skipped. CAN FD frames show `FD123` for their ID and up to 64 data bytes; their data
phase is read at `DEC:CAN:FD:BITR` (default 2 Mbit/s). On an FD bus set Bit rate: Auto would find the data rate.
One bus wire on a probe works too (Input `Receiver`, its ground clip on the bus's ground), and so do swapped leads with
`CH1-CH2`: where no frame reads right, the signal is tried upside down, and if a frame then does (its CRC and its end
right) the frames are shown and the tag says `inv` (`CAN 500k inv`). CANL alone reads as a receiver's pin does, without `inv`;
CANH alone, or CANH and CANL swapped, with it. Running, a signal that isn't CAN is tried that way every 2 s, so `inv` can take as long to
appear; it goes when a frame reads the right way round, a decode setting changes, or no frame has read right for 10 s.
Not yet checked on a scope.
Modbus decodes Modbus RTU on RS-485's Input (the pair, or a receiver's pin on Source) with UART's Baud and the
`DEC:UART:*` parity and stop bits (Modbus's own default is 8E1, UART's 8N1: set `DEC:UART:PAR EVEN`). Each frame shows
the address (`A11`), the function (`F03`), the data and the CRC (`CK8776`), red when the CRC is wrong. A frame needs
3.5 characters of silence before it, so one already running when the record starts is left out.
1-Wire reads the bus wire on the Source channel at standard speed: each reset shows `RST` (red when no device
answered with a presence pulse), then the ROM command (`C33`) and the bytes; after Read ROM or Match ROM the ROM
code's last byte is checked as its CRC (`CK..`). Use a timebase that gives 4 samples in 15 µs or more (the tag says
"too slow" otherwise); a reset takes about 1 ms, a byte about 0.5 ms. Overdrive speed is not decoded.
MDIO (an Ethernet PHY's management bus) takes MDC on the Source channel and MDIO on the other. Each frame shows
`R0C.01` (read, PHY 0Ch, register 01h) or `W..` for a write, then its 16 data bits; a read no PHY answered is red.
Clause 45 frames show as `X` with their fields by position.
IR decodes a remote's codes from an IR receiver module's output pin on Source (NEC, RC-5 and RC-6): each frame
shows its format (`RPT` for NEC's repeat code, `T` when the toggle bit is set) and `address.command`. A NEC frame
takes about 70 ms: pick a timebase that fits it in the record and still gives 4 samples in 560 µs.
WS2812 decodes addressable LEDs (WS2812, WS2812B, "NeoPixel") on DIN at Source: each LED shows its green, red
and blue bytes, counted from the reset before them. It needs a fast timebase (20 MSa/s or more), so the record
holds about 13 LEDs; move the trigger to see later ones. Four-byte (RGBW) LEDs are not decoded.

Decode > **View** Table shows the frames as a table over the whole grid instead of the strip (the traces are hidden; kept
over power-off; `SYST:SET "scope.decoder.view","table"|"annotations"`): the tag and which rows show (`21-34 of 120`),
then a row a frame with its number, its time from the trigger (from the record's start in roll mode; µs, ms or s by the
record's length), the value as `DEC:DATA:RAW?` gives it (I2C `S50W+`: start, address, R/W, ACK; `!` a framing error, `?` a
parity error) and for UART the character. Errors and a missing ACK are red. While the table shows, Up/Down scroll it a
row (held: faster) and Left/Right a page, so F1-F3 don't own the arrows (View Strip or Back gives them back, and the waveform). Running, it follows each
new capture every 0.5 s; stop to read one capture at leisure. I2C and SPI are only host-tested; UART is checked on the loopback.

Decode > **Show as** (UART, RS-232, RS-485): the data bytes in Hex (default), ASCII or Dec, on the strip, in the table and
in `DEC:DATA:RAW?`'s text (`DEC:UART:RAD HEX|ASC|DEC`; kept over power-off). ASCII shows a printable byte as its character,
a space as `SP`, CR, LF, `HT` (tab) and `NUL` by name, and anything else in hex (in `DEC:DATA:RAW?` a comma too, as the reply
is CSV).

Choose the timebase so a record holds enough samples per bit. With Owon's FPGA design (8000 samples):

| Timebase | Record rate | Record | UART up to (4 samples/bit) | 10 frames fit from | Baud detected from |
|---|---|---|---|---|---|
| 5 ns-2 us | 250 MS/s (125 with CH2 on) | 32 us | front end: about 30 MHz on the HDS25S | 3.1 M | 490 k |
| 5 us | 125 MS/s | 64 us | front end (about 30 MHz) | 1.6 M | 245 k |
| 10 us | 62.5 MS/s | 128 us | 15.6 M | 780 k | 122 k |
| 20 us | 25 MS/s | 320 us | 6.25 M | 313 k | 49 k |
| 50 us | 12.5 MS/s | 640 us | 3.1 M | 156 k | 24 k |
| 100 us | 5 MS/s | 1.6 ms | 1.25 M | 63 k | 9.8 k |
| 200 us | 2.5 MS/s | 3.2 ms | 625 k | 31 k | 4.9 k |
| 500 us | 1 MS/s | 8 ms | 250 k | 12.5 k | 2 k |
| 1 ms | 500 kS/s | 16 ms | 125 k | 6.3 k | 980 |
| 2 ms | 250 kS/s | 32 ms | 62.5 k | 3.1 k | 490 |
| 5 ms | 100 kS/s | 80 ms | 25 k | 1.3 k | 200 |
| 10 ms | 50 kS/s | 160 ms | 12.5 k | 630 | 98 |
| 20 ms, 50 ms | 25, 10 kS/s | 0.32, 0.8 s | 6.3 k, 2.5 k | 313, 125 | 49, 20 |

With FreeHDS's own design, one channel, running (a Single takes twice the rate from 10 us/div, two channels half):

| Timebase | Record rate | Record | UART up to (4 samples/bit) | 10 frames fit from | Baud detected from |
|---|---|---|---|---|---|
| 5 ns-5 us | 250 MS/s (125 with CH2 on) | 131 us | front end: about 30 MHz on the HDS25S | 763 k | 120 k |
| 10 us | 125 MS/s | 262 us | front end (about 30 MHz) | 381 k | 60 k |
| 20 us | 62.5 MS/s | 524 us | 15.6 M | 191 k | 30 k |
| 50 us | 31 MS/s | 1.05 ms | 7.8 M | 95 k | 15 k |
| 100 us | 18 MS/s | 1.8 ms | 4.5 M | 55 k | 8.6 k |
| 200 us | 9.6 MS/s | 3.4 ms | 2.4 M | 29 k | 4.6 k |
| 500 us | 4 MS/s | 8.1 ms | 1 M | 12.3 k | 1.9 k |
| 1 ms | 2 MS/s | 16 ms | 504 k | 6.2 k | 970 |
| 2 ms | 1 MS/s | 32 ms | 254 k | 3.1 k | 490 |
| 5 ms | 408 kS/s | 80 ms | 102 k | 1.3 k | 200 |
| 10 ms | 205 kS/s | 160 ms | 51 k | 630 | 98 |
| 20 ms, 50 ms | 102, 41 kS/s | 0.32, 0.8 s | 25 k, 10 k | 313, 125 | 49, 20 |

The decode table holds 200 frames: of a busy line those from 8 divisions before the record's middle on.

The HDS25S's front end (CH1, 50-ohm source, 500 mV/div) was measured with the generator on the loopback (2026-11-30): -3 dB at about
32 MHz, flat within 0.5 dB to 10 MHz, and a 10-90 % rise of 11.5 ns (0.35 / tr = 30 MHz). Both include the generator, so
they are lower bounds; the data is in the owner's bench notes, `hds25s/results/bandwidth.md`. The other models' front ends
differ: an HDS242 owner measured a rise time of 5 ns or less (about 70 MHz; [models.md](models.md)).

At 250 MS/s the two converters differ in gain by 1.2-1.5 % on stock's calibration, which puts a copy of the signal
about 43 dB down at 125 MHz minus its frequency (it shows in the deep record and in a spectrum, not on the screen). This
unit's `5A` trims (`:DEBug:ILV`, kept with the settings) bring it to -62..-70 dB on 10 mV-1 V/div; 2 V and above are not
trimmed yet. What is left is an offset difference of a quarter to a half count (a line at 125 MHz, -53 to -57 dB).
Details and how to trim another unit: [internals.md](internals.md#interleave-correction).

So 9600 baud wants 200 us-1 ms, 115200 baud 20-100 us; I2C at 100 kHz 200 us (25 samples per clock, about 35 bytes per
record), at 400 kHz 50-200 us. "Baud detected from": below it a bit is longer than detection counts (511 samples), or
with FreeHDS's design too few bits fit the record; set the baud.


**Decode log.** Decode > Log (on the V12 builds) stores the decoded frames in the scope's flash while the acquisition runs; the
tag shows `REC n` and the frame count. Meant for a few minutes of Modbus RTU in the field, for analysis at the desk. The FPGA's
records are not continuous (about half the time at 5 ms/div), so the log marks each gap; frames cut at a record's edge carry a
flag. Fetch it as the file `DLOGnnn.BIN` on the USB drive (the list refreshes when a log starts or ends, like the meter logs) and convert it with `tools/host/declog.py csv DLOG001.BIN`, or fetch it over SCPI ([scpi.md](scpi.md#decode-log)); 576 KB hold about 10 minutes of 8-byte frames every 20 ms.
The log stops when the area is full. Settings (protocol, channel, timebase) are best fixed before it starts.

### Auto UART

Connect one probe and select UART, RS-232, RS-485 or Modbus and its Source in System > Decode (RS-485 and Modbus read that one channel as a receiver's output; Apply keeps the protocol and sets Input to Receiver). On the Protocol row F1 opens **Auto UART** for these protocols, F2 and F3 step the protocol back and forward. Open **Auto UART** and
check the channel in the header. F1 starts Quick Scan on one record. F2 starts Deep Scan,
which tries more formats and nonstandard rates. Both check normal and inverted polarity.
A running Deep Scan can check the shortlist on two more records. Stop first for a one-off
capture. In Stop, every scan uses the held waveform. The scan does not change the timebase,
trigger, generator or meter. An active Decode Log or a busy capture buffer prevents starting.

Aim for at least 16 samples per bit, preferably 32 (1.8432 or 3.6864 MSa/s at 115200 baud).
Shorten the timebase for more samples per bit. Lengthen it if too few complete frames fit.
Adjust the input range for clipping or a small swing. The low and high readings marked with
a tilde are approximate, for example on AC coupling. They do not identify an electrical standard.

- **F1 Apply** sets UART, channel, numeric baud, data bits, parity, stop and polarity together.
  The decoder keeps automatic level detection. A numeric baud outside the menu list shows as Custom.
  Step forward to Auto to return to rate-only detection.
- The results are a table of up to five candidates, best first. **F2 Next** or Up/Down selects one. The preview shows its first
  twelve full bytes as hex and ASCII, with dots for nonprinting bytes.
- **F3 Again** starts over, taking a new record in Run.
- **F4 Details** switches between the list and the measured rate, bit time, samples per bit, idle, threshold,
  stop and parity errors, and possible cut frames at the ends (Cut). Back cancels without applying,
  as F4 does before there are results.

Match measures quality on a 0–100 scale. Close match means the two highest scores are
within two points. For example, an eighth data bit may look like parity, or an idle interval
may look like a second stop bit. Compare candidates before applying. Custom baud marks a measured
rate outside the presets. The signed percentage is 100 × (measured − setting) / setting.
"Timing from the first 512 gaps only" means only the first 512 complete gaps informed timing. Frame counts
still cover the decoded record. A changed source, setup or record expires the result.

### Modbus diagnostics (HDS242S V12)

Select **System > Decode > Modbus**, configure the input and serial format, run the scope, then open
**Diagnostics**. The first visit starts a passive session. For an 8E1 device set `DEC:UART:PAR EVEN`.
With AUTO baud, check the displayed rate against the device. A fixed rate is preferable for sparse traffic.
The analyzer listens on the existing differential or receiver input. It never sends Modbus requests.

The screens are tables in the menus' style: the session's state and time on top, the keys' cards at the bottom,
errors in red, exceptions in orange. **F4** is Back wherever its card says so. A page with too much text for the
scope's frame store is drawn with a smaller font, dotted lines between columns and fewer columns.

* **Overview** shows observed frames, valid frames (including exceptions), CRC errors, the captured share of the
  time, exceptions, matched request/response pairs, UART errors and cut frames. The table lists confirmed
  addresses, observed frame count, suspected CRC errors, exceptions and average response in milliseconds.
  Up/Down selects a row, Left/Right moves a page. An address in a corrupt frame is tentative. It can add
  to a known address's error count but cannot create a device.
* **F1 Details** shows counts and timing for that address. Right shows function and exception totals.
  F1 opens the last 16 frames, F2 errors, F3 the register map and F4 the timing histogram.
  Times run from the final request bit to the first response bit. The analyzer pairs only consecutive,
  unambiguous frames in the same capture. It skips FC05/06 echoes, broadcasts and ambiguous bit reads.
  An unmatched frame is not evidence of a timeout.
* **F2 Errors** shows the last 32 events, newest first: function in decimal, data bytes in hex. F1 shows flags,
  up to eight bytes, CRC values when available and exception details. F2 opens filters. F3 freezes the
  displayed list while counters keep running. F4 clears the error list after confirmation.
* **F3 Registers** shows up to 128 registers shared among devices. F4 switches Holding/Input, F2 cycles
  unsigned, signed and hex. Reference mode adds 40001 (Holding) or 30001
  (Input) when the reference fits its usual range (else @ and the offset). F1 shows the previous value, unsigned extrema, binary
  bits and change counts. Only matched FC03/04/23 replies supply readings (Read). FC16/23 write requests
  (Write) and acknowledgements (Ack) stay separate. FC06 is ambiguous (?). A write does not prove a readback.
  Use **Options > Set baseline** before changing a setting on the equipment. **Changed** shows differences
  from that snapshot and New entries, and values that differ are green. Without a baseline the first F3 in Registers takes one.
* **F4 Options** lets you filter addresses and functions, choose map display, set a baseline, reset/start
  a session, stop, inspect capture quality or return to the scope. Adjust with Left/Right or select with F1.
  Filters affect display only. Function filtering matches history and the device list (unlisted functions
  share an Other bucket). The register map is filtered by address, type and the baseline.
* **Play** inside Diagnostics holds/resumes statistics. **Back** from Overview returns to the waveform
  with the session still active. Scope STOP or leaving scope mode suspends collection. RUN/WAIT inhibit
  auto-off. Changing protocol, input, polarity, configured baud or UART format ends collection in CONFIG.
  Use Reset to start over. Stop preserves results in RAM until reset or power-off. A session writes no
  flash by itself. Decode > Log can run independently to save the underlying captures.

Captured estimates the share of active session time covered by usable, non-overlapping records. Blank time
between reads, failed decodes and overflowing records reduce coverage. A dash means no estimate yet.
Cut frames, overflows and capture gaps describe limits of observation. Do not infer bus utilization or device
failure from these counts. DEV FULL (16 addresses) and MAP FULL retain earlier entries and count skipped
observations. The decoder's existing 200-byte capture limit applies even to a single long RTU exchange.

For a consistent USB or BLE export, hold the session first. Use a fresh output filename.

```sh
python tools/host/mbdiag.py hold
python tools/host/mbdiag.py devices --out devices.csv
python tools/host/mbdiag.py timing --out timing.csv
python tools/host/mbdiag.py errors --out errors.csv
python tools/host/mbdiag.py map --out registers.csv
python tools/host/mbdiag.py resume
```

## Meter

On entering the meter screen for the first time the firmware restarts the meter chip (U15) and then selects the last
function used, from the stored settings (DC V without them). A current function (DC/AC A or mA) is never taken up
from the stored settings at boot: DC V instead, because the current path puts a shunt across the leads. Current is
selected only by F3 (A/mA) or an explicit SCPI command. Once selected, it stays across a visit to another
screen: coming back to the meter returns to current with its red band (the leads are switched to volts while another
screen shows).

The screen shows: a status bar with the function (`DC V`, `RES`, `CONT`, `DIODE`, `CAP`, ...), `AUTO` or `MANUAL` and stock's range label (`20V`, `2kΩ`, `20nF`),
`REC` while a log runs, the meter chip's link only when it is not up (`STARTING`, `STALLED`, `NO LINK` after 2 s without a
frame; nothing while readings arrive, owner), the `B` (BLE host lately) and `U` (USB) pills and the battery; a state row with `HOLD` or `AUTO HOLD` and
`REL` with its reference, next to the reading whose meaning they change, and in AC V and AC mV at its right, with
Settings > Meter > dBm on, the reading as power into 50 Ω or 600 Ω to 0.1 dB, about the meter's AC accuracy (`13.0dBm`
for 1 V into 50 Ω, the usual reference, `2.2dBm 600Ω` into 600 Ω; not while relative, as OpenOSC); the reading (`OL` over range) in large
seven-segment digits across the width, at one height for every function (the widest reading's, right-aligned as on an
LCD; a 5-digit reading's leading 1 is a narrow half digit, as on a 19999-count meter, and the few readings too wide for
the usual shape, such as `-0.1234`, are drawn a little narrower); and a row with Min, Avg and Max in the reading's unit and decimals, then N, the readings counted (when it fits), and, at its right, that
unit with its prefix in a larger font of its own (IBM Plex Sans Medium, 30 px). The notes `SETTLING`, `FAILED` and `MISMATCH` are not shown:
build with `-DMETER_NOTES=ON` to see them in the state row; the readings they flag stay out of the statistics either way.
In any current mode the status bar turns red, the state row reads `CURRENT` and the jack to use (`A jack` for A,
`mA jack` for mA: the case marks the jacks `A` and `mA`, owner 2026-11-30), and the reading turns red. The default
view is big; Down shows the trend under smaller digits, with the unit beside them on their baseline. The reading is in seven
segments (about 110 px tall in the big view; Plex digits, OpenOSC's, reach only about 60 across the width), the unit
beside it in Plex. The trend view is a graph of 10 s, 1 min,
10 min or 1 h (Left/Right; 1 min at first; 240 columns, each the lowest and highest reading of its slice of time, drawn
as a bar, so a slow trend keeps its spikes; a very noisy one in wider bars; autoscaled, OL as orange marks along the top, gaps without a reading;
frozen by hold, restarted by a function change, relative, the current clamp, Back or a change of span). The soft keys (cards, as on the scope) show each key's
unit and group; the top bar names the function. Down shows the trend. System opens **Settings**: a Meter page (Log, Log interval, Trend span, Trend graph, Auto hold, Diode beep, dBm (OFF, 50 Ω, 600 Ω), 4-20mA loop, Voltage warning, Warn at DC, Warn at AC, Warning color, Debug line: frame and bad-frame counts, the last frame in hex, Current clamp, Limit alarm) and the System page the scope and generator share (Brightness, Colors, Dim after, Auto off, Wake on, Key beep, Restore defaults, About).

**Meter log.** Settings > Meter > **Log** On records the reading every **Log interval** (1 s, 2 s, 5 s, 10 s, 30 s, 1 min, 2 min,
5 min or 10 min; kept over power-off) until you switch it Off, leave the meter screen, or it is full (about 400,000 readings:
4.6 days at 1 s; at 1 min and slower it ends after 155 days); `REC` shows in the status bar while it runs, and auto off waits
(the screen still dims). The last 20 logs are kept, numbered from 1; they share the space of one full log, so a new log that
needs room takes it from the start of the oldest (that file then begins later, its times still counted from its own start), and
a 21st drops the oldest. On the USB drive each is `METERnnn.CSV` (the log's number): time in seconds from the start (its
header names the start's date and time, `Time (s) from 2026-12-03 21:14:05`, when the scope had a [time](#date-and-time)),
the value in volts, amps, ohms, farads or hertz (the live reading, without relative or hold; in amps by a [current clamp](#current-clamp), the function then `Clamp DC` or `Clamp AC`), the unit and the function; over
range is `9.9E+37` and no reading (while the meter switches) `9.91E+37`. The drive shows the rows it had when the computer
mounted it, and changes when a log starts or stops (on macOS: Eject and plug in again). Over SCPI: `SYST:DMM:CONT LOGSTART`
starts a new log or stops the running one, `SYST:DMM:CONT LOGINTERVAL,<0-8>` sets the interval. A power cut keeps every reading written before it.

**Voltage warning** (OpenOSC's rule, on by default): a yellow triangle with a bolt at the right of the state row while
the live reading in V or mV reaches **Warn at DC** (60 V) or **Warn at AC** (30 V RMS), either sign, or reads OL (the
voltage unknown); it goes below 95 % of the threshold before it clears, a frame without a reading keeps it, and HOLD and
relative do not hide it. The digits and unit turn red while it shows (**Warning color**: another colour, or White to
leave them as they are). AC Hz, the diode test (its OL is an open junction at the test's own few volts) and the
other functions never warn. It is a hint, not a proof that a circuit is dead.

**Auto hold** (a Trig/Δ tap; the status bar says `AUTO HOLD`, muted while it waits for a reading and lit while one is held): a reading that stays
within 3 display counts of its first value for 1 s is held (the display stays on it) and the buzzer beeps (100 ms on the FPGA's buzzer register;
a beep is a guess until checked on the scope). A later reading replaces it only if it is more than 10 counts away and steady for a second; OL
and readings within 10 counts of zero are never taken, so lifting the leads leaves the last reading on the screen. Counts are the display's, so the
bands follow the range (10 counts is 10 mV on the 2 V range, 1 ohm at 986 ohm). Min, Max, Avg and n then cover the readings held, not the live ones (Back clears them).
Play (tap) lets go of the held reading and waits for the next; Trig/Δ tapped again ends auto hold. REL applies to the held reading, a manual hold (`SYST:DMM:HOLD 1`) overrides it,
and it stays on over a change of function, so a row of parts can be measured one after another. It is not kept over power-off.

**Diode beep** (Settings > Meter, off by default; OpenOSC's diode tones): in the diode test the buzzer tells what the
leads are on without a look at the screen. A short (up to 0.100 V) sounds as long as it lasts; a silicon junction
(0.450-0.900 V) beeps once; a likely Schottky (above 0.100 V, below 0.450 V; germanium reads the same) beeps twice.
Each needs two readings in a row and sounds once per contact: lift the leads (OL) for the next one. Other readings
(an LED, a reversed junction) stay silent, and nothing sounds in hold, relative or auto hold. The bands are rough:
junctions shift with temperature and current. It is kept over power-off; `SYST:DMM:CONT DIODEBEEP,ON|OFF`.

**4-20 mA loop** (OpenOSC's current loop): F3's last step, after A DC, A AC, mA DC and mA AC (the card
reads `A/mA/Loop`). The loop is mA DC on the mA jack, so the status bar reads `4-20mA` and the big digits keep the
current; the state row adds where it sits in a transmitter's span: `50.0%` at 12 mA on the default 0..100 span, or the
value in units and the percentage (`30.0°C 50.0%` with the -40..100 °C preset). The percentage is (mA - 4) x 100 / 16,
so it runs below 0 and above 100 outside the span; tags follow it: `OPEN` under 1 mA either way (the value then
hidden), `LOW` below 4 mA, `HIGH` above 20 mA, and with NAMUR NE43 on `FAULT LO` from 1 to 3.6 mA and `FAULT HI` from
21 mA. Relative, hold and the statistics work on the current; relative hides the loop's text. Settings > Meter >
**4-20mA loop**: Preset (Custom, or one of OpenOSC's eleven spans: 0..100%, 0..60Hz, 0..2000ppm, 0..100%RH, 32..212°F,
-40..100°C, 0..5"WC, 0..100psi, 0..16bar, 0..1000A, 0..500kW; it sets the two values, the unit and the resolution), Low
value (at 4 mA, or 0 mA) and 20mA value (-100000.0 to 100000.0; low above high maps an inverse loop), Unit (Auto shows %
on 0..100), Resolution (0.1 or 1), Input span (4-20mA or 0-20mA, where 0 mA is 0 % and OPEN and NE43 don't apply),
Transfer (Linear, or Square root for a differential-pressure flow: 8 mA is 50 %), NAMUR NE43, Big digits (mA, or Scaled:
the value in the digits and the current in the state row) and Reset to 0-100%. They are kept over power-off; the loop
itself, as any current function, is not taken up at power-on. Over SCPI: `CONF:LOOP` and the `SYST:DMM:CONT LOOP...`
rows ([SCPI](scpi.md)).

<a id="battery-test"></a>**Battery test** (F4; checked on an HDS242S with an AA cell, 2026-12-24): red lead (V jack) on the battery's +, black (COM) on its -. The scope notices the battery by itself, and
the picture says the result without reading: a large battery with a coloured bar and a face (green and happy, yellow and straight, red and sad). Small under them stand a word, what the
battery is by its voltage, and the voltage.

| Voltage | Taken for | Red below | Green from |
|---|---|---|---|
| 0.2 to 1.9 V | AA / AAA | 1.1 V | 1.35 V |
| 2.5 to 4.45 V | Li-ion 18650 (any single lithium-ion or LiPo cell) | 3.45 V | 3.7 V |
| 5.5 to 8.55 V | Li-ion pack 2S | 6.9 V | 7.4 V |
| 9.9 to 12.9 V | Li-ion pack 3S | 10.35 V | 11.1 V |
| 12.9 to 17.2 V | Li-ion pack 4S | 13.8 V | 14.8 V |
| 17.2 to 26.2 V | Li-ion pack 6S | 20.7 V | 22.2 V |

Within 0.2 V of zero nothing is connected (a grey battery with the two leads; a dead cell, or a pack whose protection has switched off, looks the same). 8.55 to 9.9 V is a 9 V block or an empty 3S pack:
a question mark and no verdict, as between the kinds above (1.9 to 2.5 V, 4.45 to 5.5 V). From 26.2 V on it shows a crossed-out battery and the warning triangle, and from -0.2 V down the + at the other end
and two arrows: turn the battery around.

The bar is the voltage's place between 0.9 and 1.5 V, or 3.3 and 4.2 V for each lithium cell. A result needs half a second within 30 mV for each cell, as the reading climbs to the battery's voltage for a moment, and it changes
only 10 mV for each cell past a limit. **Kind and state are estimates from the voltage alone:** the meter puts no load on the battery, and a tired one can recover its voltage at rest.
A charged NiMH rechargeable rests at 1.2 to 1.35 V and shows yellow though it is full. A 3 V coin cell and a LiFePO4 cell show as an empty 18650. An over-discharged 4S pack (3.2 V a cell and less) shows as a full 3S, a 5S pack as an
emptier 6S, a 12 V lead battery as a 3S: check the pack's label before charging. The test is DC V with a view of its own, so any voltage the volts input takes is safe there, and the voltage
warning still shows. F1 goes to DC V's own screen, F2 and F3 to their functions; the other meter keys do nothing in it. At power-on the meter comes back in DC V. Over SCPI:
`CONF:BATT`, and `CONF:VOLT:DC` for DC V's own screen.

<a id="current-clamp"></a>**Current clamp** (or a shunt; not yet checked on a scope): a clamp that gives a voltage goes to the V and COM jacks, and Settings > Meter >
**Current clamp** > Clamp On shows what it measures in amperes. Preset sets the usual factors, 1, 10 (the default) or 100 mV/A;
Factor takes any from 0.10 to 10000.00 mV/A (66.7 mV/A, a 0.75 mV/A shunt, 1000 for 1 V/A). It works in DC and AC mV and V, and only
there: it never selects a function, least of all a current one, and the other functions stay as they are. The top bar
then reads `CLAMP DC` or `CLAMP AC` in yellow (the red bar and `CURRENT` are for the current jacks alone) with the meter's own range beside it, and the
factor stands at the right of the state row. The big digits, Min, Avg, Max, the trend, relative and the meter log are all in amperes (mA where a
digit is less than 0.1 mA); the voltage warning still judges the volts on the leads, and dBm is left out. Set relative with the clamp closed on
nothing to take its offset away. The factor is kept over power-off; Clamp On is not, so a scope just switched on shows
volts as volts. Over SCPI: `SYST:DMM:CONT CLAMP...` ([SCPI](scpi.md)), and the readings asked for there stay in volts, as the loop's stay in amperes.

<a id="limit-alarm"></a>**Limit alarm** (not yet checked on a scope): Settings > Meter > **Limit alarm** watches the value in the big digits. Alarm: Off, Above
(the High limit), Below (the Low limit) or Outside (either; the two may be in any order). Unit is what the limits are in: V, mV, A, mA, Ω,
kΩ, MΩ, nF, µF, Hz, kHz, or Loop for the 4-20 mA loop's value while Big digits is Scaled; a limit takes up to ±99999.999 of it, and
changing the unit leaves the figures as they are. Past a limit the digits turn orange, the top bar shows `ALARM HI` or `ALARM LO`, and three short beeps
sound at once and then every 3 s, whether Key beep is on or not; another sound is let finish first. It ends 5 steps of the reading's last digit back
inside the limit, so noise doesn't make it chatter. A reading equal to the limit is inside.

It judges what the digits show: the difference with relative on, amperes with a [current clamp](#current-clamp), units with the loop's Big digits Scaled.
It belongs to the quantity of its unit (volts and millivolts are one) and pauses in every other: a message says so (`Alarm paused: set in V`)
and the top bar shows `(ALARM)`, muted, where a watching alarm shows `ALARM`. It also pauses in continuity and the diode test, which have beeps of
their own, and while a reading is held. In volts and amperes `OL` is past the range and so past the limit; in ohms, farads and hertz `OL`, no reading
and a stopped meter chip never alarm, so an open lead is not "above". With a log
running too the top bar shows `MAN` for MANUAL and, where the tag still has no room, `AL`, `HI` or `LO`. The voltage warning goes first: its mark and colour stay, with the alarm's tag beside
them. The alarm works on the meter screen only. While it watches there, Auto off waits (not while it is paused; a low battery still
switches off). It is kept over power-off with its exact limits and unit. Over SCPI:
`SYST:DMM:CONT ALARM...` ([SCPI](scpi.md)).

Hold, relative and the statistics are kept in the MCU, from U15's readings. A function change ends all three; relative,
Back and a range chosen by hand (a key, `:DMM:RANGE`) restart the statistics, an autorange step keeps them (owner). OL readings are left out of them, and so are frames taken while U15 switches or within
500 ms after any change (they showed half-switched values), and the first frame after U15 changes range by itself in autorange (it can show 0 or the old digits at the new scale). The first reading comes about 1.1 s after a function key.

| Key | Does |
|---|---|
| F1 (V) | DC V; again: AC V; again: AC Hz (frequency of the AC input, with Hz, kHz or MHz, once enabled; no range keys there); again: DC mV; again: AC mV; again: DC V |
| F2 (Res/Cap) | Resistance, then continuity, then diode, then capacitance |
| F3 (A/mA) | Current: DC 10 A; again: AC 10 A (the A jack); again: DC mA; again: AC mA; again: the 4-20 mA loop (the mA jack); again: DC 10 A. The state row names the jack |
| F4 (Battery) | The [battery test](#battery-test): AA, AAA, 18650 and lithium packs; from any function |
| Measure | Range step (manual, then the next range, as Owon's key does) |
| Auto | Autorange |
| Down, Up | Show the trend, hide it (the big view) |
| Left, Right | The trend's span, shorter or longer: 10 s, 1 min, 10 min, 1 h (the graph's label shows it; a toast in the big view, `limit` at the ends; it restarts the trend) |
| Play/Pause | Hold on/off (the trend freezes too). In auto hold it lets go of the held reading |
| Trig/Δ | Auto hold on or off (owner, 2026-12-03: stock's tap was relative) |
| Trig/Δ, held 1 s | Relative on/off, to the reading shown (the tap before it is taken back): Δ is the key's meter function |
| Back | Clear min/max/average and the trend |
| System | Settings (Meter, System); Back or System closes it |
| Power, held 1 s | Off |

There is no temperature mode: the thermocouple mode read about 10 °C off, because the MCU's own sensor cannot serve as
the cold junction (removed 2026-12-01, owner).

Commands for the meter are in [scpi.md](scpi.md#meter).

## Settings kept over power-off

Kept: the screen last shown, timebase, CH1 and CH2 V/div, both with their Fine switches and vertical positions, CH2 on, trigger source, edge, coupling, level (of the
coupling in use) and sweep, Acquire's mode, averages, number of segments (not whether they are on) and record length (Hi-res, Average, segments and lengths other than 8K only with FreeHDS's FPGA design), the trigger type, its times, Level 2, Count, Noise reject and Holdoff (only with FreeHDS's FPGA design), Save on Single, the measurement strip's items and channel, Readouts, brightness, Dim after, Auto off, Wake on, the
meter's function (never a current one), the colour scheme, the trend's span, the diode beep, the dBm reference, the current clamp's factor (not whether it is on), the limit alarm with its limits, the meter log's interval (a log itself stops at power-off), Persistence and Interpolation (only with FreeHDS's FPGA design), the voltage warning's settings, the generator's shape (and Arb's Wave), frequency, amplitude, offset, load, duty and symmetry (its
output always starts off), the decode protocol with its source, input, baud (CAN: bit rate) and format (the chosen protocol's; Restore defaults resets the others' input and rate too), the horizontal position, Trig point, and which reference waveforms show
(the references themselves are kept apart, [below](#reference-waveforms)). Also kept, and not touched by
Restore defaults: the unit's trims, the interleave trims (`:DEBug:ILV`, [internals.md](internals.md#interleave-correction)),
the zero and `5A` trims of Self calibration (a set for each FPGA design). Settings are written a few seconds after the last change and before every
power-off; Settings > System > Restore defaults asks first, then writes the boot defaults at once. They are kept in the scope's data flash (the settings from before are copied there once, at the first start of this build), so
neither an update over USB or BLE nor a first install by probe resets them. Record format and write rules:
[internals.md](internals.md#settings-storage).

## Reference waveforms

Settings > Reference keeps up to four traces, R1-R4, to compare a live signal against. Pick the **Source** (CH1 or CH2) and
the **Slot**, then **Save**: the channel's trace as the screen shows it now (running or stopped) is stored and shown, and a
toast says what it was taken at (`Saved R1: CH1 500mV 200us`, a fine V/div or timebase as it is). A reference is drawn in violet, tagged `R1`-`R4` at the right.
Each of the rows **R1**-**R4** is Off, **Fixed** (where it was on the screen: changing V/div, position or timebase does not
move or rescale it) or **Follow** (at its channel's V/div and position now, so it stays on top of the same signal when you
change them; the timebase is not followed). Followed, it keeps the resolution it was taken with: enlarged, its steps show,
and what was off the screen at the save is left out. **Clear** empties the selected slot. They are kept in the scope's data flash over power-off, updates and
Restore defaults (which only hides them).

`Busy, try again` means a save to that slot came within a few tens of ms of the last one, or a host is reading a reply: press
again. Over SCPI: `:REFerence<n>:SAVE`, `:DISPlay`, `:FOLLow`, `:CLEar`, `:DATA?`, `:SETup?`, `:REFerence:STATe?` ([scpi.md](scpi.md#reference-waveforms)).

## Screenshots

Save (any screen, any state: menus and prompts too) stores the screen in the scope's data flash: a toast `Saved 3/20`
(shots kept, of at most 20; the oldest goes when full) or `Save failed`, `Busy, try again`, `No data flash`. It is the whole picture as the
screen shows it, **the grid and the traces included** (the scope reads it back from the FPGA, as `DISP:DATA? PNG` does), kept as a small PNG
(2-10 KB, 40 KB at the very worst) with the uptime and the screen's name (OSC, DMM, AG).

**Save on Single** (Trigger menu, `:SAVe:SHOT:SINGle ON`; kept over power-off): when a Single capture completes (a
trigger, or Force trigger; also one a Stop waited for), the scope saves a shot by itself 0.7 s later, once the stopped
trace, `STOP` and the measurement strip from it are on the screen, with the same toast. Set it up, arm Single and leave
the scope: the glitch is in the flash when you come back. One shot per capture: arm Single again for the next. It is
dropped if a new run starts or another screen is chosen first, and given up with `Busy: not saved` if a host keeps the
scope busy for 5 s.

The screen freezes for a fraction of a second (about 0.85 s, set by the FPGA's read-back; keys wait their turn, nothing is lost) while a shot is read back and written; the next slot is
erased afterwards in the background. `Busy, try again` means a host is reading a reply or Self calibration runs: press again. List and fetch them from a host:
`oscm.py shots`, `oscm.py shots get 3` (or `SHOT0007.PNG`), `oscm.py shots get all -o dir` (PNG files, as they are, named as on the drive: [scpi.md](scpi.md#screenshots-in-flash)); `oscm.py shot` takes one
of the live screen without a key. Settings writes wait while a save or the erase after it runs. A cut in power during a save loses that shot only.
They are not touched by Restore defaults or an update.
On the USB drive (`FREEHDS`) they are `SHOTnnnn.PNG`, as the drive was when the computer mounted it: on macOS a shot saved
later appears only after Eject and plugging the cable in again (`oscm.py shots get` always has them all). A Save on the scope
screen while it is stopped (not in roll mode) also stores the record of each channel shown, 8,000 points, as
`WAVnnnn.CSV` with the shot's number (with FreeHDS's own FPGA design, whose records are longer, evenly spaced values that cover the screen; a host reads every value with `WAV:DATA?`): time in seconds from the trigger, then volts at the probe tip for each channel, with
the V/div and position the record was taken at. The screen is free again once the picture is stored; the record follows
within a second (Save meanwhile says `Busy, try again`). Pressing Run before it is stored drops it, and so does leaving the scope screen.

## Date and time

The scope has no clock of its own while off (no 32 kHz crystal), so it is given the time: by the host tools when they connect
(`tools/host/hds25s.py` and every tool built on it, `oscupdate.py`), and by the BLE bridge, whose clock runs on
while the scope is off, a few seconds after the scope starts. The newer of the two settings wins, so a time set over USB reaches
the bridge too. It is not shown on the screens: About (System menu) and `INFO.TXT` on the drive show it. Files on the USB drive
carry it as their date (a meter log its start, a shot and its CSV their Save); files from before the scope had a time show
2026-11-30. By hand: `SYST:TZON -5,0`, `SYST:DATE 2026,12,3`, `SYST:TIME 21,14,5` ([scpi.md](scpi.md#clock)).

## Power and battery

**Dim after** (Never, 30 s, 1 min, 5 min, 10 min, 30 min; `SYST:DISP:TIM 0|30|60|300|600|1800`) counts keys only and lowers the backlight to duty 60
(`SYST:DISP:DIM?` reads 6 %); the next key only wakes it (keys sent with `:KEY` act as well), a command line neither holds
the dim back nor wakes the screen. **Auto off** (Never, 10 min, 30 min, 1 h; `SYST:POW:TIM 0|10|30|60`, minutes) counts
keys and command lines over USB or USART0 (the BLE bridge), and powers down like the power key, with the "Powering off" box and the screen lit, but waits while a host has configured USB (a
session may be logging), the generator output is on, the meter log runs or the meter's limit alarm watches; the full time counts again from then. Both default to Never and
are stored. At the end of the power key's hold the backlight goes to duty 0 (the value stock writes when its backlight
timer runs out) before the settings are written, so the screen is dark during the shutdown (OpenOSC #245); auto off and
the battery cut-out keep their box lit, as a shutdown warning. Nothing refuses a shutdown once the hold is full, so there
is no relighting. At 5 % battery or below the backlight runs at half the set level's duty (never below the dim duty), back
above 8 %.

Battery (thresholds in `src/powermgr.h`). The reading is the cell voltage within about 6 mV from 3.66 to 4.17 V,
checked with the scope's own meter wired to the cell terminals during a run-down; it runs about 0.1 V high while
charging. Stock warns at about 3.73 V and switches off at about 3.51 V on this scale (its table for this model; the
board's own cut-out is not measured). The percentage runs from 0 % at 3.61 V under load (3.80 V is 20 %), and is right only off the charger: charging can lift the reading
much further than the 90 mV taken off (47 % read 100 % minutes after plugging in, on an HDS242S). While the charger is charging (PB0 low) the icon carries a white bolt and the reading is corrected by 90 mV. The icon is
green, yellow below 40 %, red below 3.75 V (back above 3.80 V); a one-time "Battery low" toast shows on the screen in
use (again only after the reading has been above 3.85 V); below 3.61 V for 10 s (a reading back above 3.625 V cancels
the count) a "Battery low" box shows and the scope powers off cleanly, settings written first. While the charger is
charging neither the count nor the toast starts, and charging that begins ends a running count: a flat cell on
precharge reads under the cut-out for minutes (OpenOSC 83cd207; how long this charger holds it there is not measured). A run-down with the
earlier 3.66 V power-off switched off cleanly at 3.662 V at the cell, 31 minutes after 3.76 V on the meter screen
(about 3.2 mV a minute); the 3.61 V point (owner, 2026-11-30) is to be confirmed by the next run-down.

Charge from a USB-A to USB-C cable: with USB-C to USB-C the scope worked but the battery ran down (probably no CC
pull-downs on the socket; [hardware/README.md](hardware/README.md)).
