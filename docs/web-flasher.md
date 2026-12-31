# The browser flasher

`flasher/` is one web page with the two ways FreeHDS gets onto a scope, so no Python is needed:

1. **Update over USB** through our resident loader, and our FPGA image to the running main image, which installs it by
   itself, as `tools/oscupdate.py` does ([loader-and-updates.md](loader-and-updates.md), [gateware.md](gateware.md#by-itself)).
2. **First install with a debug probe** (CMSIS-DAP over WebUSB), as `tools/re/mcuflash.py` does, with a full backup first and the
   way back to stock from it (built; backup and install tried on hardware, restore not yet: section 3). Once done, it offers our FPGA
   image over USB: the update dialog, which sends only the image (the probe writes only the MCU's flash).

Both take the latest release's files, which come with the page (section 4): nothing to download first. Picking files
stays, for builds of one's own.

Both use WebUSB: Chrome and Edge on a desktop. Built in the web panel on 2026-12-07 and moved into its own app on
2026-12-11, when our copy of the panel (`panel/`) was retired in favour of Fyfar's panel ([panel.md](panel.md)): `src/fw/` and `src/swd/` came
across unchanged (one message says "this flasher" instead of "this panel"), with their checks; the update dialog lost
only the panel link's close and reconnect.

Decided (owner, 2026-12-07):

- **No Owon `.upp` path.** Owon's bootloader erases stock before our code runs, so a probe-free install could never go
  back; the first install stays with a probe ([install-recovery.md](install-recovery.md) section 2).
- **USB only in the browser.** Bluetooth updates stay with `oscupdate.py --ble`.
- **The loader gets WinUSB descriptors** (Microsoft OS 2.0, as `usb_comp.c`), so Chrome on Windows reaches it without Zadig.

## Use

    cd flasher
    npm ci                    # once
    npm run check             # type checks (app, vite config, scripts), check:fwupdate and check:swd
    npm run build             # dist/
    npx vite preview          # http://localhost:4173 (WebUSB needs localhost or https)
    npm run release:files -- <folder> v0.21.0 public/release   # a release's files for dev and preview (section 4)

The page: a landing with **Update over USB** and **First install with a debug probe**, each opening its dialog. The
build's name in the footer is the last commit that changed `flasher/`. Vite's `base` is `./`, so one build works at
`/` and under a project page; `npm run build -- --base /FreeHDS/` gives absolute URLs.
`tools/release_check.sh` and GitHub's check (`ci.yml`) run `npm ci`, `build` and `check`.

**Hosting:** GitHub Pages (https://jlpoltrack.github.io/FreeHDS/), by `.github/workflows/flasher-pages.yml` (pushes
to `main` that touch `flasher/`, and by hand: after each release, `gh workflow run flasher-pages.yml --ref main`, as only `main` may deploy), which runs only while the repository is public
(`github.event.repository.visibility == 'public'`). It runs the checks, builds `main` with `--base /<repository name>/`,
puts the latest release's files into `dist/release/` (section 4) and deploys `flasher/dist`. Pages is set to "GitHub
Actions" in the repository's settings. No service worker: the page needs the network only to load.

**Licence:** GPL-3.0 as the repository, except the files whose first line says they come from Fyfar's OpenOSC Panel
(the check runner, `ts-resolve.mjs`, `check-asserts.mjs`, the check counter, `Btn` and `download`, the colours): MIT,
`flasher/LICENSE`.

## 1. Update over USB (built 2026-12-07)

The loader exposes only a vendor-class interface (bulk `0x81`/`0x01`, `src/usb.c`), not the main image's serial port, so
Web Serial can't follow the scope into it; WebUSB talks to the vendor interface of both (1209:0002, interface class
`0xFF`), and asks for that ID only. It refuses a main image whose `*IDN?` isn't FreeHDS's (`FreeHDS,...` or an older
FreeHDS name; never an `OpenOSC,...` form, 2026-12-11's brief one included) and takes a loader by its `*IDN?`. A
loader V24 (2026-12-11, on 0483:572A) is not found: [loader-and-updates.md](loader-and-updates.md), *Loader V24 in a
spare slot*. The same path finds a scope already in the loader (a cut-short update, F1 held at power-on).

- `src/fw/update.ts`: `oscupdate.py`'s USB sequence over an injected pipe: `*IDN?`, `:SYSTem:LOADer`, reopen,
  `:LOADer:LAYout?` and the image checks (`check_image`), `:LOADer:BEGin`, `:LOADer:DATA` lines of 112 bytes with an
  error check every 64, `:LOADer:END?`, `:LOADer:RUN`, then waits for the main image's `*IDN?`.
- `src/fw/fpga.ts` (2026-12-21): our FPGA image, packed by `tools/gateware.py pack`, to the running main image, as
  `oscupdate.py` `store_fpga` over USB. It only stores the image: the scope's firmware installs it (`gwinstall.c`,
  `gwauto.c`); nothing here writes the FPGA's flash, and no Restore, `KEEP`, `BEGin` or `INST`/`AUTO` setting is sent.
  Before anything is opened: the file's header and both CRCs (`fpga_package`), and with a firmware picked too, its
  `FPGA-MAP:<n>` against the image's VERSION (`firmware_map`, `sort_files`); the firmware then goes first. To the main
  image: `*IDN?` (the loader is refused), `:SYST:GATE:STOR?` (the same image already there: nothing sent, its install
  followed as below; `error`: a firmware that takes none), `AUTO?` (below), `INST?` while an earlier install is busy, `STOR:BEG`, `STOR:STAT?` until erased, one
  answered `:SYST:GATE:STOR:PUT? <offset>,<base64>,<CRC-32>` line of 160 bytes at a time (a damaged line or a lost
  reply is sent again from the count the scope gives), `STOR:END`, `STOR:STAT?` until `done`. Then it follows the
  scope's own install: `INST?` (percent) and `AUTO?` (what it waits for, or why it won't) every 1.5 s. From 0.21.1 the
  scope restarts with the new image as soon as its install is done (`AUTO?` "Loads once nothing is saving" meanwhile),
  so the link drops, at the last busy `INST?` or just after its `done`: the flasher closes it, opens the same scope
  again (its serial; WebUSB's grant survives) for up to 30 s (`timing.back`) and says done once its BUILD registers
  are the image's; a scope that isn't back by then gets "did not come back". 0.21.0 answers on and loads the image only
  after 10 s without a command ("Loads when the scope is idle"), so there the asking stops at `done`. `INST?` keeps the
  last install's result, maybe an older image's, so only an install seen busy counts. Before that, an image that runs
  already is told by `INFO?` (`freehds`) and its BUILD registers (`:DEBug:FPGA? 6` and `7`, reads), since `gwauto.c`
  then says nothing; one installed while nobody watched by `AUTO?`'s reload texts or "Switch off and on to finish". A
  refusal the scope keeps (another register map, three tries) ends the watch with the scope's words; the dialog's Stop
  watching leaves the scope to finish alone. "Done" means the image runs or is installed. With both files, a failure
  after the firmware ran says the firmware is done.
- **Restore Stock is respected:** storing an image with another CRC ends the scope's lasting choice of Owon's design
  ([gateware.md](gateware.md) "A lasting choice"), so before storing, `sendAll` asks `AUTO?`; a choice it reports (`0,...`,
  "Choice unreadable" included) means no image is sent: "Owon's FPGA design was chosen on the scope (Restore Stock): our
  image isn't sent". The firmware is still updated. The dialog then offers **Install our FPGA image anyway**, which
  sends the image alone (`anyway`); the same image as the one the choice was made over keeps the choice, and the
  dialog says to use the scope's menu.
- `src/fw/webusb.ts`: the pipe: open, claim the vendor interface (never set the configuration again: it would reset the
  host's drivers on the other interfaces), one read loop into a line buffer.
- `src/views/FwUpdate.tsx`: **Update to <version>**, from the release that comes with the page (section 4): its files are
  fetched and checked when the dialog opens, and the button runs `planUpdate` (`src/fw/release.ts`): `*IDN?`'s version
  against the release's, and whether the FPGA runs the release image's BUILD (as above). Only what differs is sent,
  the firmware first; a bench build (`0.21.0+bench-e6`) is not the release's firmware, and a scope in its loader gets
  everything. Nothing differs: "Up to date", nothing sent. The newer HDS242S with a 1 MB MCU takes the same `app.bin`: `update.ts` knows it by `:LOADer:LAYout?`,
  leaves out the file's lead page and refuses a file without one ([models.md](models.md#the-1-mb-boards)); the install by probe refuses that board. **Use my own files instead**: pick `app.bin`, the FPGA image,
  or both (told apart by content: the image starts `OSGW`), shown with size, CRC-32 and SHA-256, all sent. Then
  progress with what it counts, log; the install's outcome at the end. Its state lives in its own store
  (`useFwUpdate`), which the landing page opens.
- Checks: `npm run check:fwupdate` runs both, and the release's part, against a fake scope: a fake loader (the image arrives intact; refusals; a
  failed END) and the main image's store and install as `gateware_scpi.c`, `gwstore.c` and `gwauto.c` answer (a good
  image stored and installed, and no question after its end; a damaged file or another register map refused before a
  connection opens; firmware and image picked in either order, the firmware first; a transfer cut short keeps nothing
  and the next run stores it; a damaged line and a lost reply; the loader, a firmware without the store, a refused,
  failed or held install, an earlier install running, Stop watching; an image already stored, pending, refused, held
  or installed, and one the FPGA runs already; an earlier image's result still in `INST?`; another identity; from a
  fake page: `release.json` read and its malformed forms refused, a file whose SHA-256 or size isn't the release's and a
  firmware and image of different maps refused before any connection, a release without an FPGA image (the firmware
  alone), an older scope given both, then up to date with nothing but questions sent, the image alone when only it
  differs, a bench build, the loader; the fake restarts as 0.21.1 at the install's end, at the last busy `INST?` or
  the command after `done`, and comes back running the image, or never; in 0.21.0's way it answers on; Restore Stock
  keeps the image back while the firmware goes, and anyway ends the choice). The fake keeps `INST?`'s last result as `gwinstall.c` does. `tools/check_layout.py` compares
  `src/fw/update.ts`'s layout constants with `layout.h`.
- `npm run hw:fwupdate -- ../build/app.bin [fpga.bin]` runs the same code on the scope, node-usb's WebUSB standing in
  for the browser's. Not yet run with an FPGA image (2026-12-21): the transfer's speed and the install's progress over
  WebUSB are unmeasured. On the owner's unit (2026-12-07, loader V17, from the panel): 258 KB in 10.3 s, the same as
  `oscupdate.py`; the loader's flash writes set the pace, not the USB round trips (16 lines a transfer changed nothing).
- In Chrome on macOS (owner, 2026-12-07, in the panel): it claims the vendor interface while the OS holds the drive and
  the serial port. The first update asks once for WebUSB access; later ones reuse it.
- Linux needs a udev rule giving the user 1209:0002; Windows needs the loader
  descriptors (below).

## 2. Loader WinUSB descriptors (to do)

`src/usb.c`: device descriptor `bcdUSB` 0x0201, a BOS with the Microsoft OS 2.0 platform capability, and the MS OS 2.0
descriptor set for the one interface, copied from `usb_comp.c`. Bump `LOADER_VERSION`; the main image installs the new
loader into the other slot by itself. Test on Windows before release.

## 3. First install with a probe (built and tried 2026-12-07)

First install with a debug probe (SWD). For a CMSIS-DAP v2 probe (vendor-class bulk interface named "CMSIS-DAP"; the
Raspberry Pi debugprobe, 2E8A:000C, is offered first). It does what `tools/re/mcuflash.py` does with OpenOCD, in
TypeScript, with no OpenOCD and no code on the target: the debugger drives the FMC registers itself. J-Link and
ST-Link are not supported. mLRS-Web-Flasher (ST-Link only) was read for structure; none of its code is used.

- `src/swd/dap.ts`: CMSIS-DAP v2 commands over an injected transport (`DAP_Info`, `Connect`, `SWJ_Clock`,
  `SWJ_Sequence`, `SWD_Configure`, `TransferConfigure`, `Transfer`, `TransferBlock`, `WriteABORT`, `Disconnect`), up to
  the probe's packet count in flight. `DAP_ResetTarget` and `DAP_SWJ_Pins` are refused before they reach the probe:
  nRESET switches the scope off.
- `src/swd/adi.ts`: line reset and JTAG-to-SWD, DPIDR, debug power-up, AP 0 (CSW, TAR, DRW), batched memory access,
  block reads that never cross a 1 KB TAR boundary; the core's halt, register access, VECTRESET (never SYSRESETREQ).
- `src/swd/gd32.ts`: the target (device ID `0x414`, 512 KB, unit ID `0x1FFFF7E8`), backup, `check_install` (and
  `check_stage0`, `_slot_ok`, `_is_v1_install`, `_vectors_ok`, same messages; checked against `mcuflash.py` on
  `build/install.bin` and seven damaged copies), `restore-app`, and one `guard()` every erase and program address
  passes: whole halfwords or pages inside `0x0800C800`-`0x0807CFFF`. Layout constants repeated from `layout.h`
  (`tools/check_layout.py` compares them). SWD at 2 MHz (`SWD_HZ`; `mcuflash.py` stays at 500 kHz): on the owner's
  unit 1-8 MHz all read cleanly once the probe's ground was a real GND pin (2026-12-07).
- No stage-0-only write, as `mcuflash.py write-stage0` has: Install and Restore write the whole app range. So its check
  that the scope holds a loader slot the new stage 0 can start has no counterpart here: `checkInstall` wants both slots
  valid in the image that brings the stage 0, and a dump is put back as it was read, whatever its slots (a stage 0
  without a valid slot still starts an intact main image). Should such a write be added, it takes `write-stage0`'s check too.
- `src/swd/webusb.ts`: the probe chooser (2E8A:000C, or any vendor-class device, checked for a "CMSIS-DAP" interface
  after opening) and the bulk transport. `src/views/SwdInstall.tsx`: the dialog, state in its own store; it takes the
  release's `install.bin` (section 4) unless one's own is picked.

The steps, as `mcuflash.py`:

1. Wiring (the picture `src/assets/swd-wiring.jpg`, drawn by `tools/swd_wiring_image.py`, folded away once connected);
   Connect shows probe, DPIDR, unit ID and what the app range holds (stage 0's tag: FreeHDS, or likely stock). Nothing
   is halted. First the watchdog is held for a halted core (`DBGMCU_CTL` `|= 0x100`) and filled up: a probe can stop the
   core on contact (yapicoprobe, 2026-12-19), and the scope switched off 19 s later. A core found halted is started
   again, unless it stands in an unfinished write (the bootloader's entry with PRIMASK set, code in RAM, or an erased app
   range), where running it would drop the power hold: the log then says to install or restore. On another MCU, the 1 MB HDS242S's too, it is
   started again by that board's addresses (since 2026-12-28), and the install refused. Before that look, a read-protected MCU (`FMC_OBSTAT`
   `0x4002201C` bit 1) is refused by name (2026-12-28; stock V3.3.3 to V5.7.1 sets it: [models.md](models.md#stock-firmware-that-read-protects-the-mcu)): its flash can't be read, so there is no backup and no install, and taking the
   protection off erases the whole MCU with the calibration. A core the probe stopped there runs on, as with the SWD tools. Without the check such a scope, its core stopped, was taken for one in an unfinished write.
2. Backup: everything (owner, 2026-12-23; before that the MCU's flash alone was the default). First the whole 512 KB read twice and compared,
   the firmware left running, with a sidecar (unit ID, SHA-256, CRC-32, date, the 16 param bytes at `0x0807D000`, the record's model and version at
   `0x0807D83C`/`0x0807D814`, and the two bytes that name the display type, `0x0807D87C`: [re/bringup-notes.md](re/bringup-notes.md)). Install and Restore stay disabled until a backup of the connected unit was saved in this
   session; the write path reads the unit ID again and refuses another.
   Then the rest, as `tools/re/backup.py` (*not yet run on a scope*): the
   option bytes, the data flash (8 MB) and the FPGA's flash (2 MB), each read twice, saved as `<model>-<unit ID>-backup.zip` (`HDS242S-…`; `scope-…` without a readable record) with
   `backup.py`'s file names and `SHA256SUMS` (unzipped, `backup.py --check` takes the folder) and the sidecar as `backup.json`.
   The two SPI flashes hang on the MCU: watchdog held, halt, PA1 high, then `tools/re/spi_xfer.S` runs from RAM (`src/swd/spicode.ts`
   has its bytes, `src/swd/spiflash.ts` the session), sending only status, ID and read commands. It overwrites the firmware's RAM, so
   the end, a failure too, is a core-only reset: the scope starts again. If the page is closed or the probe pulled out in the
   middle, the scope stays stopped with its power held; connecting again finds that code in RAM and starts the scope. Estimated at about 5 minutes.
   **If the rest can't be read**, or there is no firmware to start again, the MCU's flash is saved alone (`<model>-<unit ID>-flash.bin` and `.json`), the page
   says why, and Install and Restore open all the same: only they repair a scope left in an unfinished write (`pageBackup`).
3. Install `install.bin` (refused unless `check_install` passes and the record names a model FreeHDS runs on, `MODEL_RE`, `models.md`): `DBGMCU_CTL` `|= 0x100` (watchdog held) and fed, halt, PA1
   high, core-only reset into a halt at the reset vector (`VC_CORERESET`, VECTRESET; the PC must be the bootloader's
   entry), PA1 high again, PRIMASK set; unlock, erase the 225 pages (watchdog fed every 16), program halfword by
   halfword with a BUSY poll after each (erased halfwords skipped; fed every 32 KB; STAT0's error bits read per packet),
   lock, read back the whole app range and compare. Only then: `VC_CORERESET` cleared, VECTRESET, halt released.
   A failure locks the FMC and leaves the core halted with PA1 high: rerun (the bootloader is untouched).
4. Restore stock: a 512 KB dump (other sizes refused) whose bootloader equals the unit's; Check shows whether the app
   range already holds it; a confirm box; then the same session as 3 with the dump's app range.

Differences from `mcuflash.py`: it verifies before the reset, not after (`mcuflash.py` resets first and compares the
dump afterwards); it releases the halt after VECTRESET, where OpenOCD resumes first (ARMv7-M defines VECTRESET only while
halted); restore's check reads without halting; the backup reads twice. The debug logic stays enabled after the run, as
OpenOCD leaves it. "This scope's backup" is the one saved in this session, known by the unit ID, and Restore needs it too;
`mcuflash.py` takes any complete one it finds, known by its record's page, asks `restore-app` for none, and has
`--no-backup`. A scope stopped in a full backup cut short is started again at contact; there the next `spiflash.py` or
`backup.py` run takes it up.

Checks: `npm run check:swd` runs all of it against a fake probe and a fake GD32 (DP/AP, the FMC's lock, erase, program
and PGERR, the debug registers, PA1, the watchdog) that throws on a write outside the app range, an erase before the
session is complete, SYSRESETREQ, nRESET or a mass erase: backup equals the flash; install changes only the app range,
in the session's order; a weak cell fails the verify and nothing runs; an erase that did nothing fails on PGERR; the
refusals (a stage 0 over another layout's slots, swapped ones or none among them); restore; contact with a running core, one the probe stopped, three unfinished writes and a read-protected MCU; the full backup, its failures, the MCU's flash alone after one and an install on it, and one cut
short (where the tools are there, its zip is unpacked by Python and `spi_xfer.S` assembled again and compared). `npm run hw:swd -- info`, `-- backup <out.bin>` and `-- full <folder>` run the reading part on a real probe (node-usb).

To test on hardware, in this order (the owner's unit, debugprobe wired as the picture):

1. `npm run hw:swd -- info`: DPIDR `0x2BA01477`, `DBGMCU_IDCODE` `0x21040414`, the unit ID of `docs/hardware`. Packet
   size and count of the debugprobe are printed, and whether the core was found running; nothing is halted.
2. `npm run hw:swd -- backup out.bin`: its SHA-256 must equal the dump's in `docs/hardware/README.md` if the unit runs
   stock, else compare it with an OpenOCD `dump_image` taken right after. Note the time (OpenOCD: 15 s per read).
3. In Chrome: the chooser, Connect, Back up (one `.zip`; step 5 checks the same reading from Node first).
4. Install `build/install.bin` on the scope already on FreeHDS (it rewrites the same app range): watch the log's PC
   line (the core-only reset), the time (estimated under a minute at 2 MHz), and that the scope starts FreeHDS.
5. `npm run hw:swd -- full <folder>`, then `python3 tools/re/backup.py --check <folder>`: complete; the FPGA's flash and the option
   bytes equal those of a `backup.py` run just before or after, and the scope starts again. With our FPGA image installed, `--check` says that
   `0xD0000`-`0x18FFFF` is not blank (stock's kept copy is there): no fault of the reading.
6. If the owner wants the round trip: Restore from the stock dump (`out/firmware/gd32f303-flash-a.bin`), check stock
   starts, then Install again. `mcuflash.py` stays the fallback for every step.

Results (owner's unit, RP2040-Zero debugprobe, CMSIS-DAP 2.0.0, 64-byte packets x 6, 2026-12-07, from the panel):

- Steps 1-4 passed. Node's backup equalled OpenOCD's `dump_image` (SHA-256 `b73defb4…`); Chrome's backup matched it;
  the core-only reset halted at the bootloader's entry `0x08000144`; 225 pages erased, 458,768 bytes written and
  verified, and the scope started FreeHDS. Restore (step 6) not yet tried.
- Every long read first broke with garbled SWD acknowledgements (ack 5, 6, NO_ACK; OpenOCD's "JUNK") at any clock and
  with the core halted: the probe's ground was GP10, an I/O pin driven low. On a real GND pin, backups passed at 1, 2,
  4 and 8 MHz; the flasher uses 2 MHz (`SWD_HZ`). The wiring step says to use the probe's GND pin.

Not yet tried from the standalone page on hardware (2026-12-11): the code is the panel's, run by the same checks.

## 4. The release's files with the page (built 2026-12-21)

Owner, 2026-12-21: no download step; it is all handled in the browser. The Pages build copies the latest GitHub
release's `app.bin`, `install.bin` and FPGA image (`freehds-fpga-*.fpga`; a release may carry none) into
`dist/release/` (`gh release download` with the workflow's token, `contents: read`), and `npm run release:files`
(`scripts/release-files.mts`) writes `release.json` beside them: tag, version (the tag without its `v`), and each file's
name, size and SHA-256. The page fetches them from its own origin (release downloads send no CORS headers), with
`cache: 'no-cache'` so a new `release.json` never meets an old cached file. `src/fw/release.ts` refuses a malformed
`release.json`, and a file whose size or SHA-256 isn't its own, before any connection; firmware and image must share a
register map (`sortFiles`). A page without `release/` (a local build) offers only the file pickers.

Not tested in CI: the workflow's download step. Tried by hand on 2026-12-21 (`gh release download` of v0.21.0, whose
hashes `release.json` matched the release notes, and of v0.19.0, which has no FPGA image: gh skips that pattern).
The dialogs were checked by type checks and the fake-scope checks only, not yet in a browser.

For `npm run dev` or `preview`, fill `public/release/` (ignored by git) from a folder holding a release's files:
`npm run release:files -- <folder> <tag> public/release` (then `npm run build` for preview).
