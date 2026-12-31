# Porting from OpenOSC: what to take

Guidance for whoever reviews OpenOSC's new commits for FreeHDS: the owner's daily `upstream-pr` job, which opens
one PR per day with its review in this folder as `<date>-openosc.md` (and `<date>-panel.md` for the OpenOSC Panel,
below). Read it before sorting a commit into ported, needs the owner, deferred or dropped. AGENTS.md's rules come first; [openosc-compare.md](../openosc-compare.md) holds the full
comparison and the hardware limits.

**Keep it current:** when the owner answers a "needs your call" item, or turns down a port, add a line to
[Decided](#decided-dont-propose-again) (date, the decision, one line of reason) in the commit that answers the PR.
A report that proposes a decided item again was written without reading this file.

## Always port

- **SCPI changes**: new commands, renamed ones, reply forms, `SYST:SET` paths, `<menu>:CONT` rows. OpenOSC's command set
  is our only dialect. Where the hardware lacks the feature, take the name and give a fixed or `0` reply (as
  `generator.reference_output`), and say so in `docs/scpi.md`.
- **Fixes to logic we share**: measurement maths, decoders, meter conversions and the meter chip's frame handling,
  generator shapes, Auto Setup's search, trigger-level steps. Check first that our code has the bug: many of OpenOSC's
  fixes are to code we wrote differently (the 2026-12-05 report found four already behaving).
- **Small key behaviour on screens we share with it** (a held-arrow rate, a card's press-again cycle), when it doesn't
  touch a decision below.

## Never port

- **Their hardware**: ZT703S/ZT706S calibration (interleave, zero, ADC rates), the SPI NOR journal and FAT work, the
  ESP32's Wi-Fi and network firmware (our bridge is BLE only), LVGL and display-driver details, their FPGA.
- **Anything an AGENTS.md rule forbids**: selecting a current path unasked, new bytes to U15, relay changes outside
  `scope.c`, factory commands, a bridge that answers commands itself, settings that break the record's growth rules.
- **Translations and language rows**: our releases are English only (P4 in openosc-compare.md); Chinese may come as a build
  option from a contributor (Decided, 2026-12-30).
- **Release bookkeeping**: version bumps, changelog-only and CI-only commits.

## Ask the owner first ("needs your call")

- A new setting or menu row, or a change to what a screen shows or where.
- New notices, pop-ups or sounds.
- Anything of effort L (a week or more), or a new view (split decode, X-Y).
- Anything near the safety rules (meter current, relays, the generator's output at boot), even when upstream did it.

Say in the item how it sits beside what FreeHDS already does, and which line of Decided it touches, if any.

## Decided: don't propose again

Our deliberate differences from OpenOSC. Port around them: an upstream change to one of these is dropped, or ported
only in the parts that leave the decision standing.

| Date | Decision | Reason |
|---|---|---|
| 2026-11-30 | Probe presets 1X, 10X, 100X, 1000X only (no 20:1, 200:1) | Owner's choice; openosc-compare.md |
| 2026-11-30 | The generator's output starts off; no restore-last | Safety: nothing driven at power-on |
| 2026-12-03, 2026-12-29 | Meter trend: HOR shows and hides it (Down/Up until 2026-12-29, now the range), Left/Right set its span in its view; no CH1/CH2 trend, no key hint line | Owner's layout |
| 2026-12-03, 2026-12-30 | No bar graph on the meter screen, nor one with marks for Min, Avg and Max | Owner: U15 converts about twice a second, so a bar is no faster than the digits; the trend view shows how far a reading wandered |
| 2026-12-05 | Meter keys F1-F4: V, Res/Cap, A, mV or mA; current only from a deliberate key, never on F3 directly | Safety rule; OpenOSC's groups otherwise |
| 2026-12-05 | Meter reading in seven-segment digits only, unit in Plex; no digit-font setting | Owner: readable big view, no switch |
| 2026-12-05 | Meter cards show static group values (`DC/AC/Hz`); only the top bar names the function | Owner: cards that change with the top bar read twice |
| 2026-12-05 | Min/Avg/Max at the reading's full digits, the sample count N when it fits | Owner |
| 2026-12-05 | dBm is a setting (Off, 50 Ω, 600 Ω) shown in the meter's state row, not a line under the digits | The big view has no room under the digits |
| 2026-12-05 | Text fonts: Adobe's Helvetica bitmaps (X11) at 12 and 14 px only, every stroke 1 px; one font per item, no bold; upstream font changes not taken | Owner: no mixed fonts or stem widths, fewer sizes |
| 2026-12-05 | Units follow numbers without a space on screen (`10s`, `2.00div`, `13.0dBm`); SCPI replies keep theirs | One style on screen; replies stay OpenOSC's |
| 2026-12-05 | Scope cards show for 4 s after an F-key or arrow; otherwise one quiet line under the grid, so the grid stays whole | Owner: the bottom half division was lost |
| 2026-12-05 | F1 card shows the timebase only (V/div is in the top bar), without stock's `.0`; F3 in the menu's sweep words; F4 `Menu` | Owner: no value shown twice, no jargon (`Y-T`) |
| 2026-12-05 | **Toasts only for what the screen doesn't show** (a limit, a refusal, a result, a hint); none for a value that visibly changes. OpenOSC's adjustment pop-ups (#395, #418) are not adopted | Owner: a toast repeating a value on screen is noise |
| 2026-12-06 | Meter voltage warning defaults are OpenOSC's: 60 V DC, 30 V AC (48 V DC dropped); the panel follows the scope's own settings | Owner: one threshold for scope and panel, as upstream |
| 2026-12-06 | The bridge need not be strictly transparent: it may add what only it knows to a host's line (the BLE level for `SYST:WIRE:RSSI?`), but never answers a command itself | Owner: we own the firmware at both ends |
| 2026-12-07 | OpenOSC's diode tones are taken as Settings > Meter > Diode beep (On/Off, off by default; `SYST:DMM:CONT DIODEBEEP`) on the scope's own one-pitch beeper | Owner: PR #4's call |
| 2026-12-10 | Decoders: field buses on the scope (RS-232/485, then LIN, CAN, CAN FD); the drone protocols (MAVLink, SBUS, CRSF, DShot) and payload-heavy views (DMX beyond a look) only in the panel, from the raw record | Owner, PR #6: the hot flash has ~16 KB left, and the panel needs no flash |
| 2026-12-11 | **No OpenOSC identity**: FreeHDS keeps USB 1209:0002 and `*IDN?` `FreeHDS,HDS25S,...`, never impersonates OpenOSC; Fyfar's panel is used through the owner's fork (`jlpoltrack/openosc-panel`, branch `hds25s-model`), which takes FreeHDS; `SYST:CAP?` `OPENOSC=` gives the OpenOSC command level the fork gates on | Owner: reverted the same day's OpenOSC identity (loader V24) |
| 2026-12-12 | The panel's servo tester (0.45.0) is hidden for the HDS25S in the fork when it takes 0.45.0; the square stays at 50 %. If wanted later: 0.1 % duty on `PULS`, and the fork's card plays `PULS` | Owner, PR #8: the card sets a 50 Hz `SQU` with a 0.1 % duty; ours would play a 10 ms pulse while the panel shows 1.6 ms |
| 2026-12-12 | `OPENOSC_LEVEL` stays 0.23.7: the panel's `rcDec` rows (0.23.20: MAVLINK, SBUS, CRSF, DSHOT through `DEC:PROT`) stay hidden | Owner, PR #8: those decoders aren't built on the scope (2026-12-10) |
| 2026-12-14 | No SDI-12 or DCF77 decoder on the scope; `DEC:PROT` answers `-224` to both | Owner, the 2026-12-14 review |
| 2026-12-14 | OpenOSC's menu reorganisation (0.23.2x: Keys & tips, key guide, F-keys while browsing menus) and `meter.f2_priority` are not taken | Owner, the 2026-12-14 review: our own menus and meter keys stay |
| 2026-12-14 | The meter trend's spans stay 10 s, 1 min, 10 min, 1 h; OpenOSC's 3-24 h are not taken | Owner, the 2026-12-14 review |
| 2026-12-14 | Taken: `SOUR:FUNC TRI` as a shape of its own, in the Shape menu too, apart from the ramp's symmetry; `DEC:UART:FORM HEX\|ASC` for the screen only, `DEC:DATA?` stays hex. The fork takes panel 0.48.0 and deploys it with the FreeHDS release that has them | Owner, the 2026-12-14 review: the panel's curve tracer sends `TRI`, which 0.19.0 refuses |
| 2026-12-17 | No FFT on the scope, neither by the MCU nor in our own gateware; its items (THD, `WAV:SPEC?`, waterfall) are dropped. Replaces "to be tried" of 2026-12-05 | Owner: the panel does it, with more points than the MCU's RAM holds |
| 2026-12-16 | Taken: `WAV:POIN:MODE MEAN` (preamble type 2). Where a bucket is shorter than the mode's bytes, the next mode down is sent and the preamble says which, since our record buffer is rewritten in place | Owner, the 2026-12-16 review: little flash |
| 2026-12-16 | `WAV:TONE?` (the audio tone detector) is not taken | Owner, the 2026-12-16 review |
| 2026-12-16 | No SMBus or SWD decoder on the scope | Owner, the 2026-12-16 review |
| 2026-12-16 | Taken: the DMM 4-20 mA loop, as F4's third step in mA (DC, AC, Loop) with its rows in Settings > Meter > 4-20mA loop; `CONF:LOOP`, `FUNC?` `"LOOP"`, the `SYST:DMM:CONT LOOP*` rows. The loop isn't kept over power-off: no current unasked | Owner, the 2026-12-16 review |
| 2026-12-20 | `OPENOSC_LEVEL` stays 0.23.7 until the fork hides, feature by feature, what FreeHDS can't answer (panel 0.50-0.52: calibration gain runs, HD mean, loop, buzzer) | Owner, PR #4: a raise would show the panel features that end in errors |
| 2026-12-20 | The fork moves onto panel 0.52.1 (capability record) soon, keeping FreeHDS an HDS25S board | Owner, PR #5: work in the fork repo, not here |
| 2026-12-20 | Backlight 600 and 1800 s wait until a downgrade to 0.19.0 no longer matters | Owner, PR #5: an older build resets all settings on a choice it doesn't know |
| 2026-12-21 | Settings downgrades matter back to 0.20.0 only, so the row above can go ahead | Owner. 0.20.0 to 0.21.1 refuse a `dim` past 3 as well: keep the core's at 3 (5 min) and the real choice in a block past byte 256 |
| 2026-12-22 | Done: the fork is on panel 0.55.1, FreeHDS an adapter on its capability record (`src/caps/freehds.ts`), so `OPENOSC_LEVEL` no longer decides what the panel shows; the level stays 0.23.7 | Owner: bring the fork up to date ([panel.md](../panel.md)) |
| 2026-12-22 | OpenOSC's Recorder is not taken (a view that plots one scope or meter measurement and saves it, 0.24); `SYST:KEY HOLD+MODE` stays `-224` | Owner, PR #6: the meter's trend and log cover most of it, and the panel never sends the key. A scope measurement over hours, if ever wanted, goes into the existing log |
| 2026-12-22 | Waveform clone (a captured signal into the arbitrary generator) is not taken on the scope | Owner, PR #6: the panel's Arbitrary page makes a table from the trace on the screen |
| 2026-12-24 | The fork takes panel 0.56.0 at once and hides the decoders FreeHDS doesn't have (DMX512, the drone ones, DCF77, SDI-12, SMBus, SWD, cJTAG, I3C) | Owner, PR #9: 0.56.0 offers every protocol to every device and blames an old OpenOSC when one is refused |
| 2026-12-24 | FreeHDS stays on the fork, not on upstream's device contract (panel 0.55.2, its `COMMANDS.md`), which takes other firmware under its own identity. Look again when the contract is no longer a draft and has decoders | Owner, PR #9: it needs more `SYST:CAP?` fields and a longer `WAV:FRAM?` header, and has no decoders, arbitrary waveform, `WAV:VIEW?`, vernier or files |
| 2026-12-25 | The serial triggers are `TRIG:MODE UART` and `I2C` with `TRIG:UART:*` and `TRIG:I2C:*`, as `DEC:UART` and `DEC:I2C`; Keysight's `SBUS1` (0.24.0, 0.25.0) is gone, no alias kept | Owner: there is one bus only, and SBUS is a radio-control protocol's name in the panel |
| 2026-12-26 | Min/Avg/Max in one font at the same places in every meter function | Owner: the row shrank in mA against A |
| 2026-12-26 | The meter's current clamp (OpenOSC 9fe22c87): FreeHDS has had one since 0.22.0, which the 2026-12-26 review missed. Its `CLAMP` values and replies in amperes are OpenOSC's now; ours stay: any factor (`4` Custom, `CLAMPFACTOR`), our menu, and off at power-on | Owner, PR #13: one command set. Volts must not read as amperes after a power-off |
| 2026-12-28 | The panel's decoder log to pcapng (panel 0.58.0) is hidden in the fork when it takes 0.58 (on 0.56.0 it has none); `DEC:RES?` and `DEC:DATA?` keep their forms, `SYST:PERF?` stays `NAN` | Owner, PR #14: the log needs both replies in OpenOSC's form, which existing hosts read in ours |
| 2026-12-28 | No current probes on the scope channels: `CHAN<n>:UNIT` stays `VOLT` | Owner, PR #14: no clamp to test with, and the meter has one |
| 2026-12-28 | OpenOSC's dBm reference list (4 to 600 Ω, Custom; `DBMREF`, `DBMCUSTOM`) is not taken: Off, 50, 600 Ω stay | Owner, PR #14: they cover the common cases |
| 2026-12-28 | No platinum RTD temperature and no temperature offset (`SYST:DMM:TEMP:*`) | Owner, PR #14: the temperature function was removed 2026-12-01 |
| 2026-12-28 | Trigger holdoff stays 0 to 1 s; OpenOSC's 10 s is not taken | Owner, PR #14: a longer one changes the settings record, for no known need |
| 2026-12-28 | Taken from OpenOSC a84db4ca: the time cursors' times from the trigger, in the cursor strip's free place, so one at a time: the line the arrows move | Owner, PR #14: if it fits the strip; all four times don't fit on its row, even at three digits, which all cursor values have now |
| 2026-12-30 | Chinese may be taken as a build option, off by default, without a font pack in the data flash: CI compiles it, its contributor keeps the translations and publishes the build. Releases stay English only | Owner, issue #17: about 14 KB of flash, and a second release file and its upkeep aren't ours |
| 2026-12-30 | FreeHDS supports the scopes' original MCUs only, no swapped ones (AT32F403A, GD32F403) | Owner, issue #17 |
| 2026-12-30 | No mask or pulse tests on the scope | Owner, issue #17: they check occasional captures, so they can miss the fault looked for |
| 2026-12-30 | A Bode plot comes as a host tool first; on the scope (4 to 5 KB, *estimate*) only after that | Owner, issue #17 |

## The OpenOSC Panel (Fyfar/openosc-panel)

FreeHDS has no panel of its own since 2026-12-11 (owner): it works with Fyfar's panel through the owner's fork, which
takes FreeHDS's own identity ([panel.md](../panel.md)). The job's `panel` run reviews each upstream panel release for what it asks of the instrument
and ports the SCPI side into the firmware.

- **Port**: small or medium SCPI-only work: a query for state FreeHDS keeps, a setter for a setting it has, a reply form
  brought in line with OpenOSC's, a `SYST:CAP?` token for something it can do; the gaps panel.md lists. Update panel.md.
- **Ask the owner**: anything near the rules above, new hardware behaviour, a change to how the panel connects or to the
  Bluetooth link, a newer OpenOSC level FreeHDS would have to claim (`OPENOSC_LEVEL`, `SYST:CAP?` `OPENOSC=`), effort L.
- **Never**: the identity FreeHDS gives the panel (`*IDN?`, the USB IDs, `SYST:CAP?` `MODEL=`/`FW=`/`OPENOSC=`) unasked,
  and never OpenOSC's identity (Decided, 2026-12-11). The
  panel's UI, styling, browser-side DSP and Wi-Fi need nothing from the firmware: drop them.
- **Until 2026-12-11** the run ported panel code into our fork `panel/` (`2026-12-06-panel.md`, `2026-12-07-panel.md`).
  Its settled differences were about the fork and no longer apply: one session for all modes, its own BLE transport,
  `SYST:LOADer` blocked in its link, the `check-openhds` fake, and its reference waveforms as the scope's R1-R4
  (2026-12-07, PR #5; the scope keeps R1-R4 and `:REFerence<n>`).

## How a port must look

- One font per item, Helvetica 12 or 14 (`font_small`, `font_medium`); units without a space; nothing shown twice on one screen.
- Render the `ui_preview` PNGs and look at every screen the change touches; say so in the report. A build that only
  compiles them isn't a look.
- Settings records only grow (AGENTS.md); a new row gets an SCPI command; a menu row's card title fits its card
  (`test_menu_jump`).
- `tools/release_check.sh` passes; `loader_a.bin`/`loader_b.bin` stay byte-identical unless the change is meant for the
  loader.
- CHANGELOG under "Unreleased", the user guide and `docs/scpi.md` updated, the OpenOSC commit named in the message.
