# The OpenOSC Panel

FreeHDS works with Fyfar's [OpenOSC Panel](https://github.com/Fyfar/openosc-panel) (MIT), the browser panel for
OpenOSC, through the owner's fork of it ([jlpoltrack/openosc-panel](https://github.com/jlpoltrack/openosc-panel),
branch `hds25s-model`), which accepts FreeHDS: live traces, settings, readouts, screenshots, the meter and the
generator over USB (Chrome, Edge, Firefox 151+). The fork's build is at **https://jlpoltrack.github.io/openosc-panel/**
(GitHub Pages, public; owner, 2026-12-11): only `hds25s-model` deploys there, by hand (`gh workflow run deploy.yml -R
jlpoltrack/openosc-panel --ref hds25s-model`), so syncing the fork's `main` with upstream leaves it alone.
From panel 0.48.0 that workflow deploys the repository's latest GitHub release, and the branch it was started on only
when there is none: the fork has none (checked 2026-12-14), so publish no release there, or Pages serves that instead.
FreeHDS has no panel of its own (owner, 2026-12-11: our older panel,
`panel/`, imported at upstream 0.31.0 in v0.13, was removed; it is kept by tag `v0.18.0`). The firmware follows the
panel: what a panel release asks of the instrument is ported into the firmware, as SCPI in OpenOSC's names and reply
forms. The browser flasher, which lived in `panel/`, is its own page now ([web-flasher.md](web-flasher.md)).

## How the panel takes the scope

FreeHDS keeps its own identity and never impersonates OpenOSC (owner, 2026-12-11). Upstream's panel accepts only an
OpenOSC device, so the live page at https://fyfar.github.io/openosc-panel/ refuses FreeHDS; the fork takes it:

| | FreeHDS answers | The fork |
|---|---|---|
| USB | 1209:0002 (main image and loader); product string `FreeHDS` | Web Serial's port filter, with our IDs added |
| `*IDN?` | `FreeHDS,HDS25S,<serial>,<version>` | takes any `FreeHDS,...` as an HDS25S board, a sister model's name ([models.md](models.md)) included |
| `SYST:CAP?` | `MODEL=HDS25S,FW=<version>,OPENOSC=0.23.7,CHAN=2,REC=8000,...` | `MODEL=` picks the board's limits; `OPENOSC=` is the OpenOSC command level its feature gates compare, in place of our version |

`OPENOSC=` is our own token: `OPENOSC_LEVEL` in `src/scpi.h`, the OpenOSC release whose commands FreeHDS answers.
Raising it is the owner's call: the fork then sends that level's commands. The loader answers
`FreeHDS,HDS25S,<serial>,loader V<n> slot <A|B>`.

**The board.** The fork's `HDS25S` model carries our timebases, V/div, probes, single 8000-point record and generator
limits. Under our gateware `REC=65536` and records are 16K to 64K values (8000 in Hi-res), at rates the model doesn't list; `WAV:PRE?` gives each one's (not yet
tried with the panel; `ACQ:MDEP 8000` gives it the old ones). The panel cuts its windows from `WAV:PRE?`, so they fit, but reads both
channels in one block (`WAV:FRAM?`, `WAV:VIEW?`) only from records as long as `ACQ:MDEP?` says (`frameGeo` in its `src/io/scope.ts`):
so `?` answers the length of the record a read gets, which changes with Stop, Single, channels and mode. The panel reads it again with the
settings, every 500 ms or so; until then it uses the old record's geometry. Mostly the sample interval tells it so and it reads channel
by channel, but from Run to Single at 5 us/div and faster the rate stays and the record doubles: its window lands half a running record
early and it draws half a trace until it has read the settings. The firmware can't see that: the window is a valid one of the new record,
and the panel sends no length with it. The fork's branch
`freehds-single-sweep` (2026-12-20, not merged) compares the trigger's place in the reply with the record's and reads again. The panel sends `ACQ:MDEP` only from its Memory depth menu, which for the HDS25S has the one entry 8000
(checked in the fork's source, 2026-12-19). Offering it to Fyfar is the owner's call.

## What worked (2026-12-11, panel 0.44.0, USB)

Checked with `tools/openosc_panel_check.py` (below) on the owner's unit against the live upstream page, while the main
image answered as OpenOSC (USB 0483:572A, `OpenOSC,DS1052,<serial>,0.23.7+FreeHDS.<version>`; reverted the same day):
connect, the scope view (live screen trace, record, measurements, decoder tab), the meter (readings, ranges, hold,
relative), the generator, the meter/scope switch (`SYST:MODE`; the panel reopens the port, FreeHDS keeps its session)
and the device screenshot. No command the panel sent left an error. Repeated the same day with FreeHDS's own identity
against the fork (local build and the Pages site): the same views, no command error, the screenshot in 836 ms, the
HDS25S's limits in the Arbitrary tab. Not yet tried: a Bode sweep and an arbitrary upload from the panel (an upload
over SCPI, as the panel sends it, read back equal on the scope).

Repeated on 2026-12-12 with panel 0.45.0 (merged into the fork): every view, no command error. The fork hides 0.45.0's
servo tester: it plays a 50 Hz square with a set duty, and the HDS25S's square is always 50 %.

**Panel 0.55.1** (the fork since 2026-12-22): upstream keeps what a device can do in one capability record, so FreeHDS is an adapter of its own,
`src/caps/freehds.ts`, that takes nothing from the `OPENOSC=` level: steps, limits, decoders and what is off are listed there, by our own
version where it matters (the triangle from 0.20.0). The profile comes from `SYST:PROF?`, before 0.20.0 from `SYST:MODE?`. On an HDS242S over USB with
0.22.0: every view, no command error, 22 to 35 frames a second by its own footer (one channel, no signal), 3.47 us/div and 350 mV/div kept
and stepped from, scope to meter and back in place. Not tried: with a signal, a Bode sweep, over BLE. The meter's 4-20 mA loop and `WAV:POIN:MODE MEAN` are ours too but
off in the adapter: the panel's HD mean also wants the Display menu's `REDUCTION` row, which we lack, and the loop is untried.

**Panel 0.56.0** (merged into the fork on 2026-12-24; its own checks pass, not yet tried on a scope): it offers every decoder protocol to every
device, so the adapter lists ours (`decoder.protocols`) and the fork's Decoder tab shows only those. New for FreeHDS: GND coupling, either edge
(only with our gateware, told by `SEGM` in `SYST:CAP?`), no Temperature button. Since 0.55.2 upstream's own panel also takes other firmware that
follows its draft `COMMANDS.md`; FreeHDS stays on the fork for now ([porting.md](upstream/porting.md#decided-dont-propose-again), 2026-12-24).

What the panel asks and FreeHDS doesn't answer yet (it copes: single queries, hidden or default controls). These are the
work the upstream job's panel reviews port:

- `ACQ:PROG?` (`NAN`, which the panel takes as no capture under way, so it never shows "capturing" or "waiting" with the
  seconds). Stock's gateware doesn't tell. Ours could (`ACQ_STATUS`, `ACQ_RECORDS`, `ACQ_COUNT`), but each record the panel asks
  for restarts the capture, so its seconds may start again at every try: to be judged with the panel on the scope
- the qualified trigger under stock's gateware: there `TRIG:MODE` answers `EDGE` and takes only it (since 2026-12-11:
  the Bode sweep stopped at its `TRIG:MODE EDGE` before), and `TRIG:WHEN`, `TRIG:TIME:LOW|UPP` and setting
  `TRIG:LEV:LOW|HIGH` are `-241`. Under our gateware all of them are answered, with pulse, runt, slope and ours
  (window, timeout, Nth edge, UART and I2C: `TRIG:MODE?` answers `WIND`, `TIM`, `NEDG`, `UART`, `I2C`; the last two's settings are `TRIG:UART:*` and `TRIG:I2C:*`, [scpi.md](scpi.md)).
  The fork knows none of those five (its source, 2026-12-25): it shows the type it had before and sends none of them. Our runt has no width condition: `TRIG:MODE RUNT` is taken
  whatever `TRIG:WHEN` holds, and only a `TRIG:WHEN` other than `ANY` sent while Runt is set answers `-221`
- either edge under our gateware (`TRIG:EDGE:SLOP?` answers `EITH`): the panel's word is `RFAL`, which the fork translates both ways since
  0.56.0; upstream's panel takes `EITH` as `POS` and shows rising
- `SYST:DMM:TEMP:*` and `DMM:CONF:TEMP`: there is no thermocouple function (removed 2026-12-01). The fork offers no Temperature
  since 0.56.0; before, a click gave `-113` and it went back to the function in force
- `DMM:FUNC2 FREQ`, which the panel sends by itself with every read of the meter's settings, for OpenOSC's frequency beside
  AC volts: refused (`-113`, not shown), as our `FUNC2` puts the frequency in the volts' place
- decoder settings we don't have: `DEC:UART:BITO`, `DEC:RS232:THR`, `DEC:RS485:THR`, `DEC:CAN:THR`, `DEC:SPI:BITS|WORD|PAUS|POIN`,
  `DEC:THR:CHAN<n>`, `DEC:HYST*`, and 9 data bits, Mark or Space parity and 1.5 stop bits. The fork's adapter lists them (`decoder.lacks`)
  since 2026-12-24, so they are neither shown nor sent; a decoder command added here comes off that list
- an unknown query is answered `error`; OpenOSC raises `-113` and sends nothing

**Answered since (after v0.21.1; checked with the panel fork on an HDS242S over USB, 2026-12-21: every function button, a range and Auto,
the scope's own keys followed, and no `CONF:` command sent without a click, on connect or on entering the meter).**

- *The meter's `DMM:` forms* ([scpi.md](scpi.md#meter)). From OpenOSC level 0.22.12 on the panel puts `DMM:` before `CONF:*`, `FUNC?`,
  `AUTO`, `RANG` and `READ?`, so with FreeHDS up to 0.21.1 every click on a function or range ended in `-113`, and it called whatever
  the meter measured "DC Voltage". Now both work, and it follows the scope's keys. It tells mV from V and mA from A only by
  `SYST:DMM:RANG:LIST?` (`funcFromDevice`: every range under 1), so that lists the function's own range there. A range or Auto chosen in
  A or mA is refused (`-221`), as each has one range.
- *`ACQ:INT?`, `ACQ:INT:STAT?`*: the panel looks different in nothing, as its HDS25S model shows Auto, greyed, whatever they say.
- *`DISP:CONT? POSITION<n>`* (`500`, no shift): the same picture as with `NAN`, but a shift kept from an OpenOSC meter
  connected earlier in the same page is dropped.

**Grouped reads** (after v0.21.1): `ACQ:STAT?` and `ACQ:SETT?` answer the status and the settings in two lines, where the panel sent
35 single queries each time it read both. It asks for them first on every connection (`readGrouped`, from OpenOSC level 0.22.12) and
went back to single queries at our `error`, so it needs no change. On an HDS242S over USB (2026-12-21, commit `b5219e2`, panel 0.45.0, `tools/openosc_panel_check.py` before and
after): no fall-back, no command error, 1901 lines sent in some 92 s instead of 3476, and 760 `WAV:VIEW?` replies instead of 392. The pair
takes 5 ms where the 35 queries took 74. Every `SETT` field equalled its single query in 18 scenes, and the panel's settings matched the
scope. Then with a sine on CH1: state, counters and quality equal to the single queries at 1 kHz and 1 MHz, the panel's trace, period and
Vpp (2.02 V) as on the scope's screen, 12.9 frames a second, and a V/div changed on the scope followed. Not tried over BLE.

**Values between the 1-2-5 steps** (fine timebases, 2026-12-21): since the fork's commit `58fb39e` the panel keeps the time/div and V/div
the scope reports, shows them, cuts its window by them and sends offsets by them; its arrows go to the next step. On an HDS242S over USB:
11.9 frames a second at 347 us/div and 12 to 39 at 820 ns, 3.3 us, 240 us and 1.6 ms/div, the period right on each, no timebase written
back; at 350 mV/div with 347 us/div 16 to 21 with one channel and 12 to 14 with two, the volts right, a trace moved by a division
of 0.35 V. A panel without it (upstream's, or the fork's before) shows the nearest step with the time axis
right, but falls to some 3 frames a second where that step is more than 1.2 times the value: its window, 10 divisions of the step, passes
our screen's 12, `WAV:VIEW?` answers the 300 columns, and it drops them as a changed sample interval.

**Frames a second.** Up to v0.20.0 the panel drew some 5 to 10 frames a second, and not for want of the grouped reads: it asks `WAV:VIEW?`
for its window of the record, and FreeHDS sent the 300 screen columns whatever the window. The panel took the other sample interval for a
changed record, dropped the frame and read every setting again, each time. `WAV:VIEW?` now answers the window asked
([scpi.md](scpi.md)), and the trigger's sample stays where the panel was told under our gateware too, so the panel needs no change.
With the panel's own live loop against a simulated scope (2026-12-20; the firmware's replies, stock's gateware and ours with its moving trigger, one and two channels, 100 ns,
1 us, 20 us and 1 ms/div; `WAV:VIEW?` taken as 3 ms): 9-57 lines a frame drawn and 5-9 frames a second before, 1.3-1.4 lines and some 170-220
after. Stock at 100 ns/div, where the panel had given up the view and read a record for every frame, 150 before and 220 after. On an HDS242S
(2026-12-20) `WAV:VIEW?` is answered 215 to 249 times a second over USB; the panel itself is not yet tried there: the time to read and send a view counts (up to 4 KB of two channels, 1.2 KB before), over BLE most of all.

The arbitrary generator (`SOUR:ARB:DATA`, `SRAT`, `POIN?`, `SOUR?`) is built since 2026-12-11, over USB only
([scpi.md](scpi.md#arbitrary-waveform)); over BLE the upload is refused (`-168`). The fork's HDS25S model has its
limits: `arb: {minPts: 2, maxPts: 1024, maxRate: 20e6}`.

**Bode.** The panel sweeps from the host (`src/io/bode.ts`): per point it sets the generator, then polls
`WAV:SOUR CHAN1;WAV:POIN 0;WAV:PRE?;WAV:SEQ?` until the number moves twice, and reads CH1 and CH2 with `WAV:PRE?`,
`WAV:DATA?`, `WAV:SEQ?` each, keeping the pair only when both carry the same number. That rests on OpenOSC's record
lease: a repeated `PRE?` on CH1 takes a newer record, CH2's first `PRE?` keeps CH1's. Until 2026-12-11 `WAV:SEQ?` moved
only on `WAV:SNAP` or a read, so the sweep of 2026-12-11 skipped all 41 points; FreeHDS now holds a record as OpenOSC
does ([scpi.md](scpi.md#one-record)): each poll's repeated `PRE?` waits for a record begun after the last restart and
numbers it, and the CH1/CH2 reads are of one paused acquisition. Checked on the host (`test_zoyi_scpi`'s Bode point);
the sweep on the scope is next.

**Bluetooth.** The panel's Bluetooth link is the Nordic UART service, which the bridge offers. The bridge hands a BLE
host binary replies as USB does and stays awake until a query's reply is in ([bridge-ota.md](bridge-ota.md)); not yet
tried with the panel on hardware.

## The headless check

    uv run --no-project --with playwright --with pyserial tools/openosc_panel_check.py --url http://localhost:4173/ [--out DIR]
    (once: uv run --no-project --with playwright playwright install chromium)

Runs against the fork's Pages site (`--url https://jlpoltrack.github.io/openosc-panel/`) or a local build: in
`~/Projects/Forks/openosc-panel` (branch `hds25s-model`), `npm run build`, then `npx vite preview` (port 4173). Without `--url` it opens the live upstream page, which refuses
FreeHDS. It opens the panel in headless Chromium with a stand-in for Web Serial that reports the scope's USB IDs and
passes bytes to its USB serial port, connects, visits every tab and takes the device screenshot. It writes
`traffic.log` (every line both ways), `summary.txt` (each query and its replies, `NAN` replies, commands that left an
error, resyncs, console errors) and a screenshot per view. It clicks only tabs and the screenshot button: never a meter
function, the generator output or a Bode sweep. Chrome's own serial stack and the port chooser are not exercised: try
a release once in a real browser.

## Upstream reviews

The owner's `upstream-pr` job reviews each panel release for what it asks of the instrument, ports the
SCPI-only part into the firmware and leaves the rest under "Needs your call"
([upstream/porting.md](upstream/porting.md)). Reviews before 2026-12-11 ported into
the old `panel/`.
