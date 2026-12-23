# Agent guide: FreeHDS

Open-source firmware for the Owon HDS25S handheld oscilloscope, meter and generator (GD32F303VET6 MCU, Anlogic EG4X20 FPGA),
modelled on [OpenOSC](https://github.com/bve/OpenOSC) but independent of it. Our stage 0 sits at `0x0800C800`, the main image
at `0x0800D000`, the resident loader in two 32 KB slots A and B (layout V3 since 2026-12-10, `src/layout.h`); Owon's bootloader and the unit's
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
  identity, calibration: the only copy)**, and never the data flash below `0x100000` (stock's FAT volume: its boot
  sector at `0x3F000`, FAT, root and `SYSTEM/table.bin`; stock reformats it if mounting fails)
  (owner, 2026-11-29/30). Stock's volume nominally spans the whole chip but holds 8 KB, all below `0x48000`. Everything of
  ours fits `0x0800C800`-`0x0807CFFF` and the data flash's `0x100000`-`0x7FFFFF` (clusters stock's FAT marks free; the
  owner gave `0x100000`-`0x6FFFFF` to our logs on 2026-12-03); its map is `src/dflash_layout.h`.
- **The FPGA's SPI1 flash is written only for gateware work, and only after its restore is proven** (owner, 2026-12-16;
  read-only before that): first the backup is verified (`fpgaflash.bin` against `docs/hardware/README.md`, and section 0
  of the HDS272S package against it), then the stock image is itself written back and verified. The way back must not
  depend on our gateware: stock stays as the dual-boot golden image, and JTAG still works. Plan: `docs/gateware.md`.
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
  Both SWD writers keep PA1 high, reset only the core (VECTRESET; never SYSRESETREQ or nRESET) and refuse any page
  outside `0x0800C800`-`0x0807CFFF`, and to install on a model outside `MODEL_RE` (the 100 and 200 MHz boards have
  another ADC: `docs/models.md`); change them together. `write-app` takes only
  a complete V3 `install.bin`, `write-stage0` rewrites only stage 0, `restore-app` writes a full 512 KB dump; halting stock and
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
- **`src/layout.h` is the single source of the flash layout**: the linker scripts and `tools/oslayout.py` read it;
  `tools/oscupdate.py`, `tools/re/mcuflash.py`, `flasher/src/fw/update.ts` and `flasher/src/swd/gd32.ts` repeat constants, and `tools/check_layout.py` (ctest `layout`) fails when they
  differ. A layout change needs a migration image (the last one: M3, V2 to V3, at tag `layout-v2-migration`) or an install over SWD.
  The main image writes loader slots only under a stage 0 tagged `STAGE0_VERSION` or later (`loader_mgr_stage0_ok`):
  an older stage 0 judges other slot addresses, so writing ours would destroy the loaders it can start.
- **Settings records only grow**: existing bytes keep their place and meaning; a new field takes spare bytes whose zero means
  the default, or a new block of `settings_blocks[]` with its own check, applied through its module's setter. A block that
  fails its check takes its defaults alone; a bad core (first 48 bytes) refuses the record. Anything else needs a new
  `SETTINGS_VERSION`. Keep a downgrade in mind: older builds check the core and the blocks they know (0.6 refused a core field
  holding new bits, 2026-12-01). A stored list index keeps its order once released.
- **Settings are written only from `settings_poll`'s quiet moments or at power-off**; the data-flash erase is started ahead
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
- **Attenuator relays switch only in `scope.c` `fe_gain`/`relay_pulse`, as stock does**: a pulse only when `2A` changes
  (200 mV <-> 500 mV/div), never at boot, resume or unasked, never holding `AE`/`7F` past 400 ms (latching relays, checked
  2026-12-02: `docs/internals.md` "Vertical ranges"). `test_scope_vdiv` holds the sequence.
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
  output and the panel driver; add a register there before driving it from a script.
- **Keep the hot code and every constant below `0x08040000`** (except the files in `SLOW_RODATA`, `ld/app.ld.in`) (the zero-wait flash; the link asserts `_fast_end`). Rarely
  run files go in `COLD_FILES`, linked after them, and may run past it (owner, 2026-12-03), as may single rarely run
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
  and loader (shared, so WebUSB's grant survives the hand-off), product string `FreeHDS HDS25S`, `*IDN?`
  `FreeHDS,HDS25S,<serial>,<version>` (a 242/252/272 its own name, `src/model.c`, `docs/models.md`; the loader's version `loader V<n> slot X`). Fyfar's OpenOSC Panel is used through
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
- **Our code builds warning-free** (`-Wall -Wextra -Werror`, clang and gcc-16 for the host tests); run
  `tools/release_check.sh` before every commit that changes anything but Markdown (owner, 2026-12-07: no check reads
  the `.md` files, so a commit of only those skips it).
- **One ARM compiler: Arm GNU Toolchain 15.3.Rel2** for releases, CI (`ci.yml` pins it) and the upstream job;
  `CMakeLists.txt` refuses another (owner, 2026-12-05). Change all three together. Reason: Ubuntu's 14.2 built a 1.5 %
  larger image, so the job's sizes didn't match the releases.
- **Versions and tags only at a release** (owner, 2026-12-01): changes collect under "Unreleased" in `CHANGELOG.md`. A
  release starts with a Fable review from the last one's commit, its fixes committed and logged in `docs/reviews.md` (owner,
  2026-12-04); then it bumps `VERSION` (`main.c`), tags `v<version>` and makes a GitHub release with `app.bin`, `install.bin`
  and the bridge's `ble_bridge.bin` built from the tag, their SHA-256 in the notes (the pair must match). Build them in a
  `git archive` copy, the bridge with that copy as the current directory and `IDF_PATH` set (`idf.sh` takes the firmware
  folder from the current directory and the SDK from beside the script). Other tags only mark archives (`pre-squash-*`,
  `layout-v1-migration`, `layout-v2-migration`).
  **Version format X.Y.Z from 0.15.0** (owner, 2026-12-03: one scheme across repos, as ECK and GPIB-Adapters): `VERSION`
  is `"X.Y.Z"`, tags `vX.Y.Z`, CHANGELOG headings `## X.Y.Z (date)`, GitHub release titles "FreeHDS vX.Y.Z" (as ECK's
  "ECK vX.Y.Z"). Tags v0.7-v0.14 keep their names, and tools keep accepting X.Y: units in the field report it.
- **History: one commit per release** (owner, 2026-12-04, as ECK): commit work between releases as normal commits; the
  release squashes every commit since the last tag into `FreeHDS vX.Y.Z: <summary>` (body: the squashed subjects),
  tags it (annotated, the same title) and force-pushes `main` and the tag. First `git bundle create
  backups/git-history/pre-squash-<date>.bundle --all` and a `pre-squash-<date>` tag on the old head (a second that day:
  `<date>b`; it keeps the hashes the docs quote reachable); then fix those hashes (`docs/reviews.md`).
- **Refactors keep images identical** (`tools/build_hashes.sh` on a `git archive HEAD` copy and the tree); a change that
  must alter code but not hardware behaviour passes `tools/regtrace.py old.elf new.elf`.
- **`status` is pinned at `0x20000004`** by `ld/app.ld` (the link fails if it moves); `inject_key` stays at status + `0x3C`.

BLE bridge (`bridge/`, ESP-IDF on the ESP32-C3 inside the scope; `docs/bridge-ota.md`):

- **The bridge forwards bytes both ways and adds XON/XOFF; it is not strictly transparent** (owner, 2026-12-06: we own
  both ends, so it may take part where only it knows the answer). It still never answers a command itself, so the scope
  answers every line in turn; command checks belong in the scope or the host tools. Its parts, each in a header with a
  host test: the clock sync, `:SYST:CLOC:SYNC?` sent only with no BLE host connected and its reply kept from the FIFO
  (owner, 2026-12-03; `bridge/main/clocksync.h`, `docs/bridge-ota.md` "Clock"), the BLE level appended to a host's
  `SYST:WIRE:RSSI?` line (`bridge/main/rssitag.h`, "Signal level"), the scope's `B64` lines decoded so a BLE host gets
  binary replies as USB gives them (owner, 2026-12-11: so Fyfar's OpenOSC Panel reads them as over USB; `bridge/main/b64rx.h`,
  "Binary replies"), and the reply wait (`bridge/main/replywait.h`, "Slow replies"). It forwards scope output only as a
  reply: it light-sleeps between BLE events with no UART wake, a write keeps it awake 2 s, a line the scope answers (a
  header ending in `?`) until its reply line is in, at most 10 s; with nothing owed, reply data cuts the wait to 30 ms
  after the last line end (250 ms if mid-line). So unsolicited bytes are lost.
- **XON/XOFF from its FIFO's level, never a dropped byte** (`bridge/main/flow.h`, `fifo.h`, `main.c` `flow_check`): XOFF at
  `high`, repeated every 250 ms while holding (the scope ends a pause 1 s after the last XOFF), XON at `low` and twice more;
  flow bytes only after the FIFO first passed `high`. `tests/test_flow_link.c` runs our side against these headers. The FIFO
  is allocated after BLE starts (up to 16 KB), and `uart_task` never blocks on the radio (`notify_task` does).
- **Power: advertise fast, then 152.5 ms; no LED** (owner, 2026-12-05): 20 ms for 30 s after boot or a disconnect.
  Slower than 152.5 ms stretched macOS connects (Tools-Bench `hds25s/docs/power-plan.md`). GPIO8's LED stays
  unconfigured: the C3 sits in a closed case. The 7.5-15 ms connection interval stays until the PPK2 shows what a
  slower one or peripheral latency would save.
- **One link request at a time after connecting** (251-byte packets, 2M PHY, 7.5-15 ms interval; `main.c` `link_request`):
  the link layer runs one procedure at a time, and none may be waited for or break the link.
- **Scope off means the UART line low for 1 ms, not one low sample**: a full-rate reply is low about half the time, and
  sampling put the bridge into deep sleep mid-screenshot (2026-11-30). Its counters survive: `tools/c3update.py --stats`.
- **Its identities**: the update self-test (`bridge/main/idn.h`) accepts `OWON,HDS`, `FreeHDS,HDS`, `OpenHDS,HDS`
  (the name until 2026-12-04) and `OpenScopemeter,HDS` (until 2026-12-01), never an `OpenOSC,` form (owner,
  2026-12-11); a fix to it is installed by the update that carries it.
- **Its flash layout changes only over USB** (`bridge/partitions.csv`, bootloader settings, case open): BLE updates replace the
  app only. Keep `ota_0`/`ota_1` and rollback, or the C3 inside the scope can no longer be updated. Erase as you go
  (`OTA_WITH_SEQUENTIAL_WRITES`): an up-front erase stalled the radio and dropped the link (2026-11-23).
- **Build with `tools/idf.sh bridge build` on ESP-IDF 6.1.1** (`$IDF_PATH`, else `../../SDKs/esp-idf`; pinned in the script).
  Settings live in `sdkconfig.defaults`: the generated `sdkconfig` is ignored, delete it after changing the defaults. Clear
  all wake sources before deep sleep, then arm the wanted one (an armed timer woke it in a loop, 2026-11-23). The five
  CMake "Private include directory" warnings are ESP-IDF's own; our code stays warning-free. Power it through 5V, never 3V3.
- **Deploy in order: the scope first, then the bridge** (rate, flow and identity changes): the bridge's update self-test
  talks to the scope. `tools/oscupdate.py --ble` sends nothing while the loader writes flash (windows of base64 lines, one
  reply per window), and only to a layout V3 loader with an image linked for it.

## Learnings

Lessons with scope and reason are in [docs/learnings.md](docs/learnings.md): read the entries whose scope covers the code
you change. Record new ones there, and delete those whose reason no longer holds.
