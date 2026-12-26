# FreeHDS: what's left

Open items only; what is built is in [user-guide.md](user-guide.md), [internals.md](internals.md),
[loader-and-updates.md](loader-and-updates.md) and [CHANGELOG.md](../CHANGELOG.md). `hds.py`, `oscm.py`,
`loopcheck.py`, `deepcheck.py`, `frontcheck.py`, `tbcheck.py`, `vdivcheck.py`, `refcheck.py`, `forcecheck.py`, `fpgarate.py` are the owner's bench scripts (`hds.py` and `oscm.py`: `tools/host/`); the SWD and analysis tools are `tools/re/`.
Items about stock and bench measurements (battery runtime, the bridge's current) are in the owner's bench notes, `hds25s/docs/todo.md`. Rewritten 2026-12-01: the work order, the
overnight-run validation and the checks done since are in git history (tag `v0.9`).

## Needs the owner at the scope

1. **Meter:** the red current band, and AC mA near 0 with open leads. Checked with the owner 2026-12-03 (screen and SCPI
   agree): DC V 2.497 V and -2.496 V swapped; 1 kOhm 997.5 Ohm on 2 k and 20 k, OL on 200 Ohm; continuity 0.07 Ohm with the
   beep, none at 1 kOhm; a Schottky diode 0.369 V, OL reversed; 470 uF read 422-430 uF (settles in about 10 s); DC mA
   2.45 mA from 2.497 V through 1 kOhm. A range change downward steps up through every range (about 4 s, as the Range key).
   `SYST:DMM:RANG:LIST?` in capacitance repeats 20 nF and 2 mF (stock's labels for chip ranges 0 and 1, and the 2 mF cap):
   find what range 0 really is, then list each range once.
2. **Battery off USB** at low charge (the owner's bench script `battlog.py` over BLE): linearity below 3.9 V and the `powermgr.h`
   thresholds. PB0 never went high at full charge (2026-11-30): identify the charger IC and watch PB0 with the load low; until
   then the bolt stays on with USB and the -90 mV correction reads about 20 mV low near full. Judge the 5x5 bolt by eye.
   **Percentage over a full run-down and run-up** (owner, 2026-12-21), a second multimeter on the cell's terminals: every few minutes the
   time, the meter's volts, and our volts and percent (the log's `battery:` line), from full until our power-off at 3.61 V, then on the
   charger to full. To settle: our volts against the meter's, discharging and charging (`BATTERY_CHARGE_OFFSET_MV`); `battery.c`'s
   curve, whose points between 0 and 100 % are unverified, set so percent falls evenly with time at a steady load; what 100 % is at
   the end of the charge, and what to show while charging (an HDS242S went from 3922 mV, 47 %, to 4218 mV, 100 %, within 4 minutes of
   plugging in, 2026-12-22, the 90 mV already taken off; its cell may be worn); the thresholds above. Keep the screen's brightness and mode fixed, and dim and auto-off off.
3. **The power key during an update:** whether holding it can cut power in hardware (the loader ignores it).
4. **Meter extras built and host-tested only:** the current jack hint's red band (the owner's second HOR press with the
   leads off: current is never selected unasked); trend spans 10 s-1 h with a moving signal, and the span kept over a power
   cycle; auto hold (tap Trig/REL, connect a source: it holds after about a second with a beep, a new voltage replaces
   it, a few mV of drift does not; are 3 counts and 1 s right for this meter's noise: `METER_AH_STABLE_*`).
5. **Screenshots:** a noise-like screen (decode with a fast signal) fits. (22 saves checked on an HDS242S 2026-12-21: the count
   stays 20, the oldest goes.)
6. **The screen in bands** (`frame.c`, 2026-12-03): checked on the scope over USB (screens, no wipe or tear, the power-off
   box, loop rate and reply times: `internals.md` "Frame path"; loader V16 written to slot B and it took the next update
   over USB). Left: an OpenOSC Panel session over BLE without lost lines (`blelog.py`); loader V20 (`-Os`: written to the spare slot at boot, then an update over USB and one over BLE through it, F1 held at
   power-on for its screen, F2 back to the previous loader if it misbehaves); the meter's and generator's frame times from the `ui:` lines
   after a power cycle (`tools/respcheck.py --screen meter|gen --log`).
7. (Save on Single: done, 2026-12-21.)
8. **Decode > View Table** (2026-12-03): host-tested; on the scope with a real UART, I2C and SPI signal: rows, times from
   the trigger against the strip's boxes when stopped, scrolling while running.
9. **High contrast** (System > Colors, 2026-12-03): the owner found it readable. Left: kept over
   power-off; Restore defaults gives Standard. Daylight and Night were dropped (owner): the plot area is the FPGA's
   black, and C2, C3 and C7 colour the traces and grid as well as our channel and frame colours.
10. **Meter log and waveform CSVs** (2026-12-03, host-tested): the FAT16 drive mounted on macOS (and Windows) with
    `METERnnn.CSV` and `WAVnnnn.CSV` opening in a spreadsheet (and the 330 MB volume mounting on Windows); a log over a
    sector edge (6 min at 1 s) and its REC mark (done 2026-12-03 over BLE); a second log beside the first;
    a Save while stopped gives the CSV with the right volts and times (against `WAV:DATA?`), and Save right after says
    Busy until it is stored; a long log (hours) with the screen dimmed and auto off set.
11. **Meter keys** (2026-12-03): F1/F2 taps checked over BLE; Down/Up showing and hiding the trend and Left/Right its
    span not yet. Left for the owner (a current function puts a shunt across the leads): holding F1 for DC A and F2 for
    AC A, F1/F2 taps between A and mA, F1/F2 held again, F3 and F4 leaving current, and a tap never selecting current.

## Open, without the owner (Gen Out on CH1, USB, SWD)

- **Decode:** I2C and SPI on hardware (a board on CH1/CH2); boxes while running
  (a frozen display refreshed about 2 Hz); on the scope, stopped under stock's gateware at 5-50 ns/div (100 with two channels): the
  boxes against the trace (placed by the trigger since 2026-12-21, [internals.md](internals.md#deep-read-and-decode-alignment)).
- **The edge at 50 ns/div on the HDS242S** is 1.2-1.3 columns early under stock's gateware only (under ours within 0.6,
  2026-12-21): `tools/viewcheck.py --edge` there with a cable, and on the HDS25S ([internals.md](internals.md#horizontal-position)).
- **Interleave trims at 2 V, 5 V and 10 V/div** are not set by hand; Self calibration's image step finds them. Not run yet: a
  second unit, and the offset difference (0.25-0.45 count) and timing skew are untouched.
- **Self calibration's image step on a model without the generator** (HDS242, 252, 272; idea, 2026-12-12): the HDS25S's
  Gen Out as the source. The zero step needs none; the image step is refused there. First a script: `ilvcheck.py`
  measures and sets `5A` on the other scope while the HDS25S gives its sine, 6 divisions peak-peak per range. Needs
  `hds25s.py` to open a scope by serial number (both share the USB IDs) and a lock per unit. An "external source" in
  Self calibration only if the script proves it. To check: the two clocks' difference and the HDS25S's DAC image at
  125 MHz - f don't disturb the result. Trims are per unit and can't be copied. Absolute gain stays the factory
  record's: nothing of ours sets it.
- **UI:** at -3.5 to -4 div the trace hides under the soft keys (the FPGA's layer shows only where the MCU draws 0; the
  ground and trigger markers are drawn over the keys since 2026-12-02).
- **BLE:** an update on battery without USB.
- **USB:** Windows (drive letter, COM port, WinUSB on interface 0). The CDC serial port works on macOS (2026-12-02: `*IDN?`,
  the screen readout and a 38,518-byte `DISP:DATA?` in 0.8 s over `/dev/cu.usbmodem*`).
- **zoyi_gui's overview strip** is flat until clicked: the scope's side is checked (`zoyiconnect.py`); next its console at
  connect, over USB.
- **Code:** the RAM candidates marked not done in `internals.md` "Static RAM" (about 31 KB of static RAM is free above the stack reservation since the bands).
- **From the review of 2026-12-22, by reading:** a WebUSB host that stops reading in the middle of a reply has no timeout (the serial port's has), so
  settings aren't saved and the meter's trend stays empty until it reads on or the cable is pulled; and a Mode key during a two-channel
  `WAV:FRAM?` still blanks its second channel (`-230`), which the trend's wait may have made needless.
- **From the review of 2026-12-23:** Normal with averaging shows WAIT on and off although it triggers (simulated at a trigger every 20 ms: about a tenth of
  the readings; older than 0.23.0): `take_average` should also take a rise of the average's count as a record.
- **The trigger level of the coupling not in use isn't stored** (HDS242S, 2026-12-23): with UART the type at power-off, Edge's AC level comes back as 0 V.
- **Room in the fast flash, after 0.22.0** (owner, 2026-12-21): 1.7 KB of the 208 KB was left, 3.5 KB since 2026-12-22, 1.3 KB in 0.25.0, 31.0 KB since 2026-12-25
  (smaller fonts, rare constants and what runs once per action: [development.md](development.md), "Flash zones"; not yet timed on the scope). Candidates for past `0x08040000` (sizes in bytes, from
  that day's build), each with `tools/flash_zones.py` before and after and the time it costs on the scope (`tools/respcheck.py`):
  - **The generator screen's drawing:** done 2026-12-22 but for its wave loops ([development.md](development.md), "Flash zones"); about 2 ms
    more a frame on an HDS242S where the emulator said 0.25, so `zoneprof.py --steps` guesses low: time the next ones on the scope. `respcheck.py`'s
    "last frame" is the scope screen's alone (`status.flush_us`): on the generator and the meter it prints an old one.
  - **The tables of rare commands:** debug 336, gen 336, gateware 288, selfcal 192, refs 128, power, shots, clock and loader 256 in all, with their
    pattern strings about twice that; then the menu rows' (`menu_scpi.c`) 1400. Tables are searched in order, so what comes before `WAV:` and `ACQ:` in
    registration costs every line: measure a reply. The rule in AGENTS.md keeps command tables hot, so it changes with this.
  - **Rarely chosen decoders:** IR 1700, CAN 1228, LIN 990, 1-Wire 636, WS2812 580, Modbus 528, MDIO 442: about 6 KB. Their loops run over every sample
    (the rule keeps them hot too): time a stopped 64K record and the 0.5 s decode while running first.
  - **Work done once in a while:** the PNG writer 660 and `scrpng_step` 564 (a screenshot takes 0.3 s anyway), the drive's `msc_poll` 1102 and
    `vfat_read_sector` 808 (the drive's speed), `shots_poll` 868 and `waves_poll` 736 split into an idle test and the rest.
  - **The menus' rows and names** (`menu_scope.c`), 6.5 KB: read by every frame with a menu open; and the meter loop's, alarm's and clamp's names, 1 KB.
  - Left alone: `scope_ui_poll`, `ui_scope_draw`, `fh_measure` and `fh_poll`, USB's interrupt, Helvetica.
- **UI refresh rate:** at most 20 frames a second since 2026-12-10 (owner: the FPGA draws the trace itself; `DRAW_MS` 50 on
  all three screens, `CHECK_MS` 10), 30 from 2026-12-02 (measured then: 28.7 frames/s with the readouts changing, the
  loop 953 passes/s against 996 at 10 Hz, U15 and USB unchanged). Left: on the scope, `tools/respcheck.py` (frame time
  with `gfx.c` at `-Os`, frames a second, mid-frame replies) and the battery current (PPK2).

## BLE bridge (`bridge/`)

- **Clock drift while off** (2026-12-04, [bridge-ota.md](bridge-ota.md) "Clock"): the 17.5 MHz RC / 256 and the learned
  rate are installed; read the drift after a night off (`tools/clockcheck.py --ble`, set the night before with `--set`),
  then after a second night (the rate is learned when a host sets the time after 2 h of sleep). Measure the deep-sleep
  current against the 136 kHz RC (PPK2). If still too far off: a 32 kHz crystal, a periodic wake to recalibrate, the host
  tools setting the time on connect.

- **Scope-off deep sleep:** after the next real power-off of the scope, `tools/c3update.py --stats` should read
  `off_sleeps`/`gpio_wakes` = 1/1 (the 1 ms scope-off check is installed and checked with five screenshots in a row,
  2026-11-30, but not through a power-off).
- **False wakes:** the scope's TX line (GPIO4) has no external pull-down; the internal one (~45 kΩ) held it through a
  long scope-off period on USB (1 GPIO wake, 0 false). If false wakes ever show, fit 100 kΩ (1 MΩ is weaker than the
  internal pull).
- Decided (owner, 2026-11-24): no pairing and no dropped-link update test; a hobby project, risk accepted
  ([bridge-ota.md](bridge-ota.md), Security).

## Fyfar's OpenOSC Panel ([panel.md](panel.md), 2026-12-11)

- **`ACQ:PROG?`** under our gateware, if the panel's "waiting" seconds then count up instead of starting again at each record it asks
  for ([panel.md](panel.md)).
- **The grouped reads with the panel** (`ACQ:STAT?`, `ACQ:SETT?`): checked over USB (2026-12-21, [panel.md](panel.md)); left: a
  session over BLE.
- **An unknown query answers `error`**; OpenOSC raises `-113` and sends nothing. Decide whether to follow it (the
  bridge's reply wait counts on one reply line per query, `error` included: `bridge-ota.md` "Slow replies").
- **Over BLE on hardware:** the panel's Bluetooth link through the bridge (binary replies, the reply wait, the RSSI poll),
  not yet tried.
- **The HDS25S model for upstream** (the owner's fork `jlpoltrack/openosc-panel`, branch `hds25s-model`): offering it to
  Fyfar is the owner's call.

## Features the owner wants (2026-12-03)

A portable scope: Bode, X-Y, math, masks and the pulse-width or runt trigger are of little use here (owner). Logging on
the USB drive is built (item 10 above).

- **The HDS242S with a 1 MB MCU** ([models.md](models.md#the-1-mb-boards)): one image for both boards since 2026-12-24, passed on one of each. Untried on the
  1 MB one: `restore-app`, a deep read under stock's FPGA image, a loader slot written by the main image. Open after that: the browser flasher's install by probe (chosen by the chip, never by the model name); the scope's own gateware install (`GWI_STOCK_CRC` knows one stock
  image); under our gateware the fast timebases, the ADC's phase (another ADC marking) and self calibration.
- **ADC timing check** (owner, 2026-12-25): the ADC's sampling phase is fixed (`FH_ADC_PHASE`), measured on one HDS242S. The first step is built, a tool that only reports a unit's
  window and margin, normal and interleaved: `tools/host/adctiming.py` ([gateware-bench.md](gateware-bench.md#a-units-adc-timing)), GOOD on the HDS242S, warm, in four runs (2026-12-25, margins 3,250 ps and more: [gateware-registers.md](gateware-registers.md#adc-timing)). Left:
  - A cold run on that HDS242S (its window came about 125 ps earlier between 9 and 30 minutes on: how far it moves with heat, whether 1,000 ps is the right limit).
  - An HDS25S, and the 1 MB HDS242S (its ADC marked MXT2144).
  - Half A noisier than half B when interleaved (that HDS242S, 2026-12-25; cause open, no investigation for now; the `references` in a run's file would tell). Standard deviation in codes: half A on its own step
    0.94 and 0.73 at code 0, 0.81 and 0.76 at 64, 0.49 at -64, 0.05 at -32, never over 2 codes; beside its step, where the level was set for half B, 1.64 and 1.22 near -6, 1.15 and 1.11 near 26,
    0.89 and 0.84 near -37, 1.3 near 57, 0.87 and 1.12 near -67, there over 5-6 codes (-9 to -4, say). Half B 0.43-0.51. With two channels CH1 0.73-0.78 at 0 and 0.70 at 64, CH2 0.69-0.76 at 64 and -64.
  - Open until units have been measured (owner): whether Self calibration does this check, and whether a unit gets a stored phase of its own instead of the fixed one.
- **CIC2 or CIC3 for High resolution** (owner, 2026-12-25): better alias rejection than the mean. CIC2 is in the gateware (FEATURES bit 14, the image with the I2C trigger) and the firmware uses it
  ([gateware-cic.md](gateware-cic.md#the-firmwares-part)); passed on an HDS242S on 2026-12-25. Open: the measurements' hysteresis in Hi-res at 100 us to 1 ms/div (`acquire.v`'s `unit`, for a later image). CIC3 stays a trial.
- **I2C trigger** (owner, 2026-12-25: "Go for I2C Trigger"): the gateware is in the design and [its image](gateware-i2c.md#the-image) packed; passed with the firmware on an HDS242S (2026-12-25, a bus played by an RP2040).
  Open: a bus with real devices.
- **A rare pulse bright instead of dim** for up to 2 s after Persistence is switched on, now and then (HDS242S, 2026-12-24: 2 of 55 tries with image 0D95FD02, 6 of 78
  with 3F13C152, 4 pictures each): cause not found. `featcheck.py`'s `dim` can fail by it on a good image.
- **An FFT on the scope: built 2026-12-20 for the HDS242S V12 (`src/fft.c`, `src/fft_app.c`; [scpi.md](scpi.md#fft)); still open: stored settings, THD readout, `WAV:SPEC?`, other models. Original plan (owner, 2026-12-05):** Fyfar's OpenOSC Panel has one
  (its `src/views/ScopeFft.tsx`); this is for use away from a computer. Plan: a full-screen MCU-drawn view (the FPGA
  draws the trace; we can only overlay), from a record read a few times a second or on Single (a read stops the
  acquisition, so not at screen rate); float real FFT (Cortex-M4F at 120 MHz: about 5 ms for 4096 points, unverified
  here), Hann window, dB scale, a peak marker; then OpenOSC's THD readout and `WAV:SPEC?`. Room measured on `5a3f932`+1
  (2026-12-05): static RAM 28,340 B free above the 2 KB stack reserve (`_edata` `0x2000893C`), so a 4096-point float
  buffer (16 KB) fits; the 8,064 B record buffer is gated in `res.c`; hot flash 18,256 B free (`_fast_end`
  `0x0803B8B0`): FFT code fits, twiddle tables go in RAM or cold flash; the image 255,884 of 358,400 B then (layout V2; 391,168 B since V3).
  Open: whether a channel whose FPGA trace is off keeps acquiring (then the spectrum could share the grid).
- **sin(x)/x interpolation** (owner, 2026-12-21): built and checked on an HDS242S ([gateware-firmware.md](gateware-firmware.md#interpolation)). Left:
  - The bumps on fast slopes with one channel, in both modes: run Self calibration under our gateware (its image step matches the ADC's halves) and look again.
  - A fast edge without the probe (5 ns, one and two channels): the ringing against the computed 4 and 12 %.
  - The trigger's own crossing is a straight line's, so joined captures of a fast signal spread a little (computed: 4 rows at 40 MHz, 9 with
    lines); a crossing found on the curve could follow. Short records wait for the pass (8,600 a second instead of 30,300 at 8000 points).
- **Fine V/div** (owner, 2026-12-21): built and checked ([gateware-firmware.md](gateware-firmware.md#fine-vdiv)), as is fine time/div. Left: the zero
  line is up to 1.8 counts off its marker at -3 div, and the crossing 0.5 to 1.8 counts below the level's, at the steps too; a fine V/div magnifies that.
  Owon's unused gain codes (`58` 5 and 7; 1 and 2 seem to be 40 mV and 2.5 V-like steps) may add analog steps, for more than 10 counts
  a division there: try them only with the owner's agreement.

From [OpenHDS](https://github.com/FromAtotheZ/OpenHDS) (MIT; it patches Owon's firmware; owner chose these, 2026-12-21):

- **Packet hunt:** capture, decode and repeat until a chosen packet turns up, then stop with it on the screen: any frame, an error
  (framing, parity, CRC, NACK), an address or ID, or given data. It sees one capture at a time, so it finds what repeats and can't promise
  to catch what happens once; the row or the guide has to say so.

From Kerry Wong's HDS272S/HDS2102S reviews (2026-12-04, owner chose these):

- **A user's own generator shape:** built (OpenOSC's `SOUR:ARB:DATA`, 2026-12-11, [scpi.md](scpi.md#arbitrary-waveform));
  levels, steps and 20 MS/s checked on the scope (`tools/gencheck.py`, 2026-12-12); left: a live panel upload over USB. The library
  of stock's shapes is built (2026-12-04).
- **No high-voltage mark on the scope screen** (owner, 2026-12-21): the meter has it, as OpenOSC. The scope can't know which probe is on: a 10X
  probe on a channel set to 1X would hide a real one.
- **Built 2026-12-04, check on the scope:** the generator's Load at 50 Ω with a 50 Ω feed-through, which the owner doesn't have
  (the figures should match the scope's reading); the meter's mark on a live source above 60 V DC or 30 V AC. The 14 library
  shapes are all recognisable at 1 kHz and 1 MHz (HDS242S, 2026-12-21).

## UI look

Done 2026-12-05 (`ui-look.md` "Decisions"): OpenOSC's cards on every screen, Adobe's Helvetica X11 bitmaps at 12 and
14 px (in place of IBM Plex Sans, tried first), the meter's unit in Plex (its digits stay seven segments). Open:

- The rest of the shapes (radius, switches, tags): plan step 5.

## Deferred (owner)

- Not to be built (owner, 2026-12-03): the meter's reading on the scope screen and a Power view (research: COM is isolated
  from the BNC ground at DC, and the meter shares no pin, relay or register with the scope; git history of this file), and
  a return to stock through the loader (stock goes back over SWD, `restore-app`).

- A CH2-alone interleave mode (2026-11-30).
- **Power saving in the FPGA's part** (2026-12-21: not worth it now). The scope draws some 2.35 W (HDS25S, meter screen, the owner's bench notes);
  the ADC 180 mW of it, 6 mW in standby (MXT2088's datasheet), but where its S1 and S2 (pins 8, 9) go is unknown, and its clock alone, which
  OPEN bit 1 stops, is some 50 mW. The generator DAC's clock runs with the output off; E6, high then, may be its sleep pin (*guess*).
- Per-channel readouts in the footer (OpenOSC's; we have the panel for one channel or both) and the rest of the meter
  extras (numbers on the bar scale; [openosc-compare.md](openosc-compare.md) item 8). The meter panel is done: System on
  the meter opens Settings with its Meter page.
