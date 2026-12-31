# Agent guide: FreeHDS

Open-source firmware for Owon's HDS25, HDS242 and HDS272 handheld oscilloscopes with a meter (with or without the
generator, S; tested on the owner's HDS25S and an HDS242S, the others untested: `docs/models.md`; GD32F303VET6 MCU,
Anlogic EG4X20 FPGA), modelled on [OpenOSC](https://github.com/bve/OpenOSC) but independent of it. Our stage 0 sits at `0x0800C800`, the main image (`app.bin`)
at `0x0800D000` (an HDS242S with a 1 MB MCU: `0x0800D000` and `0x0800D800`), the resident loader in two 32 KB slots A and B (layout V3 since 2026-12-10, `src/layout.h`); Owon's bootloader and the unit's
calibration stay untouched. Users: `README.md`, `docs/user-guide.md`. Build, tests, tools, source layout and debugging:
[docs/development.md](docs/development.md). A clone of OpenOSC for reference is in `../../SDKs/OpenOSC` (pull it before reading). Full code reviews are
logged in [docs/reviews.md](docs/reviews.md): a new one starts at the last one's commit, and one precedes every release. The stock firmware analysis, hardware notes and SWD tools are here too
(`docs/re/`, `docs/hardware/`, `tools/re/`), and so are the BLE bridge's ESP32-C3 firmware (`bridge/`, MIT) and the update
tools `tools/oscupdate.py` and `tools/c3update.py`, the host library and everyday tools (`tools/host/`: `hds25s.py`,
`hds.py`, `oscm.py`, ...; moved from Tools-Bench 2026-12-12 so a public clone needs no private repo), and the browser flasher
(`flasher/`: USB update and first install by probe, `docs/web-flasher.md`). FreeHDS has no web panel of its own: it
works with Fyfar's OpenOSC Panel through the owner's fork of it, which accepts FreeHDS (`docs/panel.md`; our older
panel `panel/` was removed 2026-12-11). Tools-Bench `hds25s/` keeps the
measuring scripts and the power results; its `hds25s.py` and the others only forward to `tools/host/` here. Change
`tools/host/hds25s.py` together with the firmware. README and `docs/` never send readers to a private repo (owner).

## Rules

Flash and storage (no Owon firmware file exists to recover from; no plan to go back to stock, though `mcuflash.py restore-app` stays for it):

- **Never write MCU flash `0x08000000`-`0x0800C7FF` (Owon's bootloader) or `0x0807D000`-`0x0807FFFF` (upgrade flag,
  identity, calibration: the only copy)**, on the 1 MB HDS242S (`docs/models.md`) `0x08000000`-`0x0800CFFF` or `0x08080000` up, and never the data flash below `0x100000` (stock's FAT volume: its boot
  sector at `0x3F000`, FAT, root and `SYSTEM/table.bin`; stock reformats it if mounting fails)
  (owner, 2026-11-29/30). Stock's volume nominally spans the whole chip but holds 8 KB, all below `0x48000`. Everything of
  ours fits `0x0800C800`-`0x0807CFFF` (1 MB: from `0x0800D000`) and the data flash's `0x100000`-`0x7FFFFF` (clusters stock's FAT marks free; the
  owner gave `0x100000`-`0x6FFFFF` to our logs on 2026-12-03); its map is `src/dflash_layout.h`.
- **The FPGA's SPI1 flash is written only for gateware work, and only after its restore is proven** (owner, 2026-12-16;
  read-only before that): first the backup is verified, then the stock image is itself written back and verified
  (`tools/gateware.py prove`; its `write` refuses anything else before). The way back must not depend on our gateware:
  the MCU writes that flash itself, stock stays as the dual-boot golden image, and JTAG still works. All writes go through
  `fpgaflash.c`: the golden slot is only ever a copy of the primary made once, a host's image goes only to the primary and
  only while golden has the CRC the host knows, and a slot's first sector is erased first and programmed last
  (`test_fpgaflash`). Over USB or BLE, not SWD (owner, 2026-12-17: one SWD backup, then everything over USB). **The scope's own install**
  (`gwinstall.c`; owner, 2026-12-19: part of the firmware, in slow flash) does that proof itself, once per unit, before the first image
  of ours: stock's image, known by `GWI_STOCK_CRC` (which stands for the verified backup), kept in golden, written back from it and
  checked (`test_gwinstall`). The image waits in the data flash (`gwstore.c`, `DF_GW_*`), where nothing is erased unless stock's FAT
  marks its clusters free (`stockfat.c`). **What it may drive is proven by `gateware.py pack`, not by the firmware**, which takes any image
  with the right CRCs and an EG4X20's start: send only packed files. **It starts by itself** (`gwauto.c`; owner, 2026-12-19) for a stored image the firmware's map knows, under the same refusals, at most 3 times an
  image, and never against the lasting choice (Restore Stock, or a host that wrote the FPGA's flash: `gateware.py`), a mark in the data flash
  (`gws_choose`) written before the FPGA's flash is touched; one it can't read holds it back too. If nothing answers after a power-on with the
  stored image in place, it puts stock's back by itself.
- **Our gateware's pin file, `gateware/constraints/pins.adc`, is `balls.csv` with stock's settings** (owner, 2026-12-19): the
  bus and clock balls confirmed on the board (stage 1), every other ball by the trace of the unit's own image. **So an image
  may drive only the groups that have passed their bench stage and the one under test**; every other ball is an input with
  the weak pull of stock's level. `gw_build.py` writes a bitstream only for such a top (`TOPS` `stage`; never `fh_top`),
  proves from it what can drive, and `gateware.py write` proves it again. Reason: a wrong ball can drive against the ADC, the MCU
  or the configuration flash, and nothing on the bench would show it (no probing, JTAG or temperature checks). **One image
  serves stages 5 to 7** (owner, 2026-12-19): it drives every group, the later ones held at stock's levels after configuration by
  their shut lock bits (the generator's, since the image after stage 7, at stock's off: 0 V), and the firmware's `BENCH_GROUPS` still opens one group at a time. **Users get that image** (owner, 2026-12-21): every group passed its stage on an HDS242S, so `fh_bench_top`, built from a release's
  commit at a fixed seed and packed, is published as a file of that GitHub release (never in git), and the release firmware opens every group.
  The HDS25S is untested under it: the release notes and `docs/gateware.md` say so. It reaches the scope only through our MCU firmware
  (`oscupdate.py`, the browser flasher: both store it in the data flash, and `gwinstall.c` installs it); no tool writes it to the FPGA's flash for a user. The other exception, agreed by the owner on 2026-12-17: the pin mapping gateware
  (`gateware/pinmap/`, `docs/gateware-pinmap.md`), built on *likely* pins, may be made into a bitstream
  (`run.py --bitstream`, to `out/`, never in git); it drives only data balls it has found, while NE and NOE are low.
  `rtl/fh_regs.vh` and `docs/gateware-registers.md` change together.
- **Our flash writes go through `flash.c` and `flash_policy.c`; data-flash writes are decided only in `dataflash_policy.c`**
  (no chip or block erase exists; the loaders have no SPI code). The loader writes only the main image's pages and the commit
  page; the main image only the one loader slot being written, between `flash_arm_slot` calls. Never stage 0, never the slot that booted, never a slot from the loader: a failed update always leaves the loader in
  charge, and an update never touches the settings. Commit records and slot headers are erased first and programmed last. `test_flash_policy` and
  `test_dataflash` walk every page and sector.
- **Write the GD32 flash only with `tools/re/mcuflash.py` (SWD), `tools/oscupdate.py` (USB or BLE, through the loader),
  the browser flasher's updater (`flasher/src/fw/`, USB through the loader) or its SWD install (`flasher/src/swd/`,
  mcuflash ported: same session, guards and checks; `npm run check:swd`; `docs/web-flasher.md`).** The flasher is its
  own page with its own WebUSB connections and refuses a scope whose `*IDN?` isn't FreeHDS's (a genuine OpenOSC unit
  shares the USB IDs).
  Both SWD writers hold the watchdog before they halt the core (`tools/re/swd_guard.tcl`, `gd32.ts` `contact`), keep PA1 high, reset only the core (VECTRESET; never SYSRESETREQ or nRESET) and refuse any page
  outside `0x0800C800`-`0x0807CFFF` (1 MB, `mcuflash.py` alone: `0x0800D000`-`0x0807CFFF`, and to `0x0807FFFF` when it restores stock there), and to install on a model outside `MODEL_RE` (the 100 and 200 MHz boards have
  another ADC: `docs/models.md`), or on any MCU but the file's board's (device ID `0x414` with 512 KB, `0x430` with 1024 KB; the flasher's SWD install takes the first alone). Both install only with a backup of that scope (`write-app` `--no-backup` aside) and restore only a dump with its bootloader; change them together, with a test on each side (`test_swd_guard.py`, `check-swd.mts`). `write-app` takes only
  a complete V3 `install.bin` or `install-1mb.bin`, `write-stage0` rewrites only stage 0, and only where a loader slot it can start is installed, `restore-app` writes a full dump (512 KB or 1 MB); halting stock and
  erasing under it hung the algorithm and powered the scope off (2026-11-29). Never erase the loader slots or stage 0 by
  hand. Never build or publish an Owon `.upp`: Owon's bootloader erases stock first, so no backup is possible.
- **The first install needs a probe; every later one goes over USB or BLE** (owner): plan updates and recovery without SWD,
  which is kept for the first install, backups, a layout change and deep debugging. Use USB when the scope is plugged in
  (`tools/oscupdate.py --status` without `--ble` finds it), BLE otherwise (owner, 2026-12-05).
- **Stage 0 is written only over SWD; loader slots only by the main image (`loader_update.c`) or SWD.** The one exception
  was M3, the migration image that moved the owner's unit from layout V2 to V3 on 2026-12-10 (both V3 slots, then stage 0
  once); it is removed, its code kept at tag `layout-v2-migration` (`docs/install-recovery.md` section 8), as the V1
  migration's at `layout-v1-migration`. `flash_policy.c` again lets no image write stage 0. Stage 0 can't be fixed
  without a probe, so it stays tiny (no USB, no flash writes, a version tag at `+0x7F0`) and changes only with a layout
  change. Its slot judgement is `slots.c`, shared with the writer: change it only with `test_slots`. Bump `LOADER_VERSION`
  with any change to the loader's code (an equal version is never rewritten); loader-shared files are listed in
  `docs/development.md`, and a change meant to leave the loader alone must keep `loader_a.bin`/`loader_b.bin` byte-identical.
  The loader keeps `usb.c`; the main image's composite device is `usb_comp.c` (a fix to clock, attach or control-endpoint code
  goes into both). App-only behaviour in a shared file goes under `#ifdef FLASH_FOR_APP`.
- **One `app.bin`, one loader for both boards** (512 KB, and the HDS242S with 1 MB; since 2026-12-24): what differs is asked of `boardmap.c`, which alone decides, by the place of our stage 0's tag;
  never by the chip's ID, and no `#ifdef` per board (stage 0 alone is built per board). `app.bin` keeps its lead page (`lead.c`): the released tools and loaders V21-V27 take it as an image's first
  page, and it never has stage 0's tag at `0x7F0` (`mkinstall.py` checks). On a 512 KB board register writes and timing stay as they were.
- **`src/layout.h` is the single source of the flash layout**: the linker scripts and `tools/oslayout.py` read it;
  `tools/oscupdate.py`, `tools/re/mcuflash.py`, `flasher/src/fw/update.ts` and `flasher/src/swd/gd32.ts` repeat constants, and `tools/check_layout.py` (ctest `layout`) fails when they
  differ. A layout change needs a migration image (the last one: M3, V2 to V3, at tag `layout-v2-migration`) or an install over SWD.
  The main image writes loader slots only under a stage 0 tagged `STAGE0_VERSION_512K`, or `_1M`, or later (`loader_mgr_stage0_ok`):
  an older stage 0 judges other slot addresses, so writing ours would destroy the loaders it can start.
- **Settings records only grow**: existing bytes keep their place and meaning; a new field takes spare bytes whose zero means
  the default, or a new block of `settings_blocks[]` with its own check, applied through its module's setter. A block that
  fails its check takes its defaults alone; a bad core (first 48 bytes) refuses the record. Anything else needs a new
  `SETTINGS_VERSION`. A record may be up to 1024 bytes (`SLOG_MAX`), so new fields get a block of their own past byte 256: no squeezing.
  Downgrades matter back to 0.20.0 (owner, 2026-12-21), which loads what it knows of a longer record; older ones skip it. Older builds check the core and the blocks they know (0.6 refused a core field
  holding new bits, 2026-12-01). A stored list index keeps its order once released.
- **Settings are written only from `settings_poll`'s quiet moments, at power-off, or just before an FPGA reload** (`main.c`, after Auto Setup and self calibration are cancelled, as at power-off); the data-flash erase is started ahead
  and polled, never waited out in the main loop (power-off and Restore defaults wait, bounded).
- **Dumps, vendor PDFs, Owon code and Owon's FPGA bitstream stay out of git.** The original dumps (MCU flash, option bytes, both
  SPI flashes) are in Tools-Bench `hds25s/out/firmware/`: never delete or move them; tools here read copies in `out/firmware/`
  whose SHA-256 matches `docs/hardware/README.md`. Record each vendor PDF's source in `docs/vendor-docs.md`.

Startup, hand-over and hardware:

- **Set the power hold (PA1) first and feed the watchdog from the start**: the bootloader starts FWDGT (about 19 s), and the
  board switches off when PA1 drops, even on USB power.
- **Pass between stage 0, loader and main image with `handoff_jump`, never a system reset**: a reset releases PA1 and *likely*
  powers the board off before Owon's bootloader drives it again.
- **`scope_init()` writes what stock's boot writes, in its order**: `tools/scope_boot_check.py` must report 0 differences.
- **Attenuator relays switch only in `scope_hw_stock.c` `fe_gain`/`relay_pulse`, as stock does**: a pulse only when `2A` changes
  (200 mV <-> 500 mV/div), never at boot, resume or unasked, never holding `AE`/`7F` past 400 ms (they kept their
  place on the HDS25S, 2026-12-02, but follow the FPGA's line K3/C3 on the HDS242S: `docs/internals.md` "Vertical ranges"). `test_scope_vdiv` holds the sequence.
- **The meter: never select a current path unasked** (a shunt across the leads would short a voltage source; owner): boot,
  defaults and a stored current function give DC V; current needs a deliberate key or `CONF:CURR`/`CONF:MCUR`, and
  stays across a visit to another screen (volts meanwhile; owner, 2026-12-03). **U15 gets only
  stock's bytes (`00`-`03`, `06`, `EE`, started as stock: `AA`=1, 500 ms, `EE`) plus `05`** (frequency, sent once per switch);
  never `CC` (it left U15 sending odd frames until a power-off); any other byte needs the owner and a gated build. Selector
  pins follow stock's wrappers' polarity, not their argument (`meter.c`).
- **The Play/Pause light's patterns live only in `led.c`** (red, green while PB9 is low; `test_led`): no screen's pattern
  repeats the loader's 250 ms red/green alternation, which tells the owner an update is running.
- **Never send stock's factory commands** (`:SECurity`, `SERial`, `DOWNload:TXT`, `Selfcorrec`, `AUTocalibration`,
  `:INTernal`, `PRACTISE:*`): they rewrite per-unit or calibration data. Self calibration is ours (`:SYSTem:TRIM:*`): it moves
  only the position DAC and `5A`, gives every borrowed setting back on every exit (`selfcal_cancel`; `test_selfcal_hw`),
  stores nothing on failure and applies trims only with this unit's tag.
- **Keep `:DEBug:FPGA`'s write guard** (`debug_scpi.c` `write_allowed`): it refuses the relays, U15's power, the generator
  output and the panel driver, and under our gateware its reload, lock, ADC clock and front end; add a register there
  before driving it from a script.
- **Keep the hot code and its constants below `0x08040000`** (the zero-wait flash; the link asserts `_fast_end`). Constants only rarely run
  code reads may go in `COLD_RODATA`, by file (owner, 2026-12-25). Rarely run files go in `COLD_FILES`, linked after them, and may run past it (owner, 2026-12-03), as may single rarely run
  functions marked `SLOW` (`src/hot.h`, 2026-12-10); code on a data path, command tables and decoder loops stay hot.
- **Use float; double only where `docs/internals.md` "Floating point" lists it** (single-precision FPU; `-Wdouble-promotion`).

Links and shared resources:

- **USART0 (the BLE bridge) runs at the fixed `UART_LINK_BAUD` (`uart_baud.h`), received by DMA at the highest priority**
  (same constant as `bridge/main/link_baud.h`, checked by `tools/check_layout.py`; change both, update the scope first). It carries only
  replies, never unsolicited output (the bridge sleeps between commands); init it early (the bridge deep-sleeps after 1 s of
  PA9 low). XON/XOFF never appear in data: the receive path takes them out and XOFF stops our transmitter (`test_flow_link`
  checks both sides; `docs/scpi.md`). A sticky USART error flag is one event (clear STAT0 then DATA, before reading the DMA count).
- **Every SCPI command works over USART0 as over USB**; binary replies go out as `B64 <base64>` lines, which the bridge
  decodes, so a BLE host gets USB's bytes (2026-12-11). Nothing goes out from an interrupt or outside a reply.
- **Nothing is in flight on USART0 while the loader writes flash** (no flow control toward our receiver; an erase stalls the
  CPU): the loader takes `:LOADer:PUT` windows and writes only in `update.c` `sync()` and `END?`.
- **Gates on shared resources live in `res.c`** (record buffer, held screen, data flash); callers ask `res_*()`. The USB
  links, USART0 and the drive share one 512-byte reply buffer, one holder at a time. The main image keeps no whole frame:
  screens draw through `frame_send()` in 48-row bands, so a paint function runs five times a frame and must be pure
  (`docs/internals.md` "Frame path"). A screenshot holds the screen and the command links while it reads the FPGA back,
  and the next slot's erase is polled.
- **The USB drive writes nothing and never shows a mounted host a changed directory** (`usb_files.h`).

Commands, UI and code:

- **OpenOSC's command set is the only SCPI dialect** (owner): its names and reply forms, never two commands for one thing,
  our own names only where OpenOSC has none (`docs/scpi.md`). Check zoyi_gui's parser before changing a reply.
- **FreeHDS keeps its own identity and never impersonates OpenOSC** (owner, 2026-12-11): USB 1209:0002 for main image
  and loader (shared, so WebUSB's grant survives the hand-off), product string `FreeHDS`, `*IDN?`
  `FreeHDS,HDS25S,<serial>,<version>` (a 242/272 its own name, `src/model.c`, `docs/models.md`; the loader's version `loader V<n> slot X`). Fyfar's OpenOSC Panel is used through
  the owner's fork (jlpoltrack/openosc-panel, branch `hds25s-model`), which accepts FreeHDS (`docs/panel.md`).
  `SYST:CAP?` gives `MODEL=HDS25S` and `OPENOSC=<OPENOSC_LEVEL>` (`src/scpi.h`), the OpenOSC command level we answer,
  which the fork gates features on; raising it is the owner's call. Our tools, the flasher and the bridge know only
  these identities and the older FreeHDS names: no `OpenOSC,` form and no 0483:572A (owner, 2026-12-11, after loader V24
  and that day's main images briefly used them).
- **Upstream reviews arrive as PRs** from the owner's daily `upstream-pr` job (OpenOSC, and what each OpenOSC Panel release
  asks of the instrument), each adding its review
  to `docs/upstream/`: merging takes it in, closing drops it; nothing else to update (owner, 2026-12-06). Reason: the
  job keeps its own position, and PRs sharing no file merge in any order. **What to port, ask about or drop, and the
  owner's settled differences from OpenOSC, are in `docs/upstream/porting.md`**: read it before judging any upstream
  commit, and add each owner answer to its Decided table (owner, 2026-12-05).
- **Every setting has an SCPI command** (owner, 2026-12-01): a new menu row gets one (`menu_scpi.c` for menu-only ones); keys
  over `:SYSTem:KEY` only as a stopgap.
- **`src/ui/` stays hardware-free**; menus change settings only through `ui_menu_ops_t` callbacks. Pixel value 0 is the
  FPGA layer, never a UI colour. `src/ui/fonts.c` is generated by `tools/ui_fonts.py`. Check UI changes in the
  `ui_preview` PNGs before committing.
- **No GigaDevice library code** (its licence forbids open-source combination): registers go into `src/gd32f303.h`
  from the User Manual. **GPL-3.0**: copied OpenOSC files keep their notices and source commit; CMSIS Core (Apache-2.0)
  is fetched into `third_party/`, never committed.
- **Our code builds warning-free** (`-Wall -Wextra -Werror`, clang and gcc-16 for the host tests). Before
  anything but Markdown is merged into `main`, either GitHub's check passes on the pushed branch (`gh workflow run ci.yml --ref <branch>`) or
  `tools/release_check.sh` runs once here; a release always gets `release_check.sh`, with the dump (work goes on short branches from `main`;
  `gateware` was deleted after 0.21.1, owner 2026-12-21); a change confined to `flasher/` and its Pages workflow needs only
  `npm --prefix flasher ci`, `run build` and `run check` (Node 23.6 or newer), then goes to `main` at once, where the page deploys (owner,
  2026-12-21: web-only updates in minutes; the workflow runs the checks again); one confined to the meter's or the generator's files takes
  `release_check.sh --meter` or `--gen` (owner, 2026-12-26; each refuses any other change); a commit gets the
  tests that cover its change. No commit hook, on any machine (owner, 2026-12-20; before that the check ran at every commit).
- **One ARM compiler: Arm GNU Toolchain 15.3.Rel2** for releases, CI (`ci.yml` pins it) and the upstream job;
  `CMakeLists.txt` refuses another (owner, 2026-12-05). Change all three together. Reason: Ubuntu's 14.2 built a 1.5 %
  larger image, so the job's sizes didn't match the releases.
- **Versions, tags and squashed history only at a release** (owner, 2026-12-01): until then, changes collect under
  "Unreleased" in `CHANGELOG.md`. Before a release or a tag, read [docs/releasing.md](docs/releasing.md) in full.
- **Refactors keep images identical** (`tools/build_hashes.sh` on a `git archive HEAD` copy and the tree); a change that
  must alter code but not hardware behaviour passes `tools/regtrace.py old.elf new.elf`.
- **`status` is pinned at `0x20000004`** by `ld/app.ld` (the link fails if it moves); `inject_key` stays at status + `0x3C`.

BLE bridge: **before changing `bridge/` or anything the scope and the bridge share** (the UART link, flow control, replies over
BLE, identities, update order), read [bridge/AGENTS.md](bridge/AGENTS.md) in full; its rules count as much as these.

## Learnings

Lessons with scope and reason are in [docs/learnings.md](docs/learnings.md): read the entries whose scope covers the code
you change. Record new ones there, and delete those whose reason no longer holds.
