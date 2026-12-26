# Gateware on the scope: the bench runbook

How to run stages 1 to 7 of [gateware-plan.md](gateware-plan.md#on-the-scope) on the unit, quickly and safely. Written
2026-12-18. Stage 1 started on 2026-12-19, on an HDS242S (the log at the end); its FPGA image is the HDS25S's, byte for
byte.

**Starting a bench session:** in a clone on the bench machine, a Claude session reads AGENTS.md in full, then this page,
and runs "Before the first session", then stage 1 from 1.1, in order: one step at a time, asking before every WRITE,
stopping at every STOP, and filling in the log at the end of this page as it goes.
Stage 1 is done and stage 2 ready (2026-12-19); stages 3 to 7 wait for work listed under each one's "Needs first".

**AGENTS.md wins** over this page wherever they differ, and so do the tools: when a tool refuses, stop and ask. Never
change a tool to get past a refusal.

## Machines, people, hand-over

- **Bench machine** (Mac or Linux): everything that talks to the scope (the SWD probe, the FPGA's JTAG, USB, the
  instruments). It holds the unit's backup.
- **Build host** (Linux x86-64): TD (bitstreams), Verilator, Icarus, Yosys: `gw_build.py`, `gateware/sim/run.py`,
  `gateware/pinmap/run.py`. It never talks to the scope.
- **The owner:** every hands-on step: cables, probes, the power key, the F keys, reading the screen and the meters.
- **A Claude session on the bench machine** runs the commands below in order, stops where a step says STOP and asks
  before every WRITE step.

- **The hand-over is the pushed working branch** (from `main`; `gateware` until 0.21.1). Each machine pulls before it starts and commits what it found.
  Push when the owner says so.
- **Files not in git** move over the private network (scp), and only those in
  [development.md](development.md#gateware) "On another machine", each checked by its SHA-256 there
  (`tools/gw_bench.py files`). A bitstream of ours goes the same way, its SHA-256 in the commit that made it.
- **Never in git or a commit message:** anything under `out/`, Owon's images and what the tracing tools print about
  them, the unit's serial number or unique ID (the backup's folder is named by the ID: write `out/backup/<id>/`).
- Markers below: **OWNER** a hands-on step; **WRITE** a step that writes a flash: ask the owner, wait for yes;
  **STOP** stop, show the output and wait; **NEVER** a rule from AGENTS.md at the point it applies.

## Rules at the bench

From AGENTS.md; each comes again where it applies.

1. **Flash writes only through** `tools/re/mcuflash.py` (once, SWD), `tools/oscupdate.py` (USB) and
   `tools/gateware.py` (the FPGA's flash, USB). NEVER OpenOCD's flash commands by hand, an erase by hand, or a chip
   erase. MCU flash `0x08000000`-`0x0800C7FF` and `0x0807D000`-`0x0807FFFF` and the data flash below `0x100000` are
   never written: the tools refuse them; nothing here asks for them.
2. **The FPGA's flash:** nothing of ours before `gateware.py prove` has passed (the tool refuses). Golden is only ever
   a copy of stock's (`keep`). One SWD backup, then everything over USB.
3. **An image drives only the groups that have passed their stage and the one under test** (owner, 2026-12-19): the build
   writes no other bitstream, and `gateware.py write` refuses one. From stage 5 on one image drives every group (owner, 2026-12-19), and the
   firmware's `BENCH_GROUPS` opens them one at a time: the groups it doesn't name stand at stock's levels after configuration (the generator's at
   stock's off, 0 V, in the image after stage 7).
4. **Probe:** SWDIO, SWCLK and GND only. NEVER connect NRST (low switches the scope off) or the header's 3V3; never
   reset the MCU by SYSRESETREQ or nRESET.
5. **Through stage 5 nothing is connected** to the inputs, Gen Out or the meter jacks unless the step says so. The
   generator stays off; a step that uses it says so and the owner agrees first. **A wrong ball
   can't be noticed on the bench:** no current meter fits the USB line, the board can't be probed, there is no JTAG, and the
   owner wants no temperature tests (2026-12-19). In their place:
   - what the image can drive is proven from the bitstream before it is loaded, in the build and again in `write`
     (`tools/re/fabric/drivers.py`, `fpgaio.py`), and every other ball is an input;
   - its first run lasts seconds and ends by itself: a script waits for the scope, tests, and loads golden whatever
     happened (`gw_bench.py stage2`, `stage3`);
   - groups open one at a time, each with its own short first run. **OWNER:** odd noise, smell or a picture where none
     belongs: switch off at once, then **STOP**.

   What remains: the proof covers which balls drive and when, not whether a ball does what we take it to do.
6. NEVER stock's factory commands (`:SECurity`, `SERial`, `DOWNload:TXT`, `Selfcorrec`, `AUTocalibration`,
   `:INTernal`, `PRACTISE:*`); never select a meter current path; `:DEBug:FPGA` writes only to registers a step
   names (under our gateware it refuses the reload, lock and reset `0B`-`0E`, `50`, `53`, `57`, the front end `60`-`63` and the
   panel reset `F8`; the ADC's phase, edges and positions go through `:DEBug:ADC:*`, stage 4).
7. **One session on the scope at a time** (`hds25s.py` holds a lock): close the OpenOSC Panel and other tools.
8. **Stop at the first result that differs** from the step's "Expect". Don't retry a WRITE or improvise a recovery
   without the owner.

## Before the first session (bench machine, about 30 minutes)

1. `git clone` the repo (or fetch), `git checkout gateware`, `git pull`. A clone with changes of its own: show them
   first.
2. `uv venv && uv pip install -r tools/requirements.txt`; on Linux a udev rule giving the user USB 1209:0002
   ([web-flasher.md](web-flasher.md)); on a Mac libusb from Homebrew. Run `tools/gateware.py`, `tools/oscupdate.py`
   and `tools/host/*` with `.venv/bin/python`.
3. `cmake -S . -B build && cmake --build build --parallel`: warning-free, `build/install.bin` and `build/app.bin`.
   It needs Arm GNU Toolchain 15.3.Rel2 (`CMakeLists.txt` refuses another).
4. Copy from the build host, from the repo's top folder: `mkdir -p out/pinmap out/fabric`, then
   `scp <build-host>:<repo>/out/pinmap/pinmap.bin out/pinmap/`, the same for `pinmap.bit` (one file a
   command: `{a,b}` isn't expanded on the far side), and
   `scp <build-host>:<repo>/out/fabric/fabric-map.json out/fabric/` (the owner gives the host and path). Stock's
   image and its levels stay on the build host: the unit's own backup is the reference when its SHA-256 is. `pinmap.bin` was
   built with V6.1.0's levels as pulls and is kept (owner, 2026-12-19; [gateware-tracing.md](gateware-tracing.md#v8-against-v610));
   a rebuild would take V8's, with another SHA-256.
5. `python3 tools/gw_bench.py files`. Expect `SAME: all there` (OpenOCD, the toolchain, `.venv`, the three files with
   the right SHA-256). `openFPGALoader` missing is only an `ASK`: it is needed only for the JTAG rescue.
6. Instruments: ask the owner which are attached; a 4-channel 200 MHz scope, a 6.5-digit meter and a logic analyser
   are used below. **Ask the owner first** for any source (a supply output, a generator, the scope's own generator).

## Stage 1: backup, way back, pin mapping, baseline under stock (about 4 to 5 hours)

Plan: [gateware.md](gateware.md#when-the-hardware-arrives) steps 1 to 11, then the baseline and package 0's open
measurements ([gateware-tracing.md](gateware-tracing.md#stocks-numbers)). All on the bench machine. Goes on when the
table, the trace and the mapping agree; then the build host makes `pins.adc` (after the owner's decision on the
output balls: [gateware-plan.md](gateware-plan.md#owners-decisions)).

### 1.1 Backup over SWD (20 minutes; reads only)

- **OWNER:** case open, scope on, USB-A to USB-C cable (a C-to-C cable doesn't charge), battery above half. Probe on the
  MCU's 8-pad header as in [hardware/README.md](hardware/README.md#connecting-to-the-mcu-swd): SWDIO to the pad printed
  `JMS`, SWCLK to `CLK`, GND to the bottom pad. On an RP2040-Zero, the pins depend on its firmware (the README gives
  both): with yapicoprobe SWCLK is GP12 and SWDIO GP13, and GP14 (its reset) stays unconnected. Only one probe on USB
  (the tools pick the first CMSIS-DAP probe).
- `python3 tools/re/backup.py` (J-Link: `--interface interface/jlink.cfg`; stay at the default 500 kHz). Run it in
  the background with a 40-minute limit. Expect, after about 15 minutes, `PASS. Copy out/backup/<id> to a second
  place now.`
- `python3 tools/re/backup.py --check out/backup/<id>`. Expect `out/backup/<id>: complete and as it was read`.
- `shasum -a 256 out/backup/<id>/fpgaflash.bin` (Linux: `sha256sum`). If it is `1dc9e1ec…`
  ([hardware/README.md](hardware/README.md)), the FPGA flash is as dumped on 2026-11-29. Note it either way.
- **OWNER:** copy `out/backup/<id>/` to a second place; the session waits for the owner's word that it is done.
- **STOP** on `FAIL`. Never delete, move or overwrite a backup (the tool never replaces a file).

### 1.2 FreeHDS of this branch on the scope (WRITE, 2 minutes)

The gateware commands (`:SYSTem:GATEware:*`) exist only in this branch's main image.

- Ask the owner what runs. **On FreeHDS** (the owner's unit, since 2026-11-30): probe not needed;
  `.venv/bin/python tools/oscupdate.py --status`, then **WRITE** `.venv/bin/python tools/oscupdate.py build/app.bin`.
  Expect `100 %, ... bytes` and `running: FreeHDS,HDS25S,...`.
- **On stock only:** **WRITE** `python3 tools/re/mcuflash.py write-app build/install.bin` (global flags such as
  `--interface` go before `write-app`). Expect it to check, erase, program and verify `0x0800C800`-`0x0807CFFF` in
  about a minute; FreeHDS's screen after.
- **OWNER:** the probe comes off for good.

### 1.3 Is the unit's FPGA image the one the work assumes? (5 to 10 minutes, offline)

- `python3 tools/gw_bench.py image out/backup/<id>/fpgaflash.bin --numbers`. It reads the image with `fpgaio.py` and
  `trace.py` and compares with the traced table (`gateware/constraints/balls.csv`) and with stock's V8 image, the
  reference (owner, 2026-12-19).
- A V8 unit: `SAME` on three lines, the second `this is stock's V8 image byte for byte, the reference itself ...` (the
  backup's SHA-256 is `1dc9e1ec…`). Nothing else is needed.
- Another image: it needs `out/pinmap/fpga-V8.bin` from the build host (or the other scope's backup), and with
  `--numbers` runs `stocknums.py`, `stockfront.py`, `stockgen.py` and `stocklevels.py` on both. **STOP** on any `STOP` (a
  ball, direction or bus line differs, or a ball's level after configuration does: the bus image takes V8's levels as its
  pulls): load nothing of ours; the build host decides first. **ASK** lines: show the owner and wait.
- Records in `out/bench/` (not for git). Its verdicts, not the output, go into the log below.

### 1.4 Status and golden copy (WRITE, 5 minutes)

- `.venv/bin/python tools/gateware.py status`. Expect `flash C84015, gateware running: stock`, `primary slot: stock
  image, as in the backup`, `golden slot: not the stock image`, `writing stock back: not proven yet (prove)`.
- **WRITE** `.venv/bin/python tools/gateware.py keep`. Expect `the golden slot holds stock's image`; then `status`:
  both slots `stock image, as in the backup`.
- NEVER anything into the golden slot but this copy. **STOP** if `keep` refuses (the backup has something else there).

### 1.5 JTAG ready for a rescue (15 minutes, reads only; skipped while there is no JTAG)

No JTAG on the bench for now (owner, 2026-12-18): skip this step. The way back is the MCU rewriting the FPGA's flash
(`prove`, 1.7), which needs no working FPGA. Run it when a JTAG probe is on hand.


- **OWNER:** J-Link on CO6 beside the FPGA: TMS 7, TCK 9, TDI 5, TDO 13, GND 4, 3V open
  ([hardware/README.md](hardware/README.md)).
- `openocd -f interface/jlink.cfg -c "transport select jtag" -c "adapter speed 1000" -c init -c scan_chain -c shutdown`.
  Expect one TAP with IDCODE `0x00014c35`.
- `openFPGALoader --list-cables`, then `openFPGALoader --cable jlink --detect`. Expect the IDCODE; the EG4X20 is not
  in its part table yet, so loading `out/pinmap/pinmap.bit` into RAM is untried (gateware.md, "If the screen stays
  dark"). The rescue is ready only if the owner accepts that.
- NEVER EXTEST, INTEST, CLAMP, HIGHZ, PROG_EFUSE or SPI_PROGRAM; nothing but IDCODE and SAMPLE.

### 1.6 Does the FPGA fall back on golden? (WRITE, 10 minutes)

- **WRITE** `.venv/bin/python tools/gateware.py test-golden`. Expect `the primary slot is empty. Switch the scope off
  and on, then run status ...`.
- **OWNER:** power off, power on. A dark screen is possible: USB answers after about 6 s.
- `.venv/bin/python tools/gateware.py status`. `gateware running: stock`: the fallback works. `none`: it doesn't.
- **WRITE** `.venv/bin/python tools/gateware.py restore`. Expect `stock's image is back in the primary slot`.
  **OWNER:** off and on; FreeHDS's screen with a trace. `status`: primary `stock image, as in the backup`.
- After the restore, `none` is recorded and the work goes on (owner, 2026-12-18): the MCU can always rewrite the
  FPGA's flash, and 1.7 proves it before anything of ours is written. **STOP** if `restore` fails: leave the scope on,
  retry once, then ask (no JTAG rescue on the bench for now).

### 1.7 Prove the way back (WRITE, 5 minutes)

- **WRITE** `.venv/bin/python tools/gateware.py prove`. Expect `stock's image written back and read back whole`.
- **OWNER:** off and on: the scope works as before. `status`: `writing stock back: proven`.

### 1.8 Baseline under stock (about 1.5 hours)

Stock's gateware runs and FreeHDS drives it. These are the figures stages 3 to 7 are judged against.

1. **Warmth under stock.** **OWNER:** 30 s after power-on, and again after 10 minutes, a fingertip (or an IR
   thermometer) on the FPGA, the ADC and the MCU: a reference no later stage uses since the owner ended
   the temperature tests (2026-12-19). Supply current is not
   measured (no meter fits the USB line; deferred, owner 2026-12-18).
2. **Is an attenuator coil held?** **OWNER:** the bench scope's probe on the relay's coil drive (case open, from
   stage 1's board photos), CH1 at 0.2, 0.5, 0.2, 0.5 V/div (the keys, or
   `.venv/bin/python tools/host/hds.py set --ch 1 --scale 0.5`): a pulse, or a level held? Also read the relay's
   part number for its datasheet (latching or not). Record both.
3. **Open inputs, every range,** nothing connected: `.venv/bin/python tools/selfcal_check.py zero-means --label stock`
   (to `out/selfcal/zero-stock.json`), then
   `.venv/bin/python tools/gw_bench.py sweep out/bench/stock-open.json --note "inputs open"`.
4. **A known signal.** **OWNER:** the probe compensation output (3.36 Vpp, 1 kHz) to CH1 and CH2.
   `.venv/bin/python tools/gw_bench.py sweep out/bench/stock-comp.json --note "probe comp, 1x"`.
5. **The generator.** **OWNER**, after agreeing to use the generator: Gen Out to CH1, no terminator, nothing on CH2.
   `.venv/bin/python tools/gencheck.py`: expect `all checks passed`. Then
   `.venv/bin/python tools/gw_bench.py sweep out/bench/stock-gen.json --gen --note "loopback"`.
6. **On-scope checks,** loopback as in 5, each with `.venv/bin/python`: `tools/viewcheck.py`, `tools/stopcheck.py`,
   `tools/singlesave_check.py`, `tools/openosc_scpi_check.py`, `tools/respcheck.py`. Record pass or fail of each.
   **OWNER:** Gen Out unplugged afterwards.
7. **Cold start into the loader.** **OWNER:** off; hold F1 and switch on. Is the loader's screen there (the loader
   writes no `F8`)? `.venv/bin/python tools/oscupdate.py --status` gives `loader V<n> slot X`; F1 starts the image.
8. **Screenshots:** `.venv/bin/python tools/host/oscm.py shot -o out/bench/stock-scope.png` on the scope screen, and
   the same for the meter and generator screens.

The sweep runs about 2 minutes: ten ranges, DC, AC and GND, both channels, five measurements each; it puts every
setting back and refuses to start with the generator on. `--dry-run` prints what it would send; `--probe 10` for 10:1
probes. The same command and connection under our gateware later make the comparison fair.

### 1.9 Package 0's open measurements (1 to 1.5 hours, OWNER probing)

From [gateware-tracing.md](gateware-tracing.md#stocks-numbers) "Left for stage 1" and the open questions below. The
balls are under the BGA: probe at their far ends (the panel's connector, the ADC's and DAC's pins, the 22 ohm arrays),
found by the owner. Stock runs; nothing is written but where a row says so. Record each value with where it was probed.
Skipped on 2026-12-19 (the owner can't probe the board): the traced values, V8's since that day, stand unconfirmed.

| Measure | Instrument, where | Expected (traced) |
|---|---|---|
| Pixel clock N16; frame rate (VSYNC, N14) | scope or logic analyser, panel connector | 6.494 MHz; 65.6 Hz (375 x 264 clocks) |
| Pixel clocks from HSYNC (P16) rising to data enable (R14) | logic analyser, panel connector | 49; HSYNC high for 4 clocks, VSYNC for 4 lines |
| The oscillator X1 | frequency counter, at its output | 10.000 MHz |
| J12 (panel reset), cold start with and without F1 | logic analyser, panel connector | low 0.154 ms, then high |
| Setup port at boot: select J13, clock J14, data K12 | logic analyser, panel connector | all three high until the firmware's first word; no word by itself |
| T13 | scope, its far end (meter section) | meter screen: 54.0 kHz, 9.63 us high, 8.89 us low; low once `AA` bit 0 is 0 (five minutes after leaving the meter) |
| J4, G3 with one channel on | meter, the ADC's routing lines | CH1 alone: G3 high, J4 low; CH2 alone: J4 high, G3 low; both: low |
| NE high between accesses | scope, the MCU's PD7, screen redrawing | 16.7 ns |
| A `D0` step; the DAC clock; Gen Out while shut; E6 | "Open questions" below | see there |
| MXT2088's S1, S2, DFS; an MCU line to PROGRAMN | **scope off, unplugged:** continuity | strapped, or FPGA-driven |

J12 goes low again at the firmware's `F8`: note whether the picture survives it. The setup port: note the gap
from J12 rising to the first word.

### 1.10 Pin mapping (WRITE, 20 minutes)

- Cleared for a V8 unit (owner, 2026-12-19), as built on 2026-12-18: it drives only the bus's data balls, with NE and NOE
  low, as V8 does. Five of its weak pulls (J14, K12, L13, N14, P16) aren't V8's levels: inputs of the dark panel, which
  nothing else drives.
- `shasum -a 256 out/pinmap/pinmap.bin`: `9ad32426…` ([development.md](development.md#gateware)); else **STOP**.
- **WRITE** `.venv/bin/python tools/gateware.py write out/pinmap/pinmap.bin`. Expect `written and checked. Switch the
  scope off and on to load it`. Its ball check must pass on its own: never bypass it.
- **OWNER:** off and on. Expect a dark screen. The way out, with the owner: on again and `gateware.py restore` at once (the mapping gateware gives way to golden by itself within 84 s).
- Within 45 s of power-on: `.venv/bin/python tools/gateware.py map out/pinmap/result-1.bin`; at once twice more, into
  `result-2.bin` and `result-3.bin` (each run restarts the mapping gateware's timer). Expect `done after ... rounds`,
  `0 address and 0 data errors`, the 27 lines each on a ball with no note, `FPGA clock` with an oscillator of 203 to
  377 MHz, T7 among the other balls at about 10 MHz, `writes at full speed: arrived` and the bus's low times (NE, NOE,
  NWE: record them); exit 0. Each run also writes its `.csv`.
- `python3 tools/gw_bench.py map out/pinmap/result-1.csv out/pinmap/result-2.csv out/pinmap/result-3.csv`. Expect
  `SAME` three times. **STOP** if a line sits elsewhere than the trace says or the runs disagree.

### 1.11 Back to stock (WRITE, 5 minutes)

- **WRITE** `.venv/bin/python tools/gateware.py restore`.
- `status` says `none` (the mapping gateware still runs): `.venv/bin/python tools/gateware.py reload`. It says
  `stock` (it gave way to golden by itself): **OWNER** off and on.
- `status`: `stock`, primary `stock image, as in the backup`, `proven`. The screen as before.

### 1.12 Record and hand over (15 minutes)

- Fill in the stage 1 rows of the log below: verdicts and measured values, no `out/` file, no unit ID.
- Update [gateware-tracing.md](gateware-tracing.md) "Stock's numbers" with the measured values, and the "not yet run on
  a scope" lines in [gateware.md](gateware.md) and [gateware-pinmap.md](gateware-pinmap.md) with what was seen.
- Commit (Markdown only: `tools/release_check.sh` is not needed); push when the owner says.
- Next, on the build host: the owner's decision on the output balls, then `pins.adc`.

## Stage 2: bus and clock balls only (about 1 hour, our image running under 2 minutes of it)

The image is `fh_bus_top` (`gateware/rtl/fh_bus_top.v`): the MCU bus, the 10 MHz clock and its PLL, the ADC's 16 data
balls as inputs, and only the system registers (`00`-`0D`, `49`) and the ADC port's `51`/`52`. It drives nothing but
the bus's data. **Every other ball stock uses is an input with the weak pull of the level stock's gateware gives it**
(owner, 2026-12-18: relay drivers, buzzer, backlight, the DAC's data and the generator's and meter's lines must see no
level stock never gives them), so the screen stays dark. Balls stock doesn't use keep TD's pull-up, as under stock,
and so do the four inputs stock reads that `balls.csv` doesn't name (stock pulls them up). The
MXT2088 has no test pattern of its own (its notes in [vendor-docs.md](vendor-docs.md) name none), so `52` reads the
balls as they are, or with `51` bit 1 the port's own count: the image runs no ADC clock, so raw values are whatever the
ADC holds. Simulated by `gateware/sim/run.py bustop`.

**The pulls** come from `tools/re/fabric/stocklevels.py`, which runs stock's traced logic from its configuration (no
MCU write, the bus idle) and gives each ball the level it holds: from V8, 59 outputs low and 6 high (C4, J12, J13, J14, K12, R14); an output that
toggles takes the level it holds at least 3/4 of the time, a clock low. Stock's
inputs keep stock's pull-up. Nothing is left to guess, as it was in V6.1.0 (pad registers): the start values of the attenuators', bandwidth limits',
`E6`'s and `T14`'s registers read 0, and `J4`/`G3` (the ADC's input routing) are low by their logic. `E6` is high
under stock once its firmware has shut the generator ([E6](#e6-stages-1-and-7)); stage 7 settles it.

**Needs first:** `pins.adc`, made on 2026-12-19 (the build takes this top's ports' lines from it and checks them the same way: `fh_top`
has a port on every ball of `balls.csv`, so all of this top's are there), and on the build host
`out/fabric/stock-levels.csv`.

1. **Build host:** `out/fabric/stock-levels.csv` is there from the mapping gateware's build ("Before the first
   session"); if not, `python3 tools/re/fabric/stocklevels.py out/pinmap/fpga-V8.bin out/fabric/fabric-map.json`
   (4 minutes; Owon's levels: never in git). Expect `113 balls, 48 inputs`.
   The builds take only V8's levels: if stage 1.3 found the unit's differ, stage 2 waits for the owner and a build-host change.
2. **Build host:** `python3 tools/gw_build.py --top fh_bus_top` (refuses without the levels file, `--levels` for
   another). Expect `pulls from stock-levels.csv (...): 59 PULLDOWN, 50 PULLUP`, its pad checks (only `bus_d` in/out,
   every pad's pull in TD's report as the pin file asks), timing met, and `the bitstream read back: no balls differ
   from the pin file's pulls and directions` (fpgaio.py on the image: each ball's pull, unused ones pulled up, only
   the 16 data balls in/out), and `what the bitstream can drive (tools/re/fabric/drivers.py): only the 16 data balls, each
   only while NE and NOE are low`; the image in `build/gateware/fh_bus_top/`. Commit its SHA-256; scp the image.
3. **Bench, WRITE:** check the SHA-256, `.venv/bin/python tools/gateware.py write <image>`. It proves again that the image
   drives only the data balls, each only while NE and NOE are low (it needs `out/fabric/fabric-map.json`). Expect `written and
   checked`. Nothing runs it yet: the primary loads at the next power-on.

**The run: one command, our image up for about 15 s,** with nothing connected to the scope.

4. **OWNER:** scope off. Start `.venv/bin/python tools/gw_bench.py stage2`; at `switch it on now` **OWNER:** on. The screen
   stays dark until golden is back. By itself it:
   - reads `00`, `04`, `05`, `49`, `08`: `4648`, `4453`, `8001` (the bus-only image: the firmware writes nothing to it), `1`,
     and bit 0 set (PLL locked);
   - runs the firmware's bus test, `:DEBug:FPGA:BUS?`, ten million accesses in about 3 s: SCRATCH (`09`) written with a
     pattern's complement then the pattern, an ID register and SCRATCH read back, walking ones and zeros then pseudo-random
     patterns. A failure prints the first access, register, expected and read value and the bits that differ;
   - reads the ADC port: `51` bit 1 on, `52` must move, off again, three raw reads shown;
   - loads golden again, also after a failure, and checks that stock runs.
5. Expect four `SAME`: `stage 2's image answers, its PLL locked`, `no access in 10,000,000 failed`, `the ADC port's count
   moves through ADC_LIVE`, `stock's gateware runs again`; exit 0, and the scope's screen back.
   **Still waiting 30 s after switching on, or `SWITCH THE SCOPE OFF`: OWNER** off, then on, and **WRITE** `restore` at once:
   the MCU writes that flash itself, whatever the FPGA runs. **STOP** on any `STOP`; run nothing twice without
   the owner.
6. A second time the same way, from a cold start: both runs must agree.
7. Back to stock for good: **WRITE** `.venv/bin/python tools/gateware.py restore`, then **OWNER** off and on; `status`:
   `stock`, both slots stock's image.

Goes on when the read-back equals the table, no access in ten million fails and the port's count moves.

## Stage 3: the full design, only the panel open (about 1 hour)

The image is `fh_bench_top` (`gateware/rtl/fh_bench_top.v`): the whole design of `fh_top`, but it drives only the groups that
have passed and the one under test, here the bus and the panel (`lcd_*` and the backlight, 25 balls). The converters, the
front end with its relays, the generator, the buzzer, the probe compensation and the meter's lines are inputs with the weak pull of
stock's level, as in stage 2, so nothing of theirs works: no trace, no beep, no meter. Each later group, the last ones together for stages 5 to 7, opens in
three places that `tests/test_gw_pins.py` holds together: the top's port, `gw_build.py` `TOPS` and
`tools/re/fabric/drivers.py` `OPENED`, which `gateware.py write` obeys.

1. **Build host**, all on the commit to be loaded (nothing uncommitted under `gateware/`):
   - `python3 gateware/sim/run.py benchtop start panel`: the shut balls float, a picture passes; `start` compares every
     register's and output's start with stock's.
   - `python3 tests/test_gw_pins.py`: `OK`, no skip.
   - `python3 tools/gw_build.py --top fh_bench_top` (exit 0). Expect timing met, `109 pads against stock's ...: none differ`,
     `what the bitstream can drive ...: the 16 data balls only while NE and NOE are low, and the open groups' outputs`,
     `the bitstream read back: no balls differ`. Commit its SHA-256 and build ID; scp the image.
2. **Bench, WRITE:** first the main image that opens no other group: `cmake -S . -B build-g0 -DBENCH_GROUPS=0 && cmake
   --build build-g0 --parallel`, then `.venv/bin/python tools/oscupdate.py build-g0/app.bin`; `*IDN?` ends `+bench-g0` (never
   released). Under stock's gateware it works as usual. Build the rescue image too, `-B build-locked -DBENCH_LOCKED=ON`:
   if the main image ever dies under ours (fault screen, or dark and no USB), the primary slot loads ours again at every
   start, so `restore` has no main image to talk to. **Rescue:** **OWNER** off, F1 held, on (the loader; its screen may be
   dark); **WRITE** `.venv/bin/python tools/oscupdate.py build-locked/app.bin`, which starts with our gateware locked, then **WRITE**
   `gateware.py restore`.
3. `oscm.py shot` of each screen under stock, for step 6. Then nothing connected but USB (**OWNER**).
4. **WRITE** `gateware.py write out/gateware/fh_bench_top.bin`; **OWNER:** off. Start `gw_bench.py stage3`, **OWNER:** on when it
   says so. It checks the IDs (VERSION 0001), runs ten million bus accesses, leaves the picture up for 20 s and loads golden
   again whatever happened: three `SAME`, exit 0, and the owner's word that the picture stood still in the right colours.
   `SWITCH THE SCOPE OFF`, or no USB 30 s after power-on: **OWNER** off, on, **WRITE** `restore` (no USB again: the rescue
   of step 2), STOP. **From here to step 9 never open the meter screen:** its lines aren't driven.
5. **OWNER:** off and on: ours runs and stays. Expect Owon's start, our loader and FreeHDS on
   the screen, `gateware.py status`: `freehds`, and BUILD the image's. Dark, rolling or torn for 10 s: **OWNER** off and
   on once; still so: `gateware.py reload golden`, or if USB doesn't answer off, on, **WRITE** `restore`. STOP, and note what
   was seen.
6. **OWNER:** each screen stands still, right colours, no shimmer, at full and at low brightness; the Mac takes the same `oscm.py
   shot`s: equal to step 3's but for the waveform area and live numbers.
7. 10 minutes on, a menu opened now and then: no flicker, no lost picture; `:DEBug:FPGA?` IDs and STATUS unchanged.
8. Five `gateware.py reload`s of ours from itself, timed from the command to the picture, and five times off and on: the
   picture each time. Last `gateware.py reload golden`; stock's gateware can't load ours again, only a power-on does.
9. **WRITE** `restore`, **OWNER** off and on, `status` stock.
10. **Second image, when 1-9 passed** (about 10 minutes, `+bench-g0` stays): the buzzer, the probe compensation and the meter's lines
   driven too. Nothing but USB connected, the meter jacks empty.
   - Under stock first, the Mac alone: `SYST:MODE DMM` (`CONF:` is refused elsewhere), the meter in DC V, then ohms, by `CONF:` (never a current function): a reading and a shot each.
   - **WRITE** `gateware.py write out/gateware/fh_bench_top-2.bin`, **OWNER** off; `gw_bench.py stage3`, **OWNER** on: as in step 4, three `SAME`.
   - Key beep on (`:SYSTem:BEEPer?`, given back after). **OWNER** off and on, a key pressed: one short beep, then silence. A tone that stays: off, STOP.
   - The Mac: the meter in DC V, then ohms: readings as under stock (near 0 V, open), no `FAILED`, back to the scope screen.
     The probe compensation's 1 kHz is seen only once stage 6 captures.
   - **WRITE** `restore`, **OWNER** off and on, `status` stock.

## Stage 4: the ADC (1 to 2 hours, most of it without hands)

Two images of `fh_bench_top`, after stage 3's second: the first drives the ADC's clocks too, the second also the front end's gain,
coupling, bandwidth and position lines (the sweep moves FE_POS). The relays (K3, C3), the ADC's routing (J4, G3)
and the generator stay undriven. One firmware for both, which opens the ADC's group and the front end's lines: `cmake -S . -B build-g6
-DBENCH_GROUPS=0x06 && cmake --build build-g6 --parallel`, **WRITE** `.venv/bin/python tools/oscupdate.py
build-g6/app.bin`; `*IDN?` ends `+bench-g6`.

0. **First run of each image**, only USB connected.
   - Under stock first, the Mac alone, as the relays stay where stock leaves them and the stored settings decide where the trace sits:
     both channels on, 100 mV/div, DC, probe 1x, `ACQ:TYPE NORM`, then `SYST:MODE SCOP` and a read-back. Positions aren't stored: each
     start puts CH1 at 0 and CH2 2 divisions down (-0.2 V here), which is wanted below.
   - **WRITE** the image, **OWNER** off; `gw_bench.py stage4`, **OWNER** on. It checks the IDs, writes and reads SCRATCH 50 times (the fast bus
     test refuses to run with a hardware group open), reads 200 codes from each half of the ADC, and loads golden again.
   - `SAME`: changing codes from both halves. **First image:** an `ASK`, a half still at 127 or -128, passes too: its position line
     rests at one end. A half still at any other code is a STOP: -1 or 0 is what the balls read with no ADC driving them.
   - **Second image:** both halves must change; an `ASK` is a STOP here. With the inputs open, half A's mean should lie near 0 and half B's about
     50 codes from it (2 divisions): the same mean in both, or the two swapped, goes into the report.
   - Stop after the first image and report: the build host opens the second image's lines in `gateware.py write` only then.
     After the second image's run, **OWNER** off and on for the steps below.

**What confirms the ADC without a probe**

| Question | What answers it | If it is wrong |
|---|---|---|
| J4, G3: is low right? | Stock itself: its traced image holds both low while both channels are on, and both work then. We don't drive them; a weak pull-down holds the same level | A half stands still in the second image, wherever its position line goes: STOP, back to golden. Nothing is driven against them |
| Is the pull-down strong enough? | Both halves follow FE_POS (step 2) | The same, or codes that come and go: STOP |
| Does the clock reach the ADC? | Codes change from read to read (step 0), and step 2's means follow FE_POS | A half stands still. With the first image that alone proves nothing, as its input may be clipped; with the second it does |
| Is it the right clock, at the right moment? | 1 kHz of the probe compensation reads as 1 kHz; step 1 finds a wide clean window | Wrong frequency; no clean window, or strays beside the square's levels |
| Do A and B go to CH1 and CH2? | Step 2 moves one channel's position at a time | The other channel moves |

A dead ADC, a dead clock line and a ball that isn't what the trace says look the same here: a still half. The run says which half,
not why.

**Every range here is 200 mV/div or less:** from 500 mV/div up the attenuator relay would have to switch.

No external generator (owner, 2026-12-18), and ours stays shut: the sources are the scope's own position DAC and its probe compensation output. The ADC's phase (`53`), its clock
edges (`50` bits 2, 3) and the positions (`62`/`63`) are set only by `:DEBug:ADC:*` ([scpi.md](scpi.md#debug-commands)):
each gives the scope's own value back at `:DEBug:ADC:END`, when the scope writes that register itself, or after 60 s
without a bench command, and logs it. `gw_bench.py adc` sets the vertical scaling (`64`-`67`) to identity for the run so
records hold the ADC's codes, keeps every setting it changes, and puts all back at the end, also after an error.

1. **Timing** (10 million samples take about 4.5 minutes, so a channel 14): **OWNER** trims the 10X probe first, `ACQ:TYPE HRES` on for a
   quiet trace (an untrimmed one gave strays at every phase, 2026-12-19), then the probe, its switch at **10X**, from the compensation output (1 kHz square) to CH1 and another (or the
   same, moved; then `--ch 1` and `--ch 2`, a run each) to CH2. `.venv/bin/python tools/gw_bench.py adc phase out/bench/adc-phase.json
   --vdiv 0.1` (500 us/div; about 0.33 V at the input, so the relay isn't needed). It
   steps ADC_PHASE 0 to 63 with both edges rising, then falling, a record a channel at each (`--records`), and counts
   samples that are on neither of the square's levels and not on one of its edges (`--guard` samples either side): a
   late or early bit. First it puts the square's low level between codes -1 and 0, where every bit changes at once; elsewhere a
   wrong moment would hardly show. It prints a line of `.` (clean) and `x` a channel and edge, picks the edges and the widest clean
   window common to the channels, then counts 10 million samples a channel (`--long`) at the window's middle and
   halfway to both ends (its very ends can pass two records and fail the long count). `--phase <p> --edge <A> <B>` runs only that count
   at one phase. Expect `SAME`; a window under 16 phases (`--min-window`) is an
   ASK, as is 64 of 64 (the sweep then saw nothing and picks nothing), a sample off the levels in the long count a STOP.
   Stray samples at every phase and edge alike are the probe's tail, not the clock: **OWNER** trims the 10X probe, or a larger `--guard` (60 by default).
2. **Codes and bit order, inputs open** (**OWNER:** the probes off), at the phase and edges step 1 chose:
   `.venv/bin/python tools/gw_bench.py adc codes out/bench/adc-codes.json --phase <middle> --edge <A> <B>`. Without them it runs at phase 0,
   where a sample taken at the wrong moment looks like a bad bit. At 100 mV/div (`--vdiv`) it finds how far
   a step of FE_POS moves the mean, then steps only as far as carries the ADC just past its end codes, not FE_POS's
   whole 0-30000 (provisional, 2026-12-18: chosen for the owner, to confirm), so the mean moves about a count a step
   (`--per-step`), one record a step (`--settle` s after each), CH1 then CH2 (`--ch`). The input's noise of a count or
   two fills the codes between steps. Expect `SAME: CHn: codes, order and steps as they should be`: every code between
   the lowest and highest mean seen, means in order, no jump over four steps' worth, no sample far from its record's
   middle. A STOP names missing codes, means falling back or jumps (marked `near 2^n` when a bit is the likely cause).
3. **One channel alone:** CH2 off, 1 us/div, the probe compensation (10X) on CH1, trigger on CH1 at 0.15 V. Right of the edge, every other sample high and the rest flat means
   that J4 and G3 normally send the lone channel to both halves (below). It is a finding, not a STOP.
4. `:DEBug:LOG?` shows each hold and its give-back (`bench: ... held`, `... given back (end)`).

Goes on when the bit order is right and there's no jump in 10 million samples over a wide part of the sweep.
Report the phase and edges: the build host makes them the firmware's own before stage 5, which would otherwise run at phase 0.
After stage 7: Gen Out looped to CH1 and CH2, a sine at the highest rate, the same counts; a cross-check, not a gate.

### A unit's ADC timing

The phase and edges stage 4 chose on one HDS242S are fixed in the firmware. `tools/host/adctiming.py` tells whether they suit another unit: any HDS25, HDS242 or
HDS272 with FreeHDS (0.25.0 or later) and our FPGA image, over USB, **nothing connected to CH1 and CH2**, no hands needed. It only reports.

    .venv/bin/python tools/host/adctiming.py --note "cold"      # about 2.5 minutes (143 and 152 s on an HDS242S)

- **How.** At the edges the firmware uses, it steps ADC_PHASE through all 64 places, first with two channels (each half of the ADC on its own channel), then
  with CH1 alone interleaved (half B's clock late, both rising). The position DAC holds the level on the step from one code to the next, where the input's own noise changes many
  bits at once: codes -1/0 (all eight), 31/32, -33/-32, 63/64 and -65/-64. Each half sees each of the 64 phases ten times, 4,000 samples each,
  and the fixed phase and those 1,000 ps either side 30 times or so. A record that doesn't show its step is taken again. A sample further from the level than noise reaches (`limit` of each level under `at_code` in the file) is a wrong one.
- **Setting the level.** With an input as quiet as the HDS242S's (2026-12-25: standard deviation 0.02-0.07 of a code between steps, 0.5 on one) the mean against the DAC is a staircase
  of 30-35 DAC values a step, and the level wanders by up to half a code within minutes. So the tool brackets each step and halves the way until both codes have 25 % of the samples (10 % after 16 tries), and sets it again
  when it wanders off in a pass. At code 0 that unit read either all 0 or half 0, half -1 at one position (cause not found, *possibly* all data lines switching at once): four records near a step count together.
  A read the scope answers with `NAN` is taken again (`reads_without_record` in the file), ten times at most.
  A step the gain shows as one count (there -33/-32) is read through ADC_LIVE. A level no position holds is replaced (32 by 96 or 48, 64 by 96 or 48, likewise below 0) or left out, which the
  output says; every try (DAC, mean, std, share either side) is in the file. A phase is judged with at least three of the five levels, -1/0 among them.
- **Noise and spread.** Each level has its own limit, 6.5 times the noise there, taken from the samples within 3 counts of the middle: a plain standard deviation would take in the very errors looked for
  (bit 3 wrong in 4 % of the samples makes it 1.6). A level counts only if its limit still shows a wrong bit 3; code 0's also with bit 4, as only there the top bit changes and the other levels look after bit 3, but at least two
  others must show it. Samples off by less than bit 4 at phases all round (four separate groups of phases, or half of them) are the input's, not the clock's: `wider spread` in the output, no error, and that level doesn't
  count for bit 3. Half A of the HDS242S, interleaved, is noisier than half B, cause open ([todo.md](todo.md)), but not enough to hide a level (2026-12-25). `references` in the file has every visit's first records, on and beside the step.
- **The line of 64 marks** is one half's: `.` clean, `x` wrong samples, `?` not enough codes seen. The clean stretch goes round from 63 to 0. Below it: how far the clock could move earlier or
  later before the first wrong sample, in ps.

| Verdict | Means | Exit |
|---|---|---|
| `GOOD` | At least 1,000 ps clean on both sides of the fixed phase, for each half in both ways of sampling | 0 |
| `THIN` | Clean at the fixed phase, less than 1,000 ps on one side: works now, may not hot or cold. Run again; send us the file | 2 |
| `BAD` | Wrong samples at the fixed phase itself. Run again; send us the file | 1 |
| `UNSURE` | No phase showed a wrong sample, so the change was not seen, or fewer than three levels, or not -1/0, held near the fixed phase | 2 |
| none | Refused (stock's image, another scope), something connected, a key pressed, cut short: the text says which | 3 |

- **Why 1,000 ps.** 8 of the 64 phases: 3 for the ends of the bad stretch, seen only by chance (stage 4 saw strays at 33 and 36, not at 34 and 35), 5 for heat and supply, which one run doesn't
  see: 40 % of the 1.5 ns the ADC's data may take to change by its datasheet (valid 3.0 ns, settled 4.5 ns after the clock). A judgement, not a measured drift: runs cold and warm will show it.
  Stage 4's own margins were 3,625 ps and more, this tool's on the same HDS242S 3,250 ps and more, warm ([gateware-registers.md](gateware-registers.md#adc-timing)).
- **What it can't see.** The lowest three bits wrong alone, which hide in the noise (the output names it: 4 codes or less, with half a count of noise); errors rarer than about 1 in 40,000 samples at the fixed phase (120,000 samples there without one);
  J4's side (CH2 alone never interleaves); a signal's fast edges, as the level stands still; other temperatures than the run's. Interference looks like a wrong sample: a lone `x` far from the others that is gone in the next run
  was that.
- **What it borrows**, given back on every exit: the ADC's phase and both positions (`:DEBug:ADC:*` holds, which the scope also ends by itself after 60 s), V/div (200 mV or 10 V, whichever is on the relay's
  present side, so no relay moves), bandwidth limit, GND coupling, timebase, acquire mode, trigger sweep and holdoff. A stopped record is lost. With USB pulled out the settings stay as they are and are printed.
  `WAV:STOP?` may read 65536 afterwards where it read the record's length: `hds25s.py` can't tell a stop never set from one set to that length, and the length itself would cut every longer record after.

### J4, G3 and the relays: the checks (agreed by the owner, 2026-12-19)

**J4, G3** choose what the ADC's halves listen to; they are not its power-down. Stage 4's step 3 (2026-12-19): with both low and CH1 alone,
every other sample is CH2's input. Stock raises G3 with CH1 alone and J4 with CH2 alone, *likely* sending the lone channel to both halves.
- Before stage 5's image, one channel at 2 us/div and faster shows CH1 and CH2 in turn.
- Ours drives them as stock does: low from configuration on and with both channels on, G3 high only with CH1 alone (since 2026-12-24 only while it interleaves). No other level
  is ever given. Check: `gw_bench.py adc order` (stage 5 step 1). Anything but both halves on CH1: golden, STOP.

**The relays**, done in stage 5 step 2 (K3, C3; stock writes plain levels, no pulse, and every load of the FPGA starts them low, stock's too):
1. With the group still shut (stage 4's image, lines held low weakly): under stock at 500 mV/div, the probe compensation on
   CH1, note pk-pk; load ours without changing the range; read pk-pk again. Attenuated as before: the relay latches, or its driver
   ignores the level. Much larger or clipped: it follows the level. Either is safe; it says what to expect below.
   Then the same power cycle under stock alone at 500 mV/div, which says what stock's own start does.
2. The same at 200 mV/div: no click, no change.
3. Open the group at 200 mV/div: the first write gives the level already there. Expect no click and the same pk-pk.
4. One change to 500 mV/div, 5 s, one back. Expect one click each and the baseline's pk-pk in both. The gateware keeps changes 100 ms
   apart whatever the firmware asks. No click, a click that repeats, or another scale: **OWNER** off, STOP.
5. Only then the full sweep.

What remains: a coil driven longer than stock drives it would show nowhere but in heat. Against it: the trace shows stock holding
the same steady level for as long as a range stays.

## Stage 5: the ADC's routing, the relays, the whole front end (about 1.5 hours)

**Stages 5 and 6 run in one go**, judged at the bench by each step's own criteria: no report between them unless a step says STOP, gives an
`ASK` or asks for a decision. One image, `fh_bench_top-5.bin`, serves stages 5, 6 and 7 and stays in the primary slot between them;
golden stays stock's. A bench day still ends with `gateware.py restore`, **OWNER** off and on.

Writes, each for the owner to approve: the firmware `+bench-g6` (again, as the ADC's routing is new in it), the image, the firmware
`+bench-ge` (step 2; stage 6 keeps it). Build both firmwares before starting.

**Newly driven:** J4 and G3 (what the ADC's halves listen to), K3 and C3 (the two attenuator relays), and the generator's 18 lines (its
DAC, E6, C5, D5). Tested one after the other: `+bench-g6` keeps the relays and the generator shut, `+bench-ge` the generator, which
`gen.c` then can't open. Shut lines stand at stock's levels after configuration; only the DAC's clock runs, as stock's does.

**What could go wrong**, and what shows it:
- G3 does something else than the trace and stage 4 suggest: both halves don't show CH1 in step 1. STOP, golden.
- The image's own start moves a relay, K3 and C3 being driven low from configuration on: a click at power-on that stock doesn't give. Set
  200 mV/div or less first, where low is the relay's present state.
- A relay doesn't follow, or not back: a wrong amplitude in step 2. STOP.
- A coil driven longer than stock drives it: nothing here would show it but heat. The trace has stock holding the same steady level.
- **Gen Out may stand at about +3.5 V** while ours runs, as at stock's power-on ("Gen Out while shut", below): **nothing connected to Gen Out
  until stage 7**. That is this stage's image, with E6 low while shut, stock's level after configuration; the image after stage 7 holds
  stock's off instead, E6 high and 0 V. What E6 switches is unknown.

0. **First run**, only USB connected. **WRITE** the firmware `-DBENCH_GROUPS=0x06` built from this commit (the routing is new in it; `*IDN?`
   `+bench-g6`). Under stock: both channels on, 100 mV/div, DC, probe 1x, `ACQ:TYPE NORM`. **WRITE** the image, **OWNER** off;
   `gw_bench.py stage4`, **OWNER** on. Expect `SAME`: half A's mean near 0, half B's about 55 below. **OWNER** listens: no more clicks than
   under stock.
1. **The routing:** **OWNER** off and on; the probe (10X, trimmed) from the compensation output to CH1.
   `.venv/bin/python tools/gw_bench.py adc order out/bench/adc-order.json`: CH2 off, 1 us/div, 40 edges of each slope. Expect
   `SAME: both halves see CH1, half B 4 ns after half A`. "stays flat" means G3 doesn't route: STOP, golden. "the halves are swapped" is
   not a hardware fault: go on with step 2 (slow timebases don't interleave) and report it; the build host then sets ADC_CLOCK bit 6 in the
   firmware, with no new image.
2. **The relays**, the probe still on CH1, as listed above ("J4, G3 and the relays"), 500 mV/div first set **under stock**:
   - `gw_bench.py relay --now` under stock at 500 mV/div, then under ours after a power cycle; then both at 200 mV/div. A finding.
     From ours to stock: `:SYSTem:GATEware:RELoad GOLDen`, no hands. From stock to ours: only **OWNER** off and on.
   - At 200 mV/div **WRITE** the firmware `-DBENCH_GROUPS=0x0E` (`build-ge`, `+bench-ge`): its first FE_ATT names no line, so no click.
   - `gw_bench.py relay` under stock, then under ours: `SAME` and one click at each of the two announced changes. Then `--ch 2`, the probe
     moved. `relay` passes when the 500 mV/div reading is within half to twice the one at 200 (noise peaks count in it; a relay left behind is
     off by about ten) and the return within 15 %. No click, a repeated one, or "the amplitude changes with the range": **OWNER** off. "The
     scope refused a setting" or "no square" is the set-up: put it right and repeat.
   - `--now` judges nothing: write its figures down.
3. **The whole front end**, probes off: `.venv/bin/python tools/selfcal_check.py zero-means --label fh`, then
   `.venv/bin/python tools/selfcal_check.py diff stock fh`, and
   `.venv/bin/python tools/gw_bench.py sweep out/bench/fh-open.json --note "inputs open"`, then
   `python3 tools/gw_bench.py compare out/bench/stock-open.json out/bench/fh-open.json`. Expect `SAME`.
   `diff`'s table has no limit of its own: report it.
4. **OWNER:** the probe's switch back to **1X** (the baseline's), the compensation output to both inputs; `sweep out/bench/fh-comp.json`, `compare` with
   `stock-comp.json`: `SAME`.

`compare` allows 0.2 division of mean, 3 % of pk-pk and 0.5 % of frequency by default (`--tol-div`, `--tol-pct`,
`--tol-freq`), skipping readings clipped in either run. Goes on when each range and coupling reads as in the baseline.
A STOP from `compare` in steps 3 and 4 is no danger: note the ranges and go on, unless a range is off by about ten (a relay): **OWNER** off.
These are agreed for the first pass (owner, 2026-12-18); stage 1's repeated runs under stock show the real spread,
and the tolerances are tightened to it.

## Stage 6: capture, triggers, traces, measurements (2 to 3 hours)

Straight on from stage 5, its image and `+bench-ge` kept. Nothing on Gen Out. If `adc order` found the halves swapped, judge no trace at
2 us/div and faster with CH1 alone until the build host's firmware is on.

1. No hands, nothing connected: `.venv/bin/python tools/singlesave_check.py` and `.venv/bin/python tools/openosc_scpi_check.py`. Pass: exit 0 each.
   Anything else: note the failed lines, go on, report at the end.
2. `.venv/bin/python tools/respcheck.py` under stock and under ours. It always exits 0: compare the figures. Pass: `*IDN?` replies and frames
   no slower than twice stock's; slower: note it, go on.
3. **OWNER:** the probe (back to **10X**) from the compensation output to CH1, 100 mV/div, trigger CH1 at 0.15 V; both channels on, then CH1 alone.
   At every timebase from 5 ns to 10 ms/div: `:MEASure:CHANnel1:FREQ?` 1 kHz within 0.5 % wherever a full period is on the screen, pk-pk
   0.33 V within 10 % from 50 us/div up (faster, the screen may hold only part of the square: write it down), and a screenshot with the edge at the trigger marker. Pass: all of them. A wrong frequency or a record torn in
   two: STOP. An odd-looking trace: note it and go on.
4. Triggers on the same signal: rising and falling, Normal with the level outside the signal (no capture), Single (one capture, then stopped).
5. `oscm.py shot` of step 3's 200 us/div against stage 1's: graticule and trace colours the same; the pen may differ (note it).

`tools/viewcheck.py` and `tools/stopcheck.py` use the generator's loopback: stage 7. Then the report of both stages and the log.

## Stage 7: the generator (about 1 hour, two hands-on steps)

**Needs first:** stage 6 passed (E6 as stock's off state is agreed: [gateware-plan.md](gateware-plan.md), "E6 with the output off"); if `adc order` found the halves swapped, the firmware that corrects it (CH1 alone interleaves at 2 us/div and faster).
Stage 5's image stays; only the firmware changes.

**Newly live:** the DAC's 14 lines, C5 and D5 (range and offset), E6. From this firmware on the generator's group opens at boot, so
with the output off Gen Out should be at 0 V and E6 high, as under stock.

**What could go wrong**, and what shows it:
- The off state fails and Gen Out stays at about +3.5 V: `genoff` says so, with the output never switched on. No danger to CH1; STOP.
- The DAC gets its data at the wrong moment or a data ball is another than traced: single spikes or a wrong form on the sine; `gencheck`'s
  forms fail. Output off, go on with nothing else, report.
- A wrong range or offset line: amplitude or offset off by a factor in `gencheck` and the sweep. Output off, report.
- E6 does more than switch the output: nothing here would show it. It gets stock's level for each state, so ours asks nothing new of it.

**No run under stock is needed, and one probe connection serves steps 2 to 6** (owner, 2026-12-19: few switches, mostly hands-off).
`stock-gen.json`'s generator rows stand: they were taken with the trigger on CH1 at each signal's middle. Only its range rows had the wrong
trigger, and stage 5 has judged the ranges. Every measurement triggers on the channel it reads, at mid-signal.

1. **First run, nothing on Gen Out.** First `tools/gateware.py status`: ours must run (after a `restore`, the image is written again first).
   At 200 mV/div **WRITE** the release build (`build/app.bin`, every group; `*IDN?` without `+bench`).
   By SCPI: `OUTP ON`, 5 s, `OUTP OFF`, `:SYST:ERR?`, the log, the IDs. Pass: our gateware still answers, no error, and the log's `gen:` lines show
   the output on, then off; and, as the log shows only what was meant, the registers: `:DEBug:FPGA? 13` (OPEN) = 30 throughout,
   `? 144` / `? 184` = 1 / 0 with the output on and 0 / 1 off, `? 86` the log's `56=` value. **OWNER:** nothing heard or smelt; else off.
2. **OWNER:** the probe at **1X** from Gen Out to CH1; it stays there to the end (+3.5 V does CH1 no harm). Then the Mac alone:
   **the relay after a load:** `CHAN1:PROB 1`, `CHAN1:SCAL 1` (one click), 5 s, `tools/gateware.py reload` (ours again, no hands; a click or
   two is right), then `.venv/bin/python tools/gw_bench.py genoff`, which measures at 1 V/div: the level with the output off, a 2 Vpp sine,
   off again. Pass: `SAME`, so the firmware set the relay again by itself. A sine off by about ten, or clipped: the relay wasn't set: **OWNER** off.
   "its off state failed" (over 1 V): STOP, the probe off Gen Out. "no 2 Vpp sine": check the connection once, then STOP. An `ASK`: note the
   level, go on.
3. `.venv/bin/python tools/gencheck.py`: `all checks passed`. Under ours a square is judged by its Amplitude alone, as its
   overshoot counts in Pk-pk. Failed forms or levels: output off, STOP.
4. `.venv/bin/python tools/gw_bench.py sweep out/bench/fh-gen.json --gen-only --note "loopback"`, then
   `python3 tools/gw_bench.py compare out/bench/stock-gen.json out/bench/fh-gen.json`: `SAME`. After a STOP, again with `--tol-pct 10`: note what
   the first run listed, and look at what still differs; a row off by a factor ("`5B`'s product bits", below): output off, STOP.
5. `.venv/bin/python tools/viewcheck.py`, then `.venv/bin/python tools/stopcheck.py`: `all checks passed` each. These judge the capture, not
   the generator: note failures, go on.
6. No open question is left for a session to measure: the DAC's clock edge and E6's purpose need probes on the board. `OUTP OFF`, then
   **OWNER:** the probe off; **WRITE** `gateware.py restore`, **OWNER** off and on; the log and the report.

Goes on when amplitude, offset and frequency read as in the baseline.

## After stage 7: one session for all that is new (about 45 minutes, one connection)

The owner's agreement of 2026-12-19: Gen Out at 0 V while shut, the recovery from a fault and self calibration under ours in one short
session, no long or soak run. With them goes what has run only in simulation: records that use the whole memory, the six trigger kinds beside the edge, holdoff,
high resolution, peak detect, roll and the reference traces.

One switch from stock to ours, by the scope's own installer, and one back from its menu, one probe connection. The Mac judges every step alone: `SAME` or `all checks passed` goes on,
`ASK` is noted and goes on, `STOP` stops unless the step says otherwise. **Every measurement triggers on CH1, the channel it reads, at
mid-signal**; the scripts set it, and a command sent by hand keeps to it.

**Needs first:** stage 7 passed. The image `fh_bench_top-9.bin` by its SHA-256 ([development.md](development.md#gateware); it supersedes
`-8`) and the branch it comes with. The same image packed for the scope's installer, `fh_bench_top-9.fpga`
(`gateware.py pack`), from the build host's `out/gateware/`: SHA-256 `c3e6fd60f6908bdd564f4b63405b621040f36f644d3bec6a522cf7d5be951b7f`. Two builds: the release one (`build/app.bin`) and one that keeps the generator's group shut,
`cmake -S . -B build-ge -DBENCH_GROUPS=0x0E && cmake --build build-ge --parallel` (`*IDN?` ends `+bench-ge`).

**Newly live:** nothing. The image drives the same balls; E6 is high and `56` at its 0 V code from configuration on.

1. **Stock's gateware still running, nothing connected. The scope installs our image by itself** (owner, 2026-12-19; [gateware.md](gateware.md#install-from-the-scope)).
   `.venv/bin/python tools/gateware.py check-crc --backup <the unit's FPGA flash backup>`: `match`, else STOP. Set both channels to 1 V/div:
   `.venv/bin/python tools/host/hds.py set --ch 1 --probe 1 --scale 1`, the same with `--ch 2`. **WRITE, one approval for all of it: the firmware,
   the image into the data flash, and the install into the FPGA's flash that follows without a further question:**
   `.venv/bin/python tools/oscupdate.py build/app.bin out/gateware/fh_bench_top-9.fpga`. The tool may refuse with "stock's files lie
   where the image goes": nothing was erased, STOP and report. Right after it, `gw_bench.py after7 trims` notes stock's trims (move a `trims-stock.json` of an earlier build out of `out/bench/` first: its format is older). Then read
   `:SYST:GATE:INST?` every 5 s until `done` (this first time it writes stock's image back as a proof, then ours; note both times and the notices on the screen): the
   scope stays usable meanwhile, and the last notice says "Switch off and on to finish". `failed`: its message, `:DEBug:LOG?`, STOP; stock still runs.
   Still `idle` after 30 s: `:SYST:GATE:AUTO?`; if it starts with `0`, an earlier choice holds it back: `:SYST:GATE:AUTO ON` (the same approval).
   Before step 2's power-off `CHAN1:SCAL?` and `CHAN2:SCAL?` must read 1 V/div, as the restart can lose a change just made: else set them again.
   Copy the log's `reset flags` line into the report, here and after step 2's power-on: the dark-screen rescue relies on `power` in it.
2. **The relays at a power-on.** **OWNER:** off, then on, listening. Ours starts both relay lines low, then the firmware sets them to the
   stored ranges: *likely* one click a channel at 500 mV/div or more (the two may sound as one), none at 200 mV/div or less.
   `tools/gateware.py status`: ours, with the image's build ID; `:DEBug:FPGA? 15` = 3 (FEATURES); `:DEBug:GATEware:FAULt?` starts with `ok,0`, here and again before step 7 (the first
   image that counts clock losses shorter than a clock): else STOP, back to stock. Then both channels to 200 mV/div
   (`--scale 0.2`, one click each), 5 s, and **OWNER:** off and on once more: no click. Write down what was heard. No click at
   1 V/div is a finding, as step 4 shows whether the relay is right; clicks that go on: **OWNER** off, STOP.
3. **Zero step, still nothing connected:** `gw_bench.py after7 zero` (about 1 minute). Gen Out's off level is not exactly 0 V, so
   the probe must not be on it yet. A STOP names the input and why: nothing is stored; check that both are open and run it once more.
4. **OWNER:** the probe at **1X** from Gen Out to CH1; it stays untouched until step 9. `gw_bench.py genoff`: `SAME`, as in stage 7, at
   1 V/div. It also notes that the sine arrived, which step 8 needs, and checks that the gateware took this unit's 0 V code (`57`).
   Over 1 V with the output off: STOP, **OWNER** takes the probe off Gen Out. A sine off by about ten: the relay wasn't set, **OWNER** off.
5. The scripts, no hands: `.venv/bin/python tools/gencheck.py`, `.venv/bin/python tools/viewcheck.py`,
   `.venv/bin/python tools/featcheck.py` (about two minutes). The first two end with `all checks passed`, the third with
   `SAME: all ... checks passed`. Failed forms or levels in `gencheck`: output off, STOP. Failures in the other two can do no harm:
   the failing group once more (`featcheck.py --only runt`, the names in `--help`), then go on and send the whole output. `featcheck`'s `?`
   lines make it `ASK`: it couldn't judge, e.g. too little noise for high resolution or no free reference (Settings > Reference,
   the owner's choice, then `--only ref`). It leaves the output off and the settings as they were but for three: Roll comes back as Auto, the
   readout's end as the record's length, and its generator table stays until the power goes off if none was loaded.
6. `gw_bench.py after7 image` (about 1 minute). `ASK`: a range is at its limit or its image stays above -50 dB: note its line. The log
   (`:DEBug:LOG?`) has `half B n/100 of a count` for each range: copy them into the report.
7. `gw_bench.py after7 fault`: with the sine playing the gateware is reset, then locked; each time the firmware must set everything up again
   within 3 s, the output off at 0 V, then the same sine. The picture goes dark for about half a second. **OWNER:** one look at the
   scope when it has ended, as no script sees the panel: the picture stands still, its colours right, grid and trace there. Don't repeat it
   within a minute: after three in a row the firmware gives up by design. `STOP`, or a wrong picture: `:DEBug:GATEware:FAULt?`, the log,
   **OWNER** off and on.
8. **Gen Out while its group is shut**, at both codes, within half an hour of step 4 (an open input reads 0 V too, so it asks for
   `genoff`'s sine; later: `genoff` again first). **WRITE** `tools/oscupdate.py build-ge/app.bin`: this build never opens the group, and
   the lock, the loader and the restart are behind it. `gw_bench.py after7 shut`: at this unit's own code. `tools/gateware.py reload` (ours
   again, no hands; Gen Out at about +3.5 V while it loads), then `gw_bench.py after7 shut --nominal`: at the code from configuration on.
   `SAME` within 0.1 V; an `ASK` at the nominal code is a figure for the build host (`FH_GEN_ZERO`). Over 1 V: STOP, **OWNER** takes
   the probe off Gen Out.
9. **WRITE** `tools/oscupdate.py build/app.bin`, then `gw_bench.py genoff`: `SAME`, so the probe was on all along. `OUTP OFF`, **OWNER:** the
   probe off.
10. **Back to stock from the menu, and it stays. WRITE, OWNER:** Settings > System > FPGA image > Restore, confirm; when it says so, off and on.
   `tools/gateware.py status`: stock's. Wait 30 s: nothing is installed by itself, `:SYST:GATE:AUTO?` starts with `0`.
   `gw_bench.py after7 trims`: `SAME`, so stock's trims (zero, `5A`, `B3`, `D0`) are as they were. If the menu fails: `tools/gateware.py restore`.
   The log and the report.

**Not tested here:** a real loss of the PLL's lock (it needs the oscillator stopped); step 7's reset is the same one from
within, and the simulations drop the lock itself, for less than a clock too. What `featcheck` can't judge: time scales and levels come from the
same clock and generator, so an error both share doesn't show. Holdoff, times and widths are tried far from their limits (the limits to a
sample: `test_gw_trig`), the kinds only at 8 ns a sample; high resolution reaches a host as whole counts, so its lower noise
and its filter show, not the finer steps; CH2 stays open.

## Session 2: captures that follow by themselves, persistence, stopped zoom (about 25 minutes, one connection)

For what came after the first session (2026-12-20): every trigger a capture and all of them on the screen, with maximum, minimum and Vpp over them; the picture kept
after a Stop; persistence; a stopped record zoomed, moved and shown at another V/div; Amplitude as top minus base; either edge, noise reject and LF reject; `WAV:VIEW?`
by the panel's window. All of it has run only in simulation.

One switch from stock to ours, by the scope's own installer. **Ours stays on the scope if everything passes** (owner, 2026-12-20). The Mac judges as in the first session: `SAME` or `all checks passed` goes on,
`ASK` is noted and goes on, `STOP` stops unless the step says otherwise. Every measurement triggers on CH1, the channel it reads, at mid-signal.

**Needs first:** the session above. The release build of the branch it comes with (`build/app.bin`) and `fh_bench_top-10.fpga`, packed for the scope's
installer, from the build host's `out/gateware/`: SHA-256 `8f1ad9185f3071b7229a452c0b33aa6e390a37a062228ccdc0551cab76244ce3`.

**Newly live:** nothing, the same balls as before. **Relays:** a click only where a channel's V/div passes between 200 and 500 mV: in
`featcheck` at its high resolution check and back, and where a script first sets or gives back the V/div. One at any other time is a finding.

1. **Stock's gateware still running, nothing connected; the scope installs our image by itself.** Both channels to 1 V/div:
   `.venv/bin/python tools/host/hds.py set --ch 1 --probe 1 --scale 1`, the same with `--ch 2`. **WRITE, one approval for all of it: the firmware, the image into the
   data flash, and the install into the FPGA's flash that follows without a further question:** `.venv/bin/python tools/oscupdate.py build/app.bin out/gateware/fh_bench_top-10.fpga`.
   Then `:SYST:GATE:INST?` every 5 s until `done` (no proof this time: it is done once a unit). Stock was restored by choice last time; an image with another CRC
   ends that, so it starts by itself. Still `idle` after 30 s: `:SYST:GATE:AUTO?`, and if it starts with `0`, `:SYST:GATE:AUTO ON` (the same approval).
   `failed`: its message, `:DEBug:LOG?`, STOP; stock still runs. `CHAN1:SCAL?` and `CHAN2:SCAL?` must still read 1 V/div, else set them again.
2. **OWNER:** off, then on (*likely* one click a channel). `.venv/bin/python tools/gateware.py status`: ours; `:DEBug:LOG?` has `FreeHDS gateware: version 1, build 0C9C3320`; `:DEBug:FPGA? 15` = 31 (FEATURES);
   `:DEBug:GATEware:FAULt?` starts with `ok,0`: else STOP, back to stock (below).
3. **OWNER:** the probe at **1X** from Gen Out to CH1, untouched until step 6. `.venv/bin/python tools/gw_bench.py genoff`: `SAME`. Over 1 V with the
   output off: STOP, **OWNER** takes the probe off Gen Out.
4. The scripts, no hands: `.venv/bin/python tools/gencheck.py`, `.venv/bin/python tools/viewcheck.py`, `.venv/bin/python tools/featcheck.py` (under five minutes). Failed
   forms or levels in `gencheck`: output off, STOP. Failures in the other two can do no harm: the failing group once more (`--only`), then go on and
   send the whole output, with the captures and views a second it prints.
5. **OWNER:** one look at three scenes, nothing to touch. The Mac sets each one and asks before the next. Each `query` call ends with `"SYST:ERR?"`, which must give `0`.
   - **A live glitch:** `.venv/bin/python tools/featcheck.py --only live --hold 60`, from its line "left on the screen": a steady square two divisions high, one rising
     edge in the middle; on it, nearly all the time, solid blocks from the square out to a division higher and a division lower: a frame's captures fill each column from lowest
     to highest. Not: the square alone with a block now and then.
   - **Persistence.** The setting, then the change of amplitude, as two calls:
     `.venv/bin/python tools/host/hds.py query "CHAN2:DISP OFF" "CHAN1:SCAL 0.5" "CHAN1:OFFS 0" "TIM:SCAL 2e-5" "TIM:OFFS 0" "TRIG:MODE EDGE" "TRIG:COUP DC" "TRIG:EDGE:SOUR CHAN1" "TRIG:EDGE:SLOP POS" "TRIG:EDGE:LEV 0" "TRIG:SWE NORM" "SOUR:FUNC SIN" "SOUR:FREQ 10000" "SOUR:VOLT 2" "SOUR:VOLT:OFFS 0" "OUTP ON" "RUN" "DISP:CONT PERSISTENCE,1"`,
     2 s later `.venv/bin/python tools/host/hds.py query "SOUR:VOLT 1"`: a bright sine two divisions high, and dimmed all between it and a
     still sine four divisions high, closing where both cross the middle. Then `.venv/bin/python tools/host/hds.py query "DISP:CONT CLEAR"`: the dimmed part is gone; `"DISP:CONT PERSISTENCE,0"`.
   - **A stopped zoom:** `.venv/bin/python tools/host/hds.py query "SOUR:VOLT 2" "RUN"`, 2 s later `"STOP"`: the sine stands, a rising crossing in the middle. Then
     `.venv/bin/python tools/host/hds.py query "TIM:SCAL 5e-6" "TIM:OFFS 2e-5"`: the same sine four times as wide, that crossing four divisions left of the middle, its top one
     to the right, the scope still on Stop. `"TIM:SCAL 2e-5" "TIM:OFFS 0"`: the picture of before. `"OUTP OFF" "RUN"`.

   Write down what differs; a wrong picture is no reason to stop. The last two scenes leave the scope's settings as they set them.
6. `:DEBug:GATEware:FAULt?` still starts with `ok,0`; `:DEBug:LOG?` into the report. `.venv/bin/python tools/host/hds.py query "OUTP OFF"`, **OWNER:** the probe off.
7. Everything passed: ours stays. `:SYST:GATE:INST?` isn't `failed`, `:SYST:GATE:AUTO?` starts with `1`. The log and the report.

**Back to stock** only after a STOP, for anything odd, or when a comparison with stock is needed. **WRITE, OWNER:** Settings > System > FPGA image > Restore, confirm; when
it says so, off and on. `.venv/bin/python tools/gateware.py status`: stock's; after 30 s `:SYST:GATE:AUTO?` starts with `0`; `.venv/bin/python tools/gw_bench.py after7 trims`:
`SAME` against the first session's. If the menu fails: `.venv/bin/python tools/gateware.py restore`. A dark screen after a power-on: leave the scope on for two minutes, it puts stock's back by itself.

**A later session then starts from ours.** A newer image installs over it the same way; golden stays stock's copy. From ours nobody has to switch off and on: the
image loads by itself at once, the settings saved first, unless a save or a meter log is in progress (0.21.1; 0.21.0 waited for 10 s without a key or a command, the output off, the scope running, no Single armed and not on the meter screen; F1 Load now does it at once).

**Not tested here:** two channels, peak detect and high resolution with captures that follow by themselves (`test_gw_fast`, `test_gw_zoom`); the limits of either
noise reject or the filters' corners (`test_gw_trig`); the live panel itself; rare glitches shorter than 10 us, the length of a point in a table of 10 ms (32 ns spikes: `test_gw_fast`).

## Session 3: segments, averaging, trigger out, two levels of brightness (about 25 minutes, both probes connected once)

For what came after session 2 (2026-12-20): the memory split into segments, averaging, a pulse a trigger on the compensation terminal or Gen Out, the
generator's cycle as the trigger's source, the last capture bright over the others dimmed, and quick views at 1 and 2 ms/div. All of it has run only in simulation.

**It starts from ours** (-10, on the scope since session 2), and ours stays if everything passes. Verdicts as in session 2: `SAME` or `all checks passed` goes on, `ASK` is
noted and goes on, `STOP` stops unless the step says otherwise.

**Needs first:** session 2. The release build of the branch this page comes with (`build/app.bin`) and `fh_bench_top-11.fpga`, packed for the scope's installer, from the
build host's `out/gateware/`: SHA-256 `32d37370c5e31dc655e84e6a34609a4589c0b1f047e59f6239ee126bbef0b73b`, build ID `60F2F534`.

**Newly live:** no ball, but two outputs carry something new: the compensation terminal the trigger's pulse, and Gen Out the pulse at a logic level. **Nothing but the
scope's own CH1 goes on Gen Out until step 3 has passed.** **Relays:** a click only where a channel's V/div passes between 200 and 500 mV: in `featcheck` at high resolution and
averaging and back, at step 6's second scene and back, and where a script first sets or gives back the V/div. One at any other time is a finding.

1. **Before the update.** **OWNER:** anything odd in daily use since session 2? In the owner's words into the report. `:DEBug:GATEware:FAULt?`: `ok` and how many recoveries
   since the power-on, 0 expected; `:DEBug:LOG?` into the report. `:DEBug:FPGA? 15` = 31, the image of session 2.
   **OWNER:** both probes at **1X**, CH1 on Gen Out, CH2 on the compensation terminal, untouched until step 8.
   Note both channels' probe factor and V/div (`CHAN1:PROB?`, `CHAN1:SCAL?`, the same for `CHAN2`), then `.venv/bin/python tools/host/hds.py set --ch 1 --probe 1 --scale 1 --offset 0`, the same
   with `--ch 2`: the scripts give back what they find, and the commands sent by hand below need 1X.
2. **The image installs over the running one and loads by itself, nobody switches off and on.** `.venv/bin/python tools/host/hds.py query "OUTP OFF" "RUN"`, the scope screen on show.
   **WRITE, one approval for all of it: the firmware, the image into the data flash, and the install into the FPGA's flash that follows without a further question:**
   `.venv/bin/python tools/oscupdate.py build/app.bin out/gateware/fh_bench_top-11.fpga`. Then `:SYST:GATE:INST?` every 5 s until `done`. `failed`: its message, `:DEBug:LOG?`, STOP; -10 still runs.
   Still `idle` after 30 s: `:SYST:GATE:AUTO?` says what it waits for. At `done` the screen says `FPGA ready: waits for log/save` until it does, and **now send nothing and press nothing for 20 s**: the
   load comes at once (0.21.0: after 10 s without a key or a command). USB goes away and comes back as the firmware starts over. Then `:DEBug:FPGA? 15` = 511 (31 before: not loaded yet, wait
   again, or F1 Load), `:SYST:GATE:AUTO?` starts with `1`, `:DEBug:LOG?` has the new build's line `FreeHDS gateware: version ...`, `:DEBug:GATEware:FAULt?` starts with `ok,0`: else STOP.
3. **Trigger out, before anything else:** `.venv/bin/python tools/gw_bench.py trgout` (about three minutes). First how fast Gen Out's offset filter is, by the generator; then Gen Out's idle level while it comes on and goes off, and its pulses, at 1.8, 2.5 and 3.3 V both
   ways round; what must be refused; the terminal's pulse, both delays, its 1 kHz back. `STOP` with `output off`: Gen Out went below -0.3 V or more than 0.3 V over the level: **OWNER** takes the
   probe off Gen Out, report. Any other `STOP`: once more, then go on, but Gen Out's pulse isn't for use. A `FAIL` at `GEN_OFFSET's filter` ends Gen Out's part
   before any ramp: the filter is slower than the ramp allows for (`RAMP_TAU_MS`). That, or `?` on a line of the ramp or the filter: no logic input on Gen Out until it is changed. `?` at CH2: its probe; once more.
   Into the report: the filter's time, the levels, the edges, both delays, what the shortest pulses reach, how far the terminal follows the generator.
   From the image after session 4's on, the terminal's delay is that of its falling edge (Inverted), and its pulses are judged with its late, slow rise (`TRG_RELEASE`).
4. **Gen Out as the generator again:** `.venv/bin/python tools/gw_bench.py genoff`: `SAME`. Over 1 V with the output off: STOP, **OWNER** takes the probe off Gen Out.
   `.venv/bin/python tools/gencheck.py`: failed forms or levels: output off, STOP. `.venv/bin/python tools/viewcheck.py`.
5. `.venv/bin/python tools/featcheck.py` (about six minutes, no hands). A failure can do no harm: the failing group once more (`--only`), then go on and send the whole output. Into the report as numbers:
   **`TRG_GEN_DELAY = n`**, which goes into the firmware (since 0.22.0 printed only where the firmware's own value is off); the noise at 2x and 32x; captures a second when averaging and at 1 and 2 ms/div; the median of `WAV:VIEW?` there.
6. **OWNER:** one look at three scenes. The Mac sets each one and asks before the next. Each `query` call ends with `"SYST:ERR?"`, which must give `0`.
   - **A live glitch:** `.venv/bin/python tools/featcheck.py --only live --hold 60`, from its line "left on the screen": a bright, steady square two divisions high, one rising edge in the
     middle; behind it, nearly all the time, **dim** solid blocks from the square out to a division higher and a division lower. Not: blocks as bright as the square (session 2's picture), or a square that is dim in places.
   - **Averaging.** `.venv/bin/python tools/host/hds.py query "CHAN2:DISP OFF" "CHAN1:SCAL 0.01" "CHAN1:OFFS 0" "TIM:SCAL 2e-5" "TIM:OFFS 0" "TRIG:MODE EDGE" "TRIG:COUP DC" "TRIG:EDGE:SOUR CHAN1" "TRIG:EDGE:SLOP POS" "TRIG:EDGE:LEV 0" "TRIG:SWE NORM" "SOUR:FUNC SIN" "SOUR:FREQ 10000" "SOUR:VOLT 0.02" "SOUR:VOLT:OFFS 0" "OUTP ON" "ACQ:TYPE NORM" "RUN"`
     (one click): a sine two divisions high with a fuzzy edge. Then `.venv/bin/python tools/host/hds.py query "ACQ:COUN 32" "ACQ:TYPE AVER"`: the same sine, as high and in the same place, now a thin clean line. Back: `.venv/bin/python tools/host/hds.py query "ACQ:TYPE NORM" "CHAN1:SCAL 0.5"` (one click).
   - **Segments.** `.venv/bin/python tools/host/hds.py query "SOUR:FUNC PULS" "SOUR:PULS:DCYC 20" "SOUR:FREQ 1000" "SOUR:VOLT 2" "TIM:SCAL 1e-5" "TRIG:EDGE:SLOP EITH" "ACQ:SEGM:COUN 10" "ACQ:MODE SEGM" "SING"`: it stops at once, the line at
     the top left ends at `10/10` with two times. The bench machine steps them (owner, session 3: not by F3): `ACQ:SEGM:IND 9` down to `1`, a screenshot each (`:DISPlay:DATA?`): `9/10`, `8/10` and so on to `1/10`, an edge in the middle each time, rising and falling in turn;
     the second time (since the one before) is `+200.000us` and `+800.000us` in turn, the first falls from about 4.2 or 4.8 ms to 0. Then Acquire > Show, All: the rising and the falling edge together, the chosen one bright, the
     other dim; Up and Down change which. Back: `.venv/bin/python tools/host/hds.py query "ACQ:MODE RTIM" "TRIG:EDGE:SLOP POS" "TRIG:SWE AUTO" "OUTP OFF" "RUN"`.

   Write down what differs; a wrong picture is no reason to stop. The last two scenes leave the scope's settings as they set them.
7. **A power-off, with trigger out left on at the terminal.** `.venv/bin/python tools/host/hds.py query "TRIG:OUTP COMP" "TRIG:OUTP?"`: `COMP`. `:DEBug:GATEware:FAULt?` still starts with `ok,0`; `:DEBug:LOG?` into the report. **OWNER:** off, then on.
   Ours starts: `:DEBug:FPGA? 15` = 511, `:DEBug:GATEware:FAULt?` `ok,0`. Trigger out is off again: `.venv/bin/python tools/host/hds.py query "TRIG:OUTP?" "OUTP?" "ACQ:MODE?"`: `OFF`, `0`, `RTIM`, and
   `.venv/bin/python tools/host/hds.py query "CHAN2:DISP ON" "CHAN2:SCAL 1" "TRIG:EDGE:SOUR CHAN2" "TRIG:EDGE:LEV 1.5" "TIM:SCAL 5e-4"`, 2 s later `.venv/bin/python tools/host/hds.py query "MEAS:CHAN2:FREQ?" "MEAS:CHAN2:PKPK?"`: the terminal's 1 kHz, about 3.3 V.
8. **OWNER:** both probes off. Step 1's probe factors and V/div back. Everything passed: ours stays. `:SYST:GATE:INST?` isn't `failed`, `:SYST:GATE:AUTO?` starts with `1`. The log and the report.

**Back to stock** only after a STOP, for anything odd, or for a comparison: as in [session 2](#session-2-captures-that-follow-by-themselves-persistence-stopped-zoom-about-25-minutes-one-connection).

**Not tested here:** Gen Out into 50 ohm, and edges faster than a 1X probe passes; what Gen Out's pulse does when the scope itself goes (power-off, an update's hand-over, a reload, a reset of the gateware): the scope can't
watch that, it needs a second one, so no logic input should hang on it then; segments with two channels (`test_gw_seg`),
averaging at other timebases (`test_gw_avg`), and either with a trigger kind other than edge.

## Session 4: the release's new features, Stop's kept picture, trigger out after a real trigger (about 15 minutes, both probes connected once)

For what came after session 3 (2026-12-20): the open PRs (triangle, UART bytes as characters, the trigger point at 10, 50 or 90 %, `WAV:POIN:MODE MEAN`), the
fix of the two-level trace's Stop and closing pass, and trigger out's pulse after a real trigger, whose check found none in session 3. Verdicts as in session 3.

**It starts from ours** (-11, on the scope since session 3), and ours stays if everything passes.

**Needs first:** session 3. The release build of the branch this page comes with (`build/app.bin`) and `fh_bench_top-12.fpga` from the build host's
`out/gateware/`: SHA-256 `256091ca23c160c256f2f2d2c451ad530b6e0f2aa24297018789250f1a31d120`, build ID `902D2604`.

**Newly live:** nothing; the same balls and outputs as session 3. **Relays:** a click only where a script sets or gives back a V/div across 200 and 500 mV.

1. **Before the update.** `:DEBug:GATEware:FAULt?`: `ok,0`; `:DEBug:FPGA? 15` = 511. **OWNER:** both probes at **1X**, CH1 on Gen Out, CH2 on the compensation terminal,
   untouched until step 6. Note both channels' probe factor and V/div, then `.venv/bin/python tools/host/hds.py set --ch 1 --probe 1 --scale 1 --offset 0`, the same with `--ch 2`.
2. **Install, as in session 3** (one approval: the firmware, the image into the data flash, the install that follows): `.venv/bin/python tools/oscupdate.py build/app.bin out/gateware/fh_bench_top-12.fpga`,
   `:SYST:GATE:INST?` every 5 s until `done`, then 20 s with nothing sent or pressed. `:DEBug:FPGA? 15` = 511, `:SYST:GATE:AUTO?` starts with `1`, the log's build line has `902D2604`, `:DEBug:GATEware:FAULt?` `ok,0`: else STOP.
3. **Trigger out:** `.venv/bin/python tools/gw_bench.py trgout`. Everything as in session 3; where it found no pulse after a real trigger it now prints `no new record in 1 s` or where the
   record's highs are, and keeps that record in `out/bench/trgout-*.csv`: send those lines and files. A pulse found: the delays into the report.
4. `.venv/bin/python tools/featcheck.py --only live segments dim` (no hands): the Stop and the kept picture. A failure: once more, then go on.
5. **OWNER:** one look at four scenes, set by the Mac, a screenshot of each (`:DISPlay:DATA?`). Each `query` ends with `"SYST:ERR?"`: `0`.
   - **Triangle:** `.venv/bin/python tools/host/hds.py query "CHAN2:DISP OFF" "CHAN1:SCAL 0.5" "TIM:SCAL 2e-4" "TRIG:EDGE:SOUR CHAN1" "TRIG:EDGE:LEV 0" "TRIG:SWE AUTO" "SOUR:FUNC TRI" "SOUR:FREQ 1000" "SOUR:VOLT 2" "SOUR:VOLT:OFFS 0" "OUTP ON" "RUN"`: a triangle 4 divisions high, rising and falling alike. Then `"SOUR:FUNC RAMP"`: the ramp as before.
   - **Trig point:** `"TIM:REF LEFT"`: the trigger point moves to a tenth of the screen from the left; `"TIM:SCAL 1e-4"`: it stays there; `"TIM:REF CENT"` back.
   - **UART as characters:** `"TIM:SCAL 1e-3" "TIM:REF LEFT" "DEC:PROT UART" "DEC:STAT 1" "DEC:UART:BAUD AUTO" "DEC:UART:SOUR CHAN1" "DEC:UART:FORM ASC" "TRIG:SWE NORM" "TRIG:EDGE:SLOP NEG" "TRIG:EDGE:LEV 0"`, then `SOUR:UART 9600,"FreeHDS 4"` a few times (it turns the output on itself): the strip shows `F r e e H D S`, a space as `20`, `4`. `"DEC:UART:FORM HEX"`: two hex digits each. Back: `"DEC:STAT 0" "TRIG:EDGE:SLOP POS" "TRIG:SWE AUTO" "TIM:REF CENT"`.
   - **MEAN over a whole record:** `"ACQ:MDEP 65536" "SING"`, then `"WAV:SOUR CHAN1" "WAV:POIN 1024" "WAV:POIN:MODE MEAN" "WAV:PRE?"`: the second field `2`; `WAV:DATA?` 4096 bytes after its header. `"WAV:POIN:MODE PEAK" "WAV:POIN 0" "ACQ:MDEP 32768" "RUN"` back.
6. **A power-off with Triangle, Format ASCII and Trig point LEFT chosen** (`"SOUR:FUNC TRI" "DEC:UART:FORM ASC" "TIM:REF LEFT"`). **OWNER:** off, then on. `:DEBug:FPGA? 15` = 511, `ok,0`;
   `"SOUR:FUNC?" "DEC:UART:FORM?" "TIM:REF?"`: `TRI`, `ASC`, `LEFT`; `OUTP?` `0`. Back: `"SOUR:FUNC SIN" "DEC:UART:FORM HEX" "TIM:REF CENT"`. **OWNER:** both probes off; step 1's factors and V/div back.

## Session 5: session 4's fixes (about 10 minutes, both probes connected once)

For session 4's faults (2026-12-20): trigger out on the terminal came out inverted (the board inverts that ball: ours now drives it the other
way), the triangle dropped at every peak (the table was one entry short), and after `SOUR:UART` the next shape kept the UART's repeat rate
(MEAN's odd values: a 94 Hz triangle), while an unset `WAV:STOP` given back by the scripts cut later 64K reads to 32K.

**It starts from ours** (-12), and ours stays if everything passes. **Needs first:** session 4. The release build of the branch this page comes with
(`build/app.bin`) and `fh_bench_top-13.fpga` from the build host's `out/gateware/`: SHA-256
`65c698682de733b79f1eb5c921534262571fbb8a0cff56961093a39e1135b4a4`, build ID `E94588F4`.

**Newly live:** nothing; the terminal's ball only changes its polarity. **Relays:** a click only where a script sets or gives back a V/div across 200 and 500 mV.

1. **Before the update**, as session 4's step 1 (`ok,0`, 511). **OWNER:** both probes at **1X**, CH1 on Gen Out, CH2 on the compensation terminal, untouched
   until step 5; the Mac sets both channels to 1X, 1 V/div, offset 0 and notes what was there.
2. **Install, as in session 4**, with `fh_bench_top-13.fpga`; the log's build line has `E94588F4`; else STOP.
3. **Trigger out:** `.venv/bin/python tools/gw_bench.py trgout`. Expected now: the terminal's pulse after a real trigger high from idle low, its width
   read from the falling edge, the inverted one low from idle high; Gen Out as before. Where it still fails it prints the scope's state and log: send
   those lines and the kept `out/bench/trgout-*.csv`. The terminal's cycle above about 200 kHz is not judged (its stage can't follow).
4. **OWNER:** one look, a screenshot each: the triangle as session 4's step 5 sets it: **no dip at the peaks**, `MEAS:FREQ?` about 1000 Hz. Then
   `SOUR:UART 9600,"FreeHDS 5"` once, `"SOUR:FUNC TRI"`: `SOUR:FREQ?` 1000 and the triangle at 1 kHz again. Then MEAN as session 4's step 5
   (`WAV:STOP 65536` first): `WAV:PRE?` 1024 buckets of 64 samples (the whole 64K record), means spanning about -1 to +1 V.
5. Back: `"SOUR:FUNC SIN" "OUTP OFF"`, `"WAV:POIN:MODE PEAK" "WAV:POIN 0" "ACQ:MDEP 32768" "RUN"`. **OWNER:** both probes off; step 1's factors and V/div back.

## Open questions: what to measure

From the owner's table in [gateware-plan.md](gateware-plan.md#owners-decisions) and the *likely* entries of
[gateware-registers.md](gateware-registers.md). Each is measured under stock in stage 1 where it can be, and under ours
at the stage named. "Scope" is the bench scope with 10:1 probes and short ground springs.

### `5B`'s product bits (stage 7)

- Setup: the loopback; `gw_bench.py sweep --gen` under stock (1.8) and under ours. `src/gen.c` writes `5B` from the
  unit's calibration in both, so the same amplitude asks for the same codes.
- Instrument: the scope itself; the bench scope on Gen Out for a second reading.
- Expected: ours equals stock's for every amplitude (`gw_bench.py compare`).
- Pass: every pk-pk within 3 %. Fail: half, double, or a wrap at the larger amplitudes: the product's bits are off by
  one. Generator off, report to the build host.

### The DAC's clock edge (stages 1 and 7)

- Setup: a 10 MHz sine at 2 Vpp, Gen Out unloaded (the owner agrees to the generator). One probe on the DAC's CLOCK
  (U53 pin 28), one on DB13 (pin 1) ([hardware/README.md](hardware/README.md)); trigger on the clock.
- Instrument: the bench scope at its highest sample rate, averaging.
- Expected: ours rises about 4 ns after the data change ([gateware-registers.md](gateware-registers.md)); stock's is
  recorded in stage 1.
- Pass: setup and hold each at least the MS9714 datasheet's minimum (`vendor/MS9708-MS9714_Datasheet_V1.4.pdf`), and
  a slow full-scale ramp shows no single-sample spike that stock's doesn't. Fail: either one: generator off, report.

### E6 (stages 1 and 7)

- Setup: under stock, one probe at E6's far end and one on Gen Out (unloaded) while the output goes on and off (1 kHz,
  1 Vpp). Then, **scope off and unplugged**, the owner follows E6's net to the part it drives (continuity).
- Instrument: scope; meter in continuity mode.
- Expected: E6 high whenever the output is off (traced); what it switches is unknown. E6 can't be set alone:
  `src/gen.c` writes `90`, `B8` and `56` together, and `:DEBug:FPGA` refuses `90` and `B8`.
- Reading: the part E6 drives (an output switch, or a power-down) answers it. If E6 high mutes or disconnects Gen Out,
  the owner decides again about E6 (built: high whenever the output is off, group open or shut, as stock's).
- E6 alone (agreed by the owner, 2026-12-18), **under stock's gateware**, where `B8` drives E6 (under ours it obeys
  the generator's group): build in its own folder, `cmake -S . -B build-e6 -DBENCH_E6=ON` (`*IDN?` ends `+bench-e6`;
  never released; `tools/release_check.sh` refuses it), Gen Out unloaded, bench scope on E6 and Gen Out.
  `.venv/bin/python tools/host/oscm.py fpga B8 1`, then `fpga B8 0` (only 0 and 1 are taken): what Gen Out does with
  E6 alone. Then the release image back over USB: `tools/oscupdate.py build/app.bin`.

### Gen Out while shut (stages 1 and 3)

- Setup: the meter on Gen Out, nothing else connected; power-on, a cold start into the loader (F1 held), F1 back to
  the image.
- Instrument: meter, DC volts, a reading a second.
- Expected: stock gives about +3.5 V until the firmware's first `56` (`src/gen.c`), then 0 V, also in the loader. Ours
  gives +3.5 V whenever the generator's group is shut: from configuration, and at every hand-over and fault.
- Reading: the levels and how long each lasts are recorded. Settled (owner, 2026-12-18): +3.5 V is accepted at the
  bench with nothing connected to Gen Out until stage 7, which finds `56`'s code for 0 V; the gateware then holds it
  while the group is shut, before any release runs ours. **The image after stage 7's does** (2026-12-19): +3.5 V only while the
  FPGA loads; "After stage 7" checks it.

### The DAC when the clock is lost (stage 7)

- Setup: the generator playing a 1 kHz square into the scope; `gateware.py reload` stops every clock while the FPGA
  loads again. Stopping the 10 MHz oscillator itself is board work: not done.
- Instrument: the bench scope, single shot on Gen Out.
- Expected: the DAC keeps its last code until the new image clocks `2000` in.
- Pass: Gen Out stays within the playing range. Fail: full scale or a step outside it: the owner decides.

### Relay timing (stages 1 and 5)

- Setup: a probe on CH1's attenuator drive (K3's far end, at the relay). V/div 0.2, 0.5, 0.2 a second apart; then the
  V/div keys back and forth as fast as the owner can; then a reload and a cold start into the loader.
- Instrument: the bench scope, 200 ms/div, single shot.
- Expected: one edge per change, high from 500 mV/div up; edges at least 100 ms apart. A reload or a cold start
  drops a high line (configuration starts every pad low), then the firmware writes it once to the stored range: run
  those at 200 mV/div (line low throughout: no edge at all), and once at 500 mV/div to record the dip's length
  against stock's in stage 1. Stock's pattern is recorded in stage 1.
- Pass: as expected. Fail: an edge at 200 mV/div across a reload or lock, two closer than 100 ms, or another pattern
  than stock's: the attenuator group stays shut.

### A `D0` step's size (stage 1)

- Setup: under stock, one probe on the ADC's clock (at U10), one on the oscillator X1's output; trigger on X1. Note
  what `.venv/bin/python tools/host/hds.py query ":DEBug:ILV:D0?"` gives; read the delay after
  `hds.py query ":DEBug:ILV:D0 -8"`, then after `":DEBug:ILV:D0 8"` (16 steps apart); set the noted value back (it is
  stored with the settings).
- Instrument: the bench scope at its highest sample rate, averaging 64.
- Expected: 2.0 ns for the 16 steps: 125 ps a step, 1/8 of the 1 GHz VCO's period
  ([gateware-tracing.md](gateware-tracing.md#stocks-numbers)).
- Reading: 125 ps: ADC_PHASE's steps equal stock's. Another size: tell the build host. [internals.md](internals.md)
  gives 2.5 ps a step from the interleave work: this settles which is right.

### Smaller ones

- **ADC_PHASE near stock's `D0`** (stage 4): the sweep's good window; record the phase that matches stock's `D0`.
- **The ramp's 8,192nd entry** (`8B` engine 2, stage 7): `SOUR:FUNC RAMP` at 1 kHz, stock then ours, the scope on Gen
  Out: the last step as stock's.
- **NE high between accesses** (stage 1): the scope at PD7 while the screen redraws: 16.7 ns expected; at least 11 ns
  keeps the bus safe as built.
- **The trace's pen and the hidden border** (stage 6): screenshots against stock's.

## Log

Fill in as each stage runs: date, verdict, values. No unit ID, no `out/` file.

| Stage, step | Date | Result |
|---|---|---|
| 1.1 backup | 2026-12-19 | Unit: an **HDS242S** on stock V8.6.4 (record `HDS242S_1`), not the HDS25S this page assumes. PASS, `--check` complete; `fpgaflash.bin` is `1dc9e1ec…`, as the HDS25S's of 2026-11-29. Data flash: stock's FAT holds only `SYSTEM/TABLE.BIN` (below `0x47000`); `0x100000`-`0x16BFFF` old bytes in free clusters, blank from there. Read with the probe held by hand, by a resumable helper (in `out/`, `backup.py`'s files and checks) at 1 and 4 MHz. Connecting left the core halted (DHCSR `0x30003`, cause not found) and the scope switched off about 19 s later, *likely* the watchdog; feeding it between reads kept the scope on |
| 1.2 FreeHDS over SWD | 2026-12-19 | `install.bin` built at `64d6227`, PASS (written and verified). Boot log: panel type 0, calibration record accepted, data flash `C84017` ready. The scope screen repeats its status bar from about row 206, after a power cycle too: the measurement strip's dots overflow stock's frame store (8,192 runs a page), so it ends early; gone with a menu open, the meter screen is clean. A firmware fix for the build host; not expected to affect stage 1 |
| 1.3 image: balls, bus, I/O settings, sources, numbers | 2026-12-19 | **STOP**: balls and directions SAME; bus STOP (the write strobes; address and data order as traced); I/O settings, sources and numbers ASK; levels after configuration STOP. The image is stock V8's (`1dc9e1ec…`, the HDS25S's too), another build than V6.1.0. `pinmap.bin` (1.10) must not be loaded until the build host has decided; `stockgen.py` fails on this image. **Resolved the same day:** V8 is now the reference (owner) and the strobes' STOP was the tracing tool's fault; repeated with the tools at `43b1be5`: SAME on all three lines, "stock's V8 image byte for byte" |
| 1.4 status and golden copy | 2026-12-19 | As expected: flash `C84015`, stock running, primary the backup's; `keep` done, both slots stock's image |
| 1.5 JTAG | 2026-12-19 | Skipped: none on the bench |
| 1.6 fallback on golden | 2026-12-19 | **Works**: primary emptied, off and on, the screen lit and `gateware running: stock` from golden. `restore` done, both slots stock's image again |
| 1.7 prove | 2026-12-19 | Passed: stock's image written back over USB and read back whole; off and on, works as before; `proven` |
| 1.8 sweeps and checks under stock | 2026-12-19 | Firmware `64d6227`. Recorded: zero means, sweeps with open inputs, probe compensation (CH1, then CH2) and generator loopback, three screenshots. **Connection: one probe at 1X, also for the loopback (no BNC cable): use the same later.** Probe compensation 3.3-4.4 Vpp at 1 kHz where it fits. `gencheck` all passed; loopback to 1 MHz within 2 %. `stopcheck`, `singlesave_check`, `openosc_scpi_check` passed, `respcheck` ran. `viewcheck`: 17 of 18; at 50 ns/div the crossing is 1.22, 1.22 and 1.27 columns early in three runs (limit 1.0): cause open, no HDS25S figure to compare. `viewcheck` or another check left CH1 at 100 V/div instead of 10. Readouts hidden after the probe compensation sweeps (the display fault in 1.2) |
| 1.8 warmth under stock | 2026-12-19 | The chips sit under a shielding can, so no fingertip on them. The can about 15 minutes after power-on: mildly warm. Board sensor `:DEBug:PC3?` (raw counts, case open, on USB): 493 soon after power-on, 1255 six minutes later, 1590 ten minutes later, still rising. **Not a reliable proxy:** after the off and on into the loader it read 550 at 08:25:49, four minutes after 1590, while the can was still warm by touch minutes before; so it restarts with a power cycle. Compare only at equal times after power-on |
| 1.8 coil drive (pulse or level) and relay part | 2026-12-19 | **Not measured**: the owner can't probe the front end (shielding can). Owner: assume latching relays, pulsed by the board. Stock's FPGA lines are steady levels (traced, gateware-tracing.md) and ours are designed as the same levels, so ours should ask nothing of the coils that stock doesn't |
| 1.8 cold start into the loader: picture without `F8`? | 2026-12-19 | **Yes**: off, F1 held, on: the loader's screen is there; over USB `loader V26 slot A`, `key held at power-on` (it names itself HDS25S on this HDS242S) |
| 1.9 measurements (one line each) | 2026-12-19 | **None measured**: the owner can't probe the board's signals. Owner: what can't be validated is assumed good, so the traced values stand, **unconfirmed on the board**. Not confirmed by this: J14 and K12's start level, J4 and G3's polarity, T13 (1.3 found J14, K12 and T13 differ between V8 and V6.1.0), and 1.8's coil drive. The relays were heard clicking during 1.8's sweeps, so they switch; whether a coil is held stays open |
| 1.10 mapping: three runs, bus lines, clock, bus timing | 2026-12-19 | **Passed.** `pinmap.bin` (`9ad32426…`) written and checked; dark screen, as expected. Three runs, exit 0: **SAME, all 27 bus lines on the traced balls**, 0 address and 0 data errors, no notes. FPGA clock 77.44, 77.44, 77.43 MHz (oscillator 310); T7 10.000 MHz, 49 % high, every other listed ball still and low; writes at full speed arrived. Low times (ns): read NE 143.0, NOE 141.3-141.5; write NE 126.0-126.3, NWE 74.7-75.1. **Warm check skipped** (owner: no more temperature tests); the runs were over about 2 s after USB came up, then `restore` at once |
| 1.11 back to stock | 2026-12-19 | Passed: `restore`, then `reload` from the mapping gateware; `status`: stock, both slots stock's, `proven`; boot log without errors, the screen as before. `reload` itself ended with `[Errno 5] Input/Output Error` (exit 1), *likely* from the scope leaving USB to start over: the tool should take that as normal |
| Display fix (firmware `43b1be5`) | 2026-12-19 | **Fixed**: installed over USB; probe compensation on CH1, then CH2, both channels and the measurements on: one status bar, whole F-key cards, the striped strip looks right (owner, and screenshots). Host tests: none failed; the nine that need the HDS25S's dump skipped (owner accepted: only `src/ui/` differs from `64d6227`) |
| 1.12 hand-over | 2026-12-19 | In this row's commit message. Stage 1 ends here |
| 2 build: pulls, pad and read-back checks | 2026-12-19 | Bench side only: image `98f34158…`, SHA-256 as the build host gave it; `gateware.py write` at `414a8a2` took it (its proof of what the image can drive passed), written and checked. The build's own checks: 109 pads, none differ from stock's; pulls 59 down, 50 up; 170.97 MHz, +2.151 ns setup, 0.222 ns hold |
| 2 run 1 (`gw_bench.py stage2`, cold start) | 2026-12-19 | **Passed**, four SAME, exit 0: ID0 4648, ID1 4453, VERSION 8001, READY 1, STATUS 1 (PLL locked); 10,000,000 bus accesses in 2460 ms (4,065,041 a second), 0 wrong; the ADC port's count moves, raw A, B `FF 00` three times (no ADC clock in this image); golden back by itself, our image ran 5 s after USB came up. Screen back (owner) |
| 2 run 2 (the same, from another cold start) | 2026-12-19 | **Passed**, every value as in run 1. No warm check (owner). Then `restore`, off and on: stock runs, both slots stock's, boot log without errors |
| 3 build: pads, drivers, timing | 2026-12-19 | `42723010`, `113917cf…`: only the 25 panel balls and, in a read, the 16 data balls can drive; 109 pads, none differ; 132.17 MHz, +0.434 ns setup, 0.037 ns hold; 57 % of the LUTs |
| 3 the 50 ns/div edge (`viewcheck.py --edge`, stock's gateware) | 2026-12-19 | 1X probe, Gen Out to CH1. Over the trigger level the crossing spans 3.9 ns (rising) and 4.0 ns (falling) at 50 ns/div, the same at 100 ns/div, 1.7-1.9 ns at 20 ns/div; over the position it stays within 0.25 ns at 50 ns/div (mean -2.7 ns). So *likely* a trigger taken at samples (4 ns); the limit is the build host's to judge |
| 3 the panel, steps 2 to 9 | 2026-12-19 | **Passed** with firmware `+bench-g0` (built at `d3de1e8`). First run: three SAME, exit 0, BUILD 42723010, STATUS 0003, 10,000,000 accesses, 0 wrong, golden back by itself. Picture still, colours right, no flicker, at 10 % and 100 % brightness (owner). Screenshots against stock's: generator equal; the others differ only in the trace, its readings and the trigger marker in the top bar, 1 pixel further right under ours. Five cold starts and five `reload`s of ours: the picture each time (owner), each checked screenshot identical. Command to scope back: 2.3 s to golden, 3.6 s to ours with its check. MCU sensor 24.8 to 25.2 degC over 2 minutes. Shortened by the owner: step 7 ran 2 minutes, not 10. Step 8: from golden, `reload` is refused (stock's gateware can't), so ours came back by a power cycle and was then reloaded from itself. Back on stock: `restore`, off and on, both slots stock's, boot log without errors |
| 3 the buzzer and meter lines | 2026-12-19 | **Passed** with `fh_bench_top-2.bin` (`5fc45174…`), firmware `+bench-g0`. First run: three SAME, exit 0, BUILD 955A11A0, STATUS 0003, 10,000,000 accesses, 0 wrong, quiet (owner). Key beep (F1): one short beep, then silence, as under stock (owner; Key beep was off in the settings, on for the test). Meter, nothing on the jacks, three readings each: DC V 0.1, 0, 0 mV under stock and 0.1, 0.1, 0 mV under ours; ohms overload (`1E+9`) under both; no `FAILED`, IDs and STATUS unchanged, boot log without errors. So it runs and answers; its accuracy wasn't tested. Back on stock: `restore`, off and on, both slots stock's |
| 4 step 0, first image (the ADC's clocks) | 2026-12-19 | **Passed as step 0 allows, with two ASK** (exit 2): `091e34c3…`, firmware `+bench-g6`. IDs and PLL SAME, SCRATCH 50 words SAME, golden back by itself after 4 s. **Both halves stand at code 127**, 200 of 200 reads each: clipped, not the levels of undriven balls (-1 or 0). No code changed, so the clocks are not confirmed by this run; the second image has to show it. Nothing unusual seen, heard or smelt (owner). Afterwards CH2's offset read -0.2 V at 1x though 0 had been set: no fault, positions aren't stored and a start puts CH2 2 divisions down (build host). Back on stock: `restore`, both slots stock's |
| 4 step 0, second image (the front end's lines) | 2026-12-19 | **Passed**, exit 0: `f70aee16…`, firmware `+bench-g6`. Half A -2 to 1, mean -0.5; half B -56 to -54, mean -54.8; IDs, PLL and SCRATCH SAME, golden back by itself. No click recalled (owner) |
| 4 step 1, timing | 2026-12-19 | 10X probe on the compensation output, 100 mV/div, one channel a run, `--long` 3 million (owner) instead of 10. Bad phases in the sweep (stray samples), all others 0: CH1 rising 33 (940), 36 (957); CH1 falling 1 (605), 4 (279), 5 (2); CH2 rising 0 (202), 1 (8), 3 (605), 63 (1); CH2 falling 32 (164), 33 (1), 35 (230), 36 (29). CH1: SAME, both rising, window 37 to 32, 0 off at 3, 37 and 32 (and 0 in 10 million at 3, in a run cut short by the bench's own time limit). CH2: **two STOPs**. First, strays at nearly every phase: the 10X probe's overshoot, all within 30 samples after an edge where read; gone with `--guard 60`, and after trimming the probe also at the default guard of 8. Second, at the window's very end (phase 4): 292 off in 3 million, 0 at 33 and 62. **Phase 0 with both edges rising, the firmware's present value, misreads CH2.** Chosen with the build host: **phase 3, A rising, B falling**: CH2 0 off in 3 million, 0 in 504,000 each at 59 and 11 |
| 4 step 2, codes | 2026-12-19 | **SAME for both channels** at phase 3, edges 0 1, inputs open: codes -115 to 114, 230 of 230 seen, order and steps right. FE_POS moves CH1 -0.055 and CH2 -0.057 counts a step |
| 4 step 3, one channel alone | 2026-12-19 | CH2 off, 1 us/div, phase 3, edges 0 0, 30 records with the probe on each channel: even samples follow CH1 only, odd ones CH2 only (levels 81 and 82 counts apart). So with J4 and G3 low **half B still listens to CH2**; no strays beyond the square's own edges. Finding, not a fault |
| 4 steps 4, 5 | 2026-12-19 | Holds logged; their give-back lines had left the log's 2 KB, `PHAS?` and `EDGE?` read 0,0,0. MCU sensor 28.6 to 29.9 degC. Back on stock: `restore`, off and on, both slots stock's, boot log without errors |
| 5 step 0, first run | 2026-12-19 | **Passed**, exit 0: `05e20c44…`, firmware `+bench-g6`. Half A mean -0.5, half B -55.2, golden back by itself; no click at either start (owner) |
| 5 step 1, the routing | 2026-12-19 | **SAME**: CH1 alone reaches both halves, half B 4.5 ns (rising) and 3.9 ns (falling) after half A, 40 edges each, 0 strays; ADC_CLOCK 23 |
| 5 step 2, the relays | 2026-12-19 | **SAME on both channels, one click at each announced change** (owner), as under stock. Amplitudes at 200, 500, 200 mV/div: CH1 stock 0.328, 0.32, 0.328 V, ours 0.336, 0.36, 0.344; CH2 ours 0.344, 0.36, 0.344 (`relay --ch 2` under stock not run). `--now` with the group shut: at 500 mV/div stock 0.32 V, ours 2.44 V, off the screen, stock reloaded 0.32 V again: **the relay follows the level and doesn't stay by itself**. No click was heard at that start of ours; whether one came with the reload is not known. At 200 mV/div the same under both (0.328, 0.336 V), and no change with `+bench-ge` |
| 5 steps 3, 4, the front end | 2026-12-19 | Inputs open: **SAME**, zero means within 1.1 counts in every range. Compensation output, 1X: `compare` gave STOP, 5 readings on CH1 and 13 on CH2, none off by ten. Cause, the set-up: `sweep` triggers on CH1 at 0 V whatever channel has the signal, and 2.4 periods are in view, so the mean follows the phase (CH2 at 200 mV/div: 0.38 to 0.54 V; triggered on CH2, 0.463 to 0.464 V). Repeated under both gatewares with the trigger on the channel measured, at mid-signal, medians of 5: **CH2 SAME; CH1 but for 10 mV/div DC** (pk-pk 23.6, then 21.2 mV; frequency wrong under both), where a 3.3 V signal is far off the screen; 5 readings clipped, not compared. At 5 and 10 V/div the trigger didn't hold under either |
| 6 steps 1, 2 | 2026-12-19 | `singlesave_check.py` ok, `openosc_scpi_check.py` 0 failed. `respcheck.py`, stock and ours: `*IDN?` median 2.00 and 2.00 ms still, 0.87 and 0.85 redrawing (p99 6.5 and 7.1); frames 18.2 and 17.5 a second redrawing, 1.7 and 0.7 on a still screen |
| 6 steps 3 to 5, timebases and triggers | 2026-12-19 | 10X probe on CH1, 100 mV/div, level 0.15 V, triggered throughout. 5 ns to 10 ms/div, both channels and CH1 alone: 1.000 kHz in all 40, pk-pk 0.34 to 0.352 V from 50 us/div up (faster than 200 ns/div the screen holds part of the edge), the edge at the marker in all 40 screenshots, no torn record. CH1 alone 250 MS/s to 2 us/div, both 125. Rising and falling 20 of 20 each; Normal with the level outside waits; Single waits, captures once, stops. Boot and errors clean; MCU sensor 32 degC |
| 7 step 1, the generator's first run | 2026-12-19 | Release build of `3ab6c72` (`51a2b87d…`), image `05e20c44…`, nothing on Gen Out: on and off as commanded, OPEN 30 throughout, `90`/`B8` 1/0 on and 0/1 off, `56` the log's, no error; nothing unusual noticed (owner) |
| 7 step 2, off state and the relay after a load | 2026-12-19 | 1X probe, Gen Out to CH1. `reload` of ours at 1 V/div, then `genoff`: **SAME**. Off -0.013 and 0.000 V, on 2.08 Vpp at 1 kHz, so the firmware set the relay again by itself |
| 7 steps 3, 4, waveforms and levels | 2026-12-19 | `gencheck.py` all checks passed (square 3.487 V by its record). `sweep --gen-only` against `stock-gen.json`: **SAME**. Odd, not a fault: STAIRUP passes its form with a negative gain (-3.476 V) where STAIRDN's is positive, as if the two were exchanged or the fit can't tell them apart |
| 7 step 5, view and stop | 2026-12-19 | `stopcheck.py` all passed. `viewcheck.py`: **2 failed**, the crossing 1.83 columns early at 20 ns/div and 2.04 at 50 (no timebase but these over 0.55). `--edge` under ours, rising and falling over the level: 20 ns/div -1.7 to +1.7 and -2.2 to +1.7 ns; 50 ns/div -4.0 to -0.9 and -4.6 to -1.3 (means -2.7, -3.2); 100 ns/div -5.3 to -1.3 and -5.5 to -1.0. Over the position: -1.5, -3.9, -3.5 ns. At 50 ns/div stock's rising span was -3.6 to +0.2: ours lies about 1 ns earlier |
| 7 step 6, back on stock | 2026-12-19 | `restore`, off and on, both slots stock's, boot log clean. MCU sensor 25.5 degC at stage 5's start, 32 after stage 6, 36.6 at stage 7's end, on USB with ours running: cause not known, no run under stock to compare |
| After 7 step 1, the scope's own install | 2026-12-20 | Release build of `172143a` (`c5a87b2a…`), image -9 packed (`c3e6fd60…`), build BF288B40. `check-crc` match; stock's trims noted. `INST?` busy within 10 s of the trims' reading, `done` 45 s after the first poll (polled every 5 s; the proof's own time not seen apart). Golden read back: stock's. `reset flags 0x00000003:` after the update (a hand-over, so no `power`). The notices on the screen were not noted |
| After 7 step 2, the relays at a power-on | 2026-12-20 | Ours runs, FEATURES 3, `FAULt?` `ok,0`, `0D` 1E. Both channels stored at 1 V/div: **about one click** (owner: "I think 1 click"). To 200 mV/div: one click each. Off and on at 200 mV/div: **no click**, screen normal (owner). `reset flags 0x0C000003: power pin` at both power-ons |
| After 7 step 3, the zero step | 2026-12-20 | **SAME**, all ten ranges, largest reading left 0.24 counts |
| After 7 steps 4, 5, generator, view, features | 2026-12-20 | 1X probe, Gen Out to CH1. `genoff` **SAME**: off -0.014 V, on 2.04 Vpp at 1 kHz. `gencheck.py` all checks passed, STAIRUP and STAIRDN both with a positive gain (+3.489, +3.486 V). `viewcheck.py` all checks passed: the crossing +0.17 columns at 20 ns/div, +0.06 at 50, at most +0.43. `featcheck.py` **SAME**, all 51, no `?` |
| After 7 step 6, half B's trims | 2026-12-20 | **SAME**, run twice (the first run's log lines were lost). Image at 10 mV to 2 V/div: -45.5 to -49.0 dB before; after, worst -56.4 and -55.2 dB, both at 1 V/div. 5 and 10 V/div copied. Half B from half A, in 1/100 count, 10 mV to 10 V/div: -84, -86, -86, -105, -88, -95, -90, -81, -97, -98 |
| After 7 step 7, the fault recovery | 2026-12-20 | **SAME**: after the reset `ok,1`, after the lock `ok,2`, the output off at 0.000 V each time, the sine back when switched on. Picture right (owner; a screenshot agrees) |
| After 7 steps 8, 9, Gen Out while shut | 2026-12-20 | `build-ge` (`9920be79…`): +0.012 V at this unit's code 1AD4; after `reload`, **-0.037 V at the nominal 1B0B**: both **SAME**. Release build back, `genoff` **SAME** |
| After 7 step 10, back on stock | 2026-12-20 | Restore from the menu by the owner, off and on: both slots stock's. 35 s later `AUTO?` `0,-`, `INST?` idle; stock's trims **SAME**; boot log clean. The scope stays on stock's gateware with the release build |
| Session 2 steps 1, 2, install and start | 2026-12-20 | Release build of `5295176` (`cd8d99a9…`, the same as `1dc3636`'s), image -10 packed (`8f1ad918…`). `INST?` `done` 30 s after the first poll (polled every 5 s). Off and on at 1 V/div: one click (owner). Build 0C9C3320, FEATURES 31, `FAULt?` `ok,0`, golden stock's, `reset flags 0x0C000003: power pin` |
| Session 2 steps 3, 4, the scripts | 2026-12-20 | 1X probe, Gen Out to CH1. `genoff` **SAME** (off -0.020 V, on 2.12 Vpp). `gencheck.py` all checks passed. `viewcheck.py` all checks passed, the crossing at most +0.43 columns; its `WAV:VIEW? 300` median 108 ms (52.8 with -9 the same day). `featcheck.py` **SAME, all 105**. Captures a second: 7576 at 5 us/div, 1904 at 20, 544 at 100, 1000 of a 1 kHz sine. `WAV:VIEW?` a second: 215 at 5 us/div, 249 at 20 |
| Session 2 step 5, the live glitch | 2026-12-20 | **Not as the step describes it** (owner: no pulses, thick traces). Screenshots agree: a frame's captures are drawn as one lowest-to-highest span a column, filled at full brightness, so a rare pulse is a solid block from the square's level to its own, half to four divisions wide, not a line of its own. The pulses are caught: 56 of 60 pictures show one above, 54 of 60 one below. The pattern stays the same for 1 to 3 s, so it hardly flickers. The step's wording is wrong for this drawing; whether rare events should look different is open |
| Session 2 step 5, persistence and stopped zoom | 2026-12-20 | Both as described (owner; screenshots agree). Persistence: the dimmed part told from the bright sine, gone after Clear. Zoom: the crossing four divisions left, the top one right, still on Stop; back at 20 us/div the same sine, a little thinner, as only the last capture is shown then |
| Session 2 steps 6, 7, ours stays | 2026-12-20 | `FAULt?` `ok,0` at the end, output off, settings given back, `AUTO?` `1,-`. **Our gateware (-10) and the release build stay on the scope** (owner) |
| Session 3 steps 1, 2, install and load | 2026-12-20 | Nothing odd in daily use (owner). Before: `FAULt?` `ok,0`, FPGA 15 = 31, log clean; both channels set to 1X, 1 V/div. Release build of `b7ae1cfe` (`7c3ce41c…`, the same as the build host's), image -11 (`32d37370…`). `INST?` `done` 30 s after the first poll; nothing sent for 25 s; then FPGA 15 = 511, `AUTO?` `1,-`, build 60F2F534 in the log, `FAULt?` `ok,0`, golden stock's. Nobody switched off and on |
| Session 3 step 3, trigger out | 2026-12-20 | **STOP, twice, the same both times** (output off, `FAULt?` `ok,0` after). Passed: `GEN_OFFSET`'s filter 57.3 ms, 1 % overshoot; forced pulses at 1.8, 2.5 and 3.3 V both ways round, 10 to 90 % in 52 to 57 ns, 300 to 302 ns after the force, 5.000 us wide (+-2 ns), nothing below -0.02 V coming on or going off; every refusal. Marked ok, but over the expected: the idle going off rises to +0.28 V at 1.8 V (0.23 expected), +0.36 at 2.5 (0.31), +0.47 at 3.3 (0.41). **FAIL**: no pulse after the other channel's edge, on Gen Out nor on the terminal, nor the terminal's pulse either way round: no delay measured. Forced pulses at the terminal of 100, 24 and 8 ns reach +3.26, +3.24, +3.24 V. The terminal follows the generator at 1 kHz and 100 kHz (3.32 to 3.36 Vpp) but reads 100 kHz at 1, 5 and 10 MHz. Wiring confirmed by the readings. Gen Out's trigger pulse not for use |
| Session 3 steps 4, 5, generator, view, features | 2026-12-20 | `genoff` **SAME** (off -0.006 V, on 2.08 Vpp at 1 kHz). `gencheck.py` and `viewcheck.py` all checks passed; `WAV:VIEW? 300` median 3.1 ms (108 with -10). `featcheck.py` **2 of 138 FAIL**, both `CH2's, its input open` on 2-channel whole-memory records at 1 ms/div (3.60 and 3.34 div pk-pk): this session keeps CH2's probe on the terminal, so its square is read; not run again. **`TRG_GEN_DELAY = 22`** (21.86 and 22.03 clocks). Averaging noise 0.54 counts RMS at 2x, 0.32 at 32x (of 0.68), 7741 captures a second at 1 us/div. Captures a second 7519 at 5 us/div, 1904 at 20, 544 at 100; with `WAV:VIEW?` 50 at 1 ms/div, 29 at 2; its median 3.0 ms at both. `WAV:VIEW?` a second 189 at 5 us/div, 223 at 20 |
| Session 3 step 6, three scenes | 2026-12-20 | **Live glitch**: as described (owner), the square bright, the blocks dim; 5 checks passed. **Averaging**: as described (owner; screenshot: 20.4 mV pk-pk, a clean line); without averaging the owner saw a spike on one period. **Segments**: `10/10`, `4.2000ms +199.976us`; the owner's extra F3 presses changed the sweep to Normal, the segments kept; stepped by `ACQ:SEGM:IND` with screenshots: one edge in the middle each time, rising and falling in turn, the second time +199.96 to +199.98 us and +800.02 to +800.04 us (not exactly 200.000 and 800.000), `TTAG?` 4.0 to 0 ms. Show All: the chosen one bright, the others dim (owner; screenshot). Pk-pk reads 1.42 to 1.44 V with 2 V asked |
| Session 3 steps 7, 8, power-off, ours stays | 2026-12-20 | Before: `TRIG:OUTP COMP`, `FAULt?` `ok,0`. Off and on (owner): FPGA 15 = 511, `FAULt?` `ok,0`, `TRIG:OUTP?` `OFF`, `OUTP?` 0, `ACQ:MODE?` `RTIM`; CH2 1.000 kHz, 3.36 V pk-pk. Probe factors and V/div given back; `INST?` idle, `AUTO?` `1,-`. **Our gateware (-11) and the release build of `b7ae1cfe` stay on the scope** |
| Session 4 steps 1, 2, install and load | 2026-12-20 | Before: `FAULt?` `ok,0`, FPGA 15 = 511; both channels set to 1X, 1 V/div. Release build of `a6cdb627` (`618cfc22…`, 320752 bytes, the same as the build host's), image -12 (`256091ca…`). `INST?` `done` 30 s after the first poll; nothing sent for 25 s; then FPGA 15 = 511, `AUTO?` `1,-`, build 902D2604 in the log, `FAULt?` `ok,0`, golden stock's. No power cycle |
| Session 4 step 3, trigger out | 2026-12-20 | **STOP, run once** (owner: the kept records were enough). All as in session 3 up to the real trigger, the idle going off again over the printed value (+0.28, +0.36, +0.47 V). **Gen Out**: `no new record in 1 s (RECORDS 4473, ACQ_STATUS 0000)`: no trigger on CH2 while Gen Out plays the pulse. **The terminal** and **its pulse**: records came; the terminal idles high (+3.26 to +3.28 V) and is low from +0.28 to +3.68 us after the crossing (426 values, down to -0.41 V): a pulse 280 ns after the trigger, but inverted and 3.4 us wide of 1. **Inverted**: low (0.00 to +0.04 V) the whole 64 us, no pulse. The shortest-pulse lines (+3.26, +3.26, +3.24 V) only read that high idle. The terminal reads 99970 Hz at 1, 5 and 10 MHz. Records kept in `out/bench/trgout-*.csv` (not in git) |
| Session 4 step 4, Stop and the kept picture | 2026-12-20 | `featcheck.py --only live segments dim` **SAME, all 22** |
| Session 4 step 5, four scenes | 2026-12-20 | **Triangle**: 2.02 Vpp, four divisions, rising and falling alike, but **at every peak a narrow dip down to about -0.9 V** (owner: on the screen too; at 20 us/div a single line at the peak, not seen at 2 us/div), and `MEAS:FREQ?` 2005 Hz of 1000. Ramp as before, 1.0000 kHz. **Trig point**: `LEFT` puts it a tenth from the left and it stays there at 100 us/div (screenshots). **UART**: as written it doesn't trigger (`WAIT`, `UART too slow`): 2 Vpp at offset 0 idles at +1 V, the step's level, and 100 us/div holds 1.2 ms of a 9.4 ms message. With `DEC:PROT UART` first, level 0 and 1 ms/div: `F r e e H D S 20 4`, baud found 9600; `HEX` `46 72 65 65 48 44 53 20` (`34` past the edge). **MEAN**: 64K Single, `WAV:PRE?` `0,2,1024,...` (type 2 is the second field), 4096 bytes, each mean (byte - 128) x 256 of its bucket; its values only -0.78 to 0 V of the +-1 V triangle, not looked into. `ACQ:MDEP?` reads 65536 in Single, 32768 back in Auto |
| Session 4 step 6, power-off, ours stays | 2026-12-20 | Triangle, `ASC`, `LEFT` kept over off and on (owner); FPGA 15 = 511, `ok,0`, `OUTP?` 0; given back (`SIN`, `HEX`, `CENT`). Probe factors and V/div given back; `INST?` idle, `AUTO?` `1,-`, trigger out off. **Our gateware (-12) and the release build of `a6cdb627` stay on the scope** |
| Session 5 steps 1, 2, install and load | 2026-12-21 | Before: `ok,0`, 511; both channels set to 1X, 1 V/div. Release build of `5b9be2e6` (`dd096fea…`, 320920 bytes, the same as the build host's), image -13 (`65c69868…`). `INST?` `done` 30 s after the first poll; nothing sent for 25 s; then 511, `AUTO?` `1,-`, build E94588F4 in the log, `ok,0`, golden stock's |
| Session 5 step 3, trigger out | 2026-12-21 | **STOP, run once** (owner). Forced pulses as in session 4, except **the first, at 1.8 V, 1.000 us wide of 5** (the later ones 4.999 to 5.002). **The terminal now the right way round**: after a real trigger +0.00 to +3.23 V, rising 2.91 us late (10 to 90 % in 2894 ns), falling at 10.28 us of 10; inverted +3.24 to -0.04 V from 0.28 us, 28 ns, 12.665 us wide of 10. Low pulses of 100, 24, 8 ns reach -0.49 V (1.27 us wide at half), +3.19, +3.21 V. **Still FAIL**: `no new record in 1 s` for Gen Out and for the terminal's falling edge (`RECORDS` unchanged, `ACQ_STATUS 0000`, the scope TD, sweep NORM), while the scope's log shows it triggering, `trig` 342, 392, 442 a second apart. The terminal's cycle above 200 kHz not judged. No record kept (no pulse found in a record). The owner: trigger out is better measured with a second instrument than on one timebase |
| Session 5 step 4, triangle, UART, MEAN | 2026-12-21 | **Triangle clean** (owner; screenshots, also at 20 us/div on a peak): 1.000 kHz, 2.04 V pk-pk, -1.02 to +1.02 V. After `SOUR:UART 9600,"FreeHDS 5"` and `SOUR:FUNC TRI`: `SOUR:FREQ?` 1000, 999.99 Hz on the screen. **MEAN** (64K Single, `WAV:STOP 65536`): `WAV:PRE?` `0,2,1024,1,3.584e-06,...`, 4096 bytes, means -0.988 to +0.997 V, bytes 75 to 182 |
| Session 5 step 5, back, ours stays | 2026-12-21 | Sine, output off, `PEAK`, `POIN 0`, `MDEP` 32768, Auto; probe factors and V/div given back; `AUTO?` `1,-`, `ok,0`, trigger out off. **Our gateware (-13) and the release build of `5b9be2e6` stay on the scope** |
| 4 | | |
| 7 | | |
