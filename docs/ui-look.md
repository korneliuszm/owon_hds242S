# UI look: closer to OpenOSC

Project started 2026-12-05 (owner): find where our screens differ from OpenOSC's, starting with the soft keys, and
work out what it takes to adopt OpenOSC's fonts and graphics. The key *behaviour* already follows OpenOSC (built
2026-11-30, [openosc-compare.md](openosc-compare.md) part 1); this is about what the screens show and how they look.
OpenOSC read at `ecfe2b0` (v0.23.17), from its code: its README screenshots date from 2026-11-24 (v0.21.10) and its
scope layout has changed since. Decisions owed by the owner are at the end.

## Hardware limits that shape the answer

| Limit | OpenOSC (ZT703S, LVGL on an RGB565 frame) | Ours |
|---|---|---|
| Colours | Any colour per pixel; fonts antialiased at 4 bpp, cards blended | Our layer is 4 bits per pixel over the FPGA's: 13 palette colours, all in use, three of them (C2, C3, C7) fixed by the FPGA; no blending (`internals.md` "UI toolkit") |
| Plot area | Drawn by the MCU, so it shrinks to fit: 164 rows between a readout row and the cards | The FPGA draws the graticule at y 19-220, fixed; cards taller than our 19-row footer cover its bottom rows (as our menus' cards already do) |
| Colour changes | No limit | Stock's FPGA *likely* run-length codes our layer, 8,192 runs a frame: past that the frame's top shows again at the bottom ([internals.md](internals.md#run-limit)) |
| Fast flash | n/a | About 24 KB free below `0x08040000` (`_fast_end` `0x08039F18`, 2026-12-05); fonts are hot constants and must fit there. Our three fonts take 8.4 KB |
| Shared files | n/a | `gfx.c`, `fonts.c` and `widgets.c` are also built into the loader: a change to them changes the loader unless the new parts are app-only |

## Soft keys

### Scope

The modes, taps and holds match already. What differs is the cards:

| | OpenOSC | Ours |
|---|---|---|
| Shape | Four two-line cards, 76 x 32 at y 208, always on screen: title (Plex 12) over value (Plex 12, a condensed 11 when it doesn't fit) | One line of four 76-px keys in the 19-row footer, values only |
| Unselected | Filled grey-blue (`#243449`), title muted, value white | Dark frame, value in the text colour |
| Selected | Filled with the colour of what it acts on (F1/F2 the selected channel, F3 the trigger source, F4 white), text in dark ink | Blue fill with an orange frame |
| F1 | `Scale CH1` / `2V 20us` (V/div and time/div: both things its arrows move); title `Next ...` while a stopped scope holds a pending scale | `1.0ms` (timebase; V/div is in the status bar) |
| F2 | `Position` / `CH1 DC x10` (channel, coupling, probe) | `+1.20ms` (trigger point as a time) |
| F3 | `Trigger` / `CH1 AUTO` (source, sweep); title by trigger type | `⨍480mV` (edge, level) |
| F4 | `Analyze` / `Display` (or XY, FFT); `Cursor` / line name; `Back` / `Zoom 4x` | `Analyze`; the cursor line when cursors are on |
| Status bar | Pill, trigger edge, source and level, frame rate or sample rate, USB, generator, record map, battery | Pill, CH1 and CH2 scale, coupling and probe, BLE, USB, generator, battery |
| Readouts | A 20-row row of two channel-tinted panels (two readouts each, REL pages) under the status bar | The measurement strip over the bottom of the grid (per-channel readouts deferred by the owner, `todo.md`) |

What aligning means here: two-line cards with OpenOSC's titles and values and its fill style; the trigger level and
edge move to the status bar, as in OpenOSC. Two things don't carry over directly:

- OpenOSC shows only the selected channel's scale (F1), the other on a footer page. We have no footer row to spare;
  we show the selected channel's only, as its cards do (owner, 2026-12-05).
- The trigger point (our F2 value) has no card in OpenOSC; its record map in the status bar shows it. We keep the
  marker over the grid (in the trigger source's colour since 2026-12-06), show the time in a toast while Left/Right move it, and since 2026-12-06 have the record
  map too (no size caption: the record's length is never a choice).

Cards 32 rows high cover the grid's bottom 13 rows (y 208-220), about half a division, so the measurement strip moves up
above them, and the scope shows the cards only for 4 s after an F-key or arrow, the values on one line under the grid
otherwise (owner, 2026-12-05).

### Meter

OpenOSC groups F1 V (DC, AC), F2 Ω / continuity / diode / capacitance, F3 A, F4 mV / temperature; each card shows its
whole group as drawn signs with the active one lit, and the selected card shows the unit. **Done** (owner, 2026-12-05):
the same groups (Hz after AC V, F4 mA from current, no temperature), each card the unit over the active function or its
group; F3 and F4-from-current are the deliberate current keys (AGENTS.md), replacing the F1/F2 hold.

### Generator

Nearly the same already: OpenOSC `Wave`, `Frequency`, `Params`, `Output` (F4 toggles); ours `Shape`, `Freq`,
`Ampl`, `Output`. Adopted: `Wave`, `Frequency`, `Amplitude` (in full), `Output`, and the card style.

### Menus

OpenOSC leaves F1-F3 inert (an empty frame, muted) and makes F4 `Back`, or `Cancel` / `Field` while editing. Ours
gives F1 `Edit` or `Open` and, in Settings and Analyze, F1-F3 jumps to rows. Keep our functions; adopt the inert style
for unused keys and `Cancel` while editing.

## Fonts and graphics

![Font study](images/font-study.png)

`tools/font_mockup.py` drew OpenOSC's own IBM Plex Sans (its generated font files) three ways over our scope preview:
1 bit (what our layer can show today), one mid shade between light text and the dark surfaces, and full antialiasing
(OpenOSC's look, which our layer can't show). The status bar and cards are redrawn; the measurement strip is still
ours, for comparison.

Findings:

- **At 12 px, 1-bit Plex looks almost the same as the antialiased original.** OpenOSC's font is generated at the
  size it is shown, so its strokes sit on whole pixels; the smoothing adds little at this size. The 72 px meter digits
  show stair steps on the curves at 1 bit, but read clearly.
- **Colour changes per row** (the FPGA's limit), worst status-bar row: ours 94, Plex at 1 bit 100, with one mid shade
  115, fully antialiased 184. 1 bit is no riskier than today; the mid shade adds about a fifth.
- **The mid shade isn't worth a palette slot**: all 13 are in use, and it helps only one pair of colours (light text
  on the dark surfaces); text on cards, pills and channel tags would stay 1 bit.
- **Flash**: Plex 12 and 14 for text and 72 px digits for the meter take about 6 KB at 1 bit in packed glyph boxes,
  11 KB in our present font format (every glyph a full cell); a 24 px face adds 3-7 KB. All of it fits the 24 KB.
- **Code**: `gfx_font_t` already has per-glyph widths, and the screens measure text with `gfx_text_w`, not with a
  fixed cell width. The work is a font generator for TrueType, a packed-box glyph format in `gfx.c` (app-only, so the
  loader keeps its fonts and bytes), and re-laying out each screen: positions are tuned to 6- and 7-pixel cells.
- **Licence**: IBM Plex Sans is under the SIL OFL 1.1, which allows embedding in our GPL firmware with its licence
  text kept. Generate from IBM's own files (OpenOSC uses the weight-500 instance), not from OpenOSC's generated C.
- **To check**: whether Plex's digits are all one width as we render them (readings that change width jitter), and the
  new screens' read-back on the scope (`:DEBug:SCReen?` against the preview) for garbled rows.

Graphics beyond the font are palette work and cheap: filled cards with a 2-px corner radius, inert cards as frames,
switches as pills, channel-tinted tags. OpenOSC's per-channel tinted readout panels would need two more palette
colours (dim yellow, dim blue), so they would be outlined, not filled.

## Plan

| # | Step | Effort | Check |
|---|---|---|---|
| 1 | Scope cards: two-line, 32 rows, OpenOSC titles and values and fill colours; trigger summary into the status bar; measurement strip above the cards | M | `ui_preview`, `ui_bands`, the user guide's key tables and `docs/keys-*.svg` |
| 2 | Same card style on the menus (inert keys, `Cancel` while editing), the generator (titles) and the meter (signs per card, active lit) | S-M | `ui_preview` |
| 3 | Text fonts at 12 and 14 px, 1 bit (planned in Plex Sans; Helvetica in the end, decision 2): generator in `tools/ui_fonts.py`, packed glyphs in an app-only file, every screen re-laid out | M-L | `ui_preview`, `test_ui`, fast-flash link assert, read-back on the scope |
| 4 | Meter digits in Plex (52 and 72 px), seven segments kept as a choice (a setting, so an SCPI command) | S-M | `ui_preview`, read-back |
| 5 | The rest of the shapes: radius, switches, tags | S | `ui_preview` |

Steps 1-2 stand alone (our present fonts) and are the soft-key alignment; 3-5 are the look. Doing 3 before 1 saves
laying out the scope twice.

## Decisions (owner, 2026-12-05) and where they stand

1. Scope cards as OpenOSC's and the trigger summary in the status bar: **done**. F1 shows the selected channel's V/div
   and the timebase (`0.5V` and `0.5s` forms where the pair is too wide); the status bar carries no channel scales,
   as OpenOSC's, and the quiet line shows the values without the titles' letters (owner, 2026-12-05). F2 drops `CH2`
   when too long; a value still too wide takes the 12 px font. The trigger point is told by its toast. Meter, generator and menus have the same cards.
2. Text at 1 bit everywhere: **done**, in Adobe's Helvetica (below). IBM Plex Sans came first, after the owner's
   review: two sizes, Regular only (12 px for titles,
   labels and the top bars, 15 px for values and rows), one font per item. Values bold (Regular drawn twice) came and
   went: hinted Medium and SemiBold gave 2 px stems beside 1 px curves, and mixed weights in a row read badly. Plex's own hints still gave 1 and 2 px stems side by side at 15 px (13 px and up);
   FreeType's auto-hinter drew every stem 1 px from 11 to 17 px. **Then replaced** (owner, 2026-12-05, after a survey of
   about 20 fonts at 1 bit, `tools/font_stems.py`): Adobe's Helvetica bitmaps from X11, hand-drawn at the pixel, so every
   stroke is 1 px and spacing is tighter (4-9 % narrower than Plex): `helvR12` 75 dpi (12 px, cap 9) and `helvR10`
   100 dpi (14 px, cap 11), Ω from the Symbol bitmap beside each, the arrows ours. Roboto (its own hints) was the
   runner-up. The meter's unit stays Plex Medium 30 px. USB, BLE and the generator are `U`, `B` and `G` pills.
3. Meter digits: **seven segments, no option** (owner, 2026-12-05, after trying Plex): Plex digits are wide (about
   0.6 of their height), so `-88.888` fills the width at about 60 rows, OpenOSC's largest reading included; seven
   segments reach about 110. The unit beside them is Plex Medium 30 px (`font_plex_unit`, 1.4 KB).
4. Fonts first, then the cards: as done.

Fast flash after all of it: 17.6 KB free (`_fast_end` `0x0803B9C8`). The Helvetica text fonts take 6.6 KB, the unit 1.4 KB (3.2 and 0.7 KB since 2026-12-25, without blank rows),
the seven segments 5.8 KB (0.8 KB since then, without repeats); the loader keeps the X11 fonts and is byte-identical.
