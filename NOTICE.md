# Notice: provenance and licences

This repository is a **modified copy (fork) of FreeHDS**, <https://github.com/jlpoltrack/FreeHDS>, by JLP, licensed
**GPL-3.0** ([LICENSE](LICENSE), unchanged from upstream). Upstream's full history is kept in this repository, so every
change is attributed in `git log`; this file is the "prominent notice" of modification that GPL-3.0 section 5(a) asks for.

## What this fork changed

- Added support for the Owon HDS242S V12 board: `src/layout.h` (`BOARD_HDS242S_V12`), the build option
  `-DFREEHDS_BOARD=HDS242S_V12`, the tools' `FREEHDS_BOARD` setting, V12 FPGA frame and deep-read handling, UI fixes.
- Added [`hds242s/`](hds242s/README.md): first-install scripts, `upp.py`, `spiread`, `v12emu.py`, notes.
- The default board (`HDS25S`) builds the same stage 0 and loaders as upstream.

New files in this fork are released under the same licence, GPL-3.0, as the rest of the repository.

## Licences in this repository (all taken over from upstream, unchanged)

| Part | Licence | Where |
|---|---|---|
| Firmware, tools, tests, docs | GPL-3.0 | [LICENSE](LICENSE) |
| `bridge/` (ESP32-C3 BLE bridge firmware) | MIT | [bridge/LICENSE](bridge/LICENSE) |
| Files of `flasher/` taken from Fyfar's OpenOSC Panel | MIT (marked in each file's first line) | [flasher/LICENSE](flasher/LICENSE) |
| UI text bitmaps (Adobe Helvetica/Symbol from X11) | Adobe/DEC permissive licence | [src/ui/COPYING-AdobeHelvetica.txt](src/ui/COPYING-AdobeHelvetica.txt) |
| Meter unit font (IBM Plex Sans) | SIL OFL 1.1 | [src/ui/OFL-IBMPlexSans.txt](src/ui/OFL-IBMPlexSans.txt) |
| X11 misc-fixed fonts | public domain | noted in `tools/ui_fonts.py` |
| ARM CMSIS Core headers | Apache-2.0, fetched at build time into `third_party/`, not committed | n/a |

OpenOSC (<https://github.com/bve/OpenOSC>, GPL-3.0) is the model for FreeHDS's UI and SCPI commands; no OpenOSC firmware
code is copied. No GigaDevice library code is used, and Owon's firmware, bootloader and FPGA bitstream are not distributed.

## Checklist for changes

- Keep `LICENSE` and the third-party licence files above; add any new third-party file's licence next to it and to this table.
- Mark a file taken from another project with its notice and source commit.
- Do not commit dumps, vendor PDFs or Owon code.
