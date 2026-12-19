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
| USB | 1209:0002 (main image and loader); product string `FreeHDS HDS25S` | Web Serial's port filter, with our IDs added |
| `*IDN?` | `FreeHDS,HDS25S,<serial>,<version>` | takes any `FreeHDS,...` as an HDS25S board, a sister model's name ([models.md](models.md)) included |
| `SYST:CAP?` | `MODEL=HDS25S,FW=<version>,OPENOSC=0.23.7,CHAN=2,REC=8000,...` | `MODEL=` picks the board's limits; `OPENOSC=` is the OpenOSC command level its feature gates compare, in place of our version |

`OPENOSC=` is our own token: `OPENOSC_LEVEL` in `src/scpi.h`, the OpenOSC release whose commands FreeHDS answers.
Raising it is the owner's call: the fork then sends that level's commands. The loader answers
`FreeHDS,HDS25S,<serial>,loader V<n> slot <A|B>`.

**The board.** The fork's `HDS25S` model carries our timebases, V/div, probes, single 8000-point record and generator
limits. Offering it to Fyfar is the owner's call.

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

What the panel asks and FreeHDS doesn't answer yet (it copes: single queries, hidden or default controls). These are the
work the upstream job's panel reviews port:

- `ACQ:STAT?`, `ACQ:SETT?` (the 0.22 grouped reads; the panel falls back to single queries, about 5 frames a second)
- `ACQ:INT?`, `ACQ:INT:STAT?`, `ACQ:PROG?`
- the qualified trigger: `TRIG:WHEN?`, `TRIG:TIME:LOW?|UPP?`, `TRIG:LEV:LOW?|HIGH?` (`TRIG:MODE` answers `EDGE` and
  takes only it since 2026-12-11: the Bode sweep stopped at its `TRIG:MODE EDGE` before)
- the meter's `DMM:` forms (`DMM:FUNC?`, `DMM:AUTO?`), `SYST:DMM:TEMP:*`
- `DISP:CONT? POSITION<n>` (answered `NAN`)
- an unknown query is answered `error`; OpenOSC raises `-113` and sends nothing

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
