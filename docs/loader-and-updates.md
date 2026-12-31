# Installing and updating

How the firmware gets onto the scope and is updated: a first install by probe, later updates over USB or BLE, and the
small loader that makes later updates safe. The design record and the stock bootloader analysis are in
[install-recovery.md](install-recovery.md); the rules (what may be written where) are in [AGENTS.md](../AGENTS.md).

## Install and update

- **First install** (over SWD, after a full backup of the unit; debugprobe on the MCU header, scope on; wiring:
  [hardware/photos/swd-wiring.jpg](hardware/photos/swd-wiring.jpg)):
  `tools/re/mcuflash.py write-app build/install.bin`. `install.bin` holds stage 0, the main image, both loader slots
  and the commit record (layout V3); the newer HDS242S with a 1 MB MCU takes `install-1mb.bin` instead
  ([models.md](models.md#the-1-mb-boards)). Only the application area `0x0800C800`-`0x0807CFFF` (1 MB: from `0x0800D000`) is touched; the settings live in
  the data flash and survive. `mcuflash.py` refuses anything but a complete V3 `install.bin` (V1 and V2 images too), and a scope without a complete backup in `out/backup` (or `--backup PATH`; `--no-backup` goes without). Steps and
  checks: [install-recovery.md](install-recovery.md#6-as-built-2026-11-30-stage-0-two-loader-slots-loader-updated-from-the-main-image).
  The browser flasher does the same from Chrome with a CMSIS-DAP probe (First install with a debug probe;
  [web-flasher.md](web-flasher.md#3-first-install-with-a-probe-built-and-tried-2026-12-07)).
- **A unit in the first layout (V1)** is installed over SWD as above: the migration image that moved one without a probe
  was removed after it moved the owner's unit (tag `layout-v1-migration`, [install-recovery.md](install-recovery.md) section 7).
- **A unit in layout V2** (48 KB slots, loaders up to V20, stage 0 tagged 2) moves to V3 once through the migration image
  M3, which moved the owner's unit on 2026-12-10 and was then removed: build it from tag `layout-v2-migration`
  ([install-recovery.md](install-recovery.md) section 8), or install over SWD as above. Until then `oscupdate.py` and the browser flasher refuse its loader, and a V3 main image started under its stage 0
  writes no loader slot (below).
- **Updates** of the main image, and of the loader inside it, go through the loader:
  `python tools/oscupdate.py build/app.bin` over USB (about 10 s for the 258 KB image: the flash writes set the pace, 2026-12-07), or `--ble` through the
  BLE bridge (no cable; about 37 s for the 220 KB image, scope on). Settings are kept. `oscupdate.py` asks the loader
  for its layout (`:LOADer:LAYout?`) and refuses a loader that does not answer it (V6 or older), a loader of layout V2, or
  an image not linked for V3. A scope whose `*IDN?` isn't FreeHDS's gets nothing else from it.
  The browser flasher does the same over USB without Python: Update over USB (WebUSB, Chrome or Edge;
  [web-flasher.md](web-flasher.md)).
- **Loader recovery:** hold F1 at power-on to stay in the loader (Play/Pause light blinking); an update that was cut
  short leaves the loader in charge, and rerunning `oscupdate.py` (or the browser flasher's update) finishes it. A loader that boots but misbehaves:
  hold F2 at power-on to start the other slot, then update the main image.
- **Back to stock:** `tools/re/mcuflash.py restore-app <your own dump>` over SWD, from the backup made before the
  first install (Owon publishes no firmware file); a dump whose bootloader isn't the scope's is refused. A return through the loader is not built
  ([install-recovery.md](install-recovery.md#3-return-to-stock)). Never build an Owon `.upp` package: Owon's bootloader
  erases stock before our code runs, so no backup would be possible.

## Flash layout

`src/layout.h` is the one source (layout V3, 2026-12-10): the linker scripts are
preprocessed with it, `tools/mkinstall.py` reads it, and `tools/check_layout.py` compares `tools/re/mcuflash.py`,
`tools/oscupdate.py` and the browser flasher's `flasher/src/fw/update.ts` (USB updater, `LAYOUT_NUMBER` included) and
`flasher/src/swd/gd32.ts` (SWD install) with it. The addresses are the 512 KB boards'; what differs on the newer HDS242S with 1 MB follows the table.

| Range | Size | Contents |
|---|---|---|
| `0x08000000`-`0x0800C7FF` | 50 KB | Owon's bootloader: never ours |
| `0x0800C800`-`0x0800CFFF` | 2 KB | **Stage 0**, 1.3 KB of code and a version tag at `+0x7F0`: where Owon's bootloader jumps. Written only over SWD (the migration images that rewrote it once each are gone) |
| `0x0800D000`-`0x0806C7FF` | 382 KB (`APP_MAX_512K`) | **`app.bin`**: the 2 KB lead page, then the main image, linked at `0x0800D800` (336 KB in all, loaders included; its hot code and constants below `0x08040000`, the zero-wait flash) |
| `0x0806C800`-`0x080747FF` | 32 KB | **Loader slot A**: the loader image (up to 30 KB; 23 KB now), then its header page (`0x08074000`) |
| `0x08074800`-`0x0807C7FF` | 32 KB | **Loader slot B** (header page `0x0807C000`) |
| `0x0807C800`-`0x0807CFFF` | 2 KB | Commit record of the main image |
| `0x0807D000`-`0x0807FFFF` | 12 KB | Owon's per-unit pages: never ours |

**On the 1 MB board** ([models.md](models.md#the-1-mb-boards)) Owon's bootloader reaches to `0x0800CFFF`, stage 0 has the page at `0x0800D000`, and the main image follows at `0x0800D800`
without the lead page (380 KB, `APP_MAX_1M`); its commit record covers the image alone. Slots and commit page are the same. Owon's pages are at `0x080FC000`. `src/boardmap.c`
tells the loader and the main image which board it is, by the place of stage 0's tag.

**The lead page** (`src/lead.c`, 2 KB, `FF` where nothing is said): the image's initial stack and reset handler, so that a loader starts it as it starts any image (`reset_handler` sets
VTOR to the image's own table); at `0x10` `struct lead_tag` (magic `OSLP`, version 1, the image's address), by which the tools know a file for both boards. It never has stage 0's tag at
`0x7F0` (`mkinstall.py` checks that in every build). The image carries `struct app_tag` (magic `OSAT`, its address) at its own offset `0x100`. A loader refuses an image tagged for another address
("an image for another board"), and on the 1 MB board one without a tag; images up to 0.24 have none and run on the 512 KB boards as before.

The settings are not in this flash any more: they live in the SPI data flash's ring (layout V1 kept them in two pages at
`0x0807B800`, inside slot B since V2). Layout V2, of the loaders V7 to V20 (2026-11-30 to 2026-12-10): the same but
48 KB slots, A' `0x08064800` (header `0x08070000`) and B' `0x08070800` (header `0x0807C000`), the main image up to
350 KB, stage 0 tagged 2; a V2 unit moves to V3 through the migration image M3 (`:SYSTem:LAYout:MIGRate...`), removed
after it moved the owner's unit (tag `layout-v2-migration`, `install-recovery.md` section 8, `plan-layout-v3.md`). Layout V1, of every loader up to V6: stage 0, slot A `0x0800D000`, slot B `0x08019000`, the
main image `0x08025000`-`0x0807B7FF`, the settings, the commit record.

## Stage 0

`src/stage0/stage0.c`, `src/slots.c`. Stage 0 has no USB and writes no flash; it changes only with a layout change, over
SWD (`mcuflash.py write-stage0`, which refuses a scope without a loader slot this stage 0 can start, before it erases
anything: use `write-app` there). It disables interrupts,
sets the power hold (PA1) and feeds the watchdog, then judges both loader slots: a slot is valid when its header page
has the magic, a check word, a version of 1 or more, a length that fits, the CRC-32 of the image matches, the image's
vector table points inside the slot, and the loader tag at image offset `0x100` (magic and version) matches the
header's version. The valid slot with the higher version starts, A on a tie. With F2 held at power-on (the key between
PC2 and PE1) it starts the *other* valid slot instead: the way back from a loader that boots but misbehaves (the older
slot still holds the previous loader). With neither slot valid it starts the main image if its commit record is
intact (which then writes the slots again); with nothing valid it holds the power on and blinks the Play/Pause light
fast until the power key has been held about a second. The mailbox and RAM above the stacks are left alone, so
`:SYSTem:LOADer` (the main image jumps to stage 0 with the mailbox set) and F1 at power-on reach the loader. Slot
header (`struct slot_header`): magic, version, length, CRC-32, check word, in the slot's last page, erased first and
programmed last by every slot write. The slots lie in the slow flash (beyond `0x08040000`), so the scan at every boot
reads 2 x 29 KB at its speed: 10.2 ms, measured by the migration image (2026-11-30). The version tag
(`struct stage0_tag`, magic `OSS0`, version 3: the layout it serves) lets the tools tell a page of this build from an
old one; the first build has none and counts as version 1. The 1 MB board's (`stage0-1mb.bin`, the same source with `STAGE0_1M`) is tagged 4. The main image writes loader slots only under a stage 0 tagged
`STAGE0_VERSION_512K` (3) or `STAGE0_VERSION_1M` (4) or later (`loader_mgr_stage0_ok`): an older stage 0 judges other slot addresses, so the new slots would
overwrite the loaders it starts and leave it none.

## The resident loader

`src/loader/`, about 23 KB of the slot's 30 KB (`-Os` since V18, which made the 32 KB slots of layout V3 possible); linked once per slot (`loader_a.bin`, `loader_b.bin`, same code and
version), in the slow flash. One pair serves both boards. It starts the main image at `0x0800D000` (1 MB: `0x0800D800`) only when the commit record at `0x0807C800` is valid and the
image's CRC-32 and vector table check out (about 30 ms); otherwise, when F1 is held at power-on, or when the main
image asked for it (`:SYSTem:LOADer`, through a RAM mailbox at `0x2000FFF0`), it stays: Play/Pause light blinking,
listening on USB (1209:0002 as the main image, product string `FreeHDS`; V24 alone used OpenOSC's 0483:572A,
reverted by V25: see *Loader V24 in a spare slot* below) and on USART0 (the internal header, where the BLE bridge sits), and showing its screen (FPGA and LCD
brought up only then, up to 0.6 s after the stay is decided). The screen says why the loader stayed and how to leave it
(F1 starts an intact image, the power key held switches off), shows its version (`V28` now) in a corner, and during an
update shows the progress box with the bytes received and the announced length. The power key does nothing while an
update is receiving; since V11 a job with no update line for 30 s ends as failed ("no data for 30 s"), so a stalled host
(BLE out of range, a laptop asleep) can't keep the scope on until the cell is empty (review C1). It draws only between bytes
(development.md, "The loader draws only between bytes"). *Not yet verified on the scope: the backlight and panel coming up
in the loader (`lcd_init` as the main image).* A command line gets its reply on the link it came in on. `*IDN?` ends in
`loader V<version> slot <A|B>` (`FreeHDS,HDS25S,<serial>,loader V<version> slot <A|B>`), with the integer `LOADER_VERSION` (also in the slot header and the image's tag).

| Loader command | Does |
|---|---|
| `:LOADer:BEGin <length>,<crc32 hex>` | Erases the commit record first, so a cut-short update leaves the loader in charge |
| `:LOADer:DATA <offset>,<hex>` | (USB) Bytes in order, at most 120 a line; each full 2 KB page is erased, programmed and compared. A bad or out-of-order line fails the job |
| `:LOADer:DATA? <offset>,<hex>,<crc32 hex>` | (UART, one line at a time; since the first loader with UART) The same with the line's own CRC-32; replies with the bytes received in order. A damaged, repeated or early line changes nothing, so the host resends from that count |
| `:LOADer:PUT <offset>,<base64>,<crc32 hex>` | (UART window; since the windowed loader) At most 171 bytes a line as unpadded base64 (a 254-character line), no reply and no flash write: a whole, in-order line goes into the 8 KB RAM window, anything else is ignored |
| `:LOADer:PUT? <offset>,<base64>,<crc32 hex>` | The same line as `PUT`, then erases, programs and compares every complete page of the window, and replies with the bytes received in order. Without parameters it only does the second part (a host whose reply was lost asks this) |
| `:LOADer:WINdow?` | `<window bytes>,<most bytes in a PUT line>` (`8192,171`); an older loader answers `error`, which tells the host to use `DATA?` |
| `:LOADer:LAYout?` | (V7 and later) `<main image base, 8 hex digits>,<most bytes>,<layout number>,<1 in a rehearsal else 0>`: `0800D000,391168,3,0` (V21 on; on the 1 MB board `0800D800,389120,3,0`, V28 on; `0800D000,358400,2,0` from V7 to V20, layout V2). An older loader (layout V1) answers `error`, and `oscupdate.py` refuses it |
| `:LOADer:END?` | Last page, CRC over the flash, vector and tag check, then the commit record: `OK`, or `error` |
| `:LOADer:RUN` | Starts the committed image (refused without one) |
| `:LOADer:STATus?` | `IDLE`/`RECEIVING`/`DONE`/`FAILED,<received>,<length>,"<reason>"` |

Loaders before the slot design were numbered 0.1 (USB only), 0.2 (`DATA?` over UART) and 0.3 (`PUT`/`WINdow?`); the
versions since are integers (4 was the first, 7 now), and all have every command above (`LAYout?` since 7). The loader
can't write any loader slot, stage 0, the bootloader, the settings or the per-unit pages (its `flash.c` takes only
`0x0800D000`-`0x0806C7FF`, on the 1 MB board from `0x0800D800`, and the commit page `0x0807C800`); an `app.bin` may be at most 382 KB
(391,168 bytes) on either board.
**Rehearsal** (V7): with mailbox `LOAT` (set only by the removed migration image) the loader answers `LAYout?` with the
last field 1, shows "rehearsal: nothing is written", and takes an image through the real line protocol with every CRC
and count checked while it erases and programs nothing, never touches the commit page and refuses `:LOADer:RUN`. A
power cycle ends it; `oscupdate.py` refuses such a loader. Control
passes between stage 0, loader and main image by a jump with USB detached, never a system reset: that returns PA1 (power
hold) to an input.

## Updating the loader from the main image

`src/loader_mgr.c`, `src/loader_update.c`, hardware-free and host-tested with a power cut at every step. The main image
carries the loader as built for slot A, and slot B's link as a patch on it (the two differ in about 400 bytes of absolute
addresses: `tools/mkslots.py` turns `loader_a.bin`/`loader_b.bin` into `loader_blobs.c` and refuses a patch that does
not rebuild B; the version comes from the image's own tag). A slot B write rebuilds the image 256 bytes at a time
(`loader_update.c`), so it programs in 256-byte calls instead of one per page; the CRC and the read-back are the same.
Rules:

- *Only under a stage 0 of this layout* (its tag `STAGE0_VERSION_512K` or `_1M`, by board, or later): otherwise nothing is written, `SLOTs?`
  says `STAGE0`, `:SYSTem:LOADer:UPDate` is refused (`-200`), and `:SYSTem:LOADer` still jumps to stage 0, which
  judges its own slots (or starts this image again).
- *When:* about 5 s after boot, at a quiet moment (no key down, no USB reply going out, no power box, not about to jump
  to the loader), once per boot; or on `:SYSTem:LOADer:UPDate` at the next quiet moment. A toast ("Updating loader")
  comes first. Only with the cell at 3750 mV or more, or a USB host configured (else the status says `BATTERY`, and the
  command asks again). The write is synchronous (about 1-2 s, 12 s worst), so the power key, auto off and the
  low-battery off all wait for it; the watchdog is fed between pages. Verified on the scope: slot B written in 0.4 s
  at boot.
- *What:* the slot whose loader did **not** start this boot is written (A when neither boots) when the embedded
  loader's version is higher than the higher valid slot's, or equal with the other slot invalid (restores the spare;
  when neither slot booted, A and then B). Since V11 the loader tells the main image its slot in the mailbox
  (`LDRA`/`LDRB`), so after a rollback boot (F2) through the older slot the next loader goes over the newer, bad one
  and the loader that works stays (review C9); after an older loader (no word) the slot that is not active is written. A lower version is never written (no downgrade); the same version with both slots valid
  is left alone, so bump `LOADER_VERSION` (`layout.h`, or `-DLOADER_VERSION=n`) with every loader change. A blob that is
  not a loader for its slots (wrong link, no tag, versions differ) is never written.
- *How:* the target's header page is erased first (the slot is invalid from then on), then each image page is erased
  and programmed (compared), the whole image is read back against its CRC-32, and the header is programmed last. A
  power cut or a failed erase at any point leaves the other slot as it was, so a loader that stage 0 can start always
  exists; the next boot's update (or a rerun of the command) completes it.
- *Rollback:* the previous loader stays in the other slot until the next update overwrites it. Hold F2 at power-on to
  start it. Then update the main image over USB: a main image carrying a fixed loader with a higher version writes it
  over the bad slot (with a V11 or later loader in the good slot; an older one passes no word, and the good slot would
  be overwritten: install the fix over SWD then).
- *Loader V24 in a spare slot* (2026-12-11): V24 alone answered on OpenOSC's USB IDs 0483:572A, which our tools and
  the flasher no longer look for (owner). A unit updated to V25 kept V24 in its spare slot (the owner's: slot B), since
  only a loader above the booting one's version is written. V26 changes no code and exists to replace it: one update
  to a V26 image writes the spare, and `:SYSTem:LOADer:SLOTs?` then shows 26 and 25. Until then, should a V24 spare
  start (F2, or the V25 slot going bad), no tool finds it on USB: update over BLE (the bridge and `oscupdate.py --ble`
  take V24's `FreeHDS,HDS25S,<serial>,loader V24 slot B`; layout V3) or install over SWD.

| Main-image command | Does |
|---|---|
| `:SYSTem:LOADer` | Jumps to stage 0 with the mailbox set: the loader stays (no reply) |
| `:SYSTem:LOADer:UPDate` | Asks for the update check at the next quiet moment (no reply) |
| `:SYSTem:LOADer:SLOTs?` | `<A\|B\|NONE booting>,<version A>,<version B>,<this image's loader version>,<CURRENT\|NEEDED\|BADBLOB\|STAGE0>,<last write NONE\|DONE\|FAILED\|CUT\|BATTERY>,<A\|B\|? whose loader started this boot>` (a version of 0: slot not valid; `?`: a loader before V11) |
| `:DEBug:LOADer:CUT <n>` | The next slot write stops after n flash operations (1-100; a 3000-byte loader takes 6: header erase, per page an erase and a program, the header), as a power cut would; the slot stays invalid, `SLOTs?` says `CUT` |

## Updates over BLE

`tools/oscupdate.py --ble`: `:SYSTem:LOADer` on USART0 (no reply, as over USB) makes the main image jump with
mailbox `LOAU` instead of `LOAD`; the loader then names the link in its status reason. USART0 has no flow control and
a page erase stalls the CPU (vectors in flash, 45 ms typical, 800 ms worst, and 2 KB programmed after it), so bytes
arriving then are lost. Hence the host sends nothing while the loader writes flash: a window of lines goes out back to
back, only the last (`PUT?`) is answered, and only then (when the whole window has arrived) are its complete pages
written. Set commands go in one line with a query (`:LOADer:BEGin ...;:SYSTem:ERRor?`). The line receiver
(`line_rx.c`) keeps up to 31 waiting lines in the loader (32 slots, a whole window; 3 until V15, which at 1.5 Mbaud
lost a line in about one update of two), 3 in the main image, and the main loop drains it at once; a line that arrives
with the ring full, or after a receive error, is dropped whole (`-363` in the error queue), and the count in the next
reply makes the host resend from there. Replies end in `\r\n`, as stock's UART. The command logic and the line receiver
are hardware-free and host-tested (`tests/test_update.c`: base64, windows with lost, damaged and byte-lost lines, lost
replies, a slow loader).

**Measured on the scope** (`oscupdate.py --ble`, 2026-11-30, case closed): the line is 254 characters, the most
`SCPI_LINE_MAX` (256) takes with its header and CRC; base64 gives 171 bytes of it. The window is a multiple of the 2 KB
page and at most the 8 KB RAM buffer; the host default is 4 KB (2 pages): the bridge light-sleeps 2 s after the last
write unless the reply has started, and a worst-case erase plus program is about 0.85 s a page, so two pages stay
inside it (since 2026-12-11 a bridge stays awake for a `PUT?` line's reply up to 10 s: `docs/bridge-ota.md` "Slow replies"). The bridge paces the host through the radio's own flow control (the 244-byte writes block until the bytes
are out of the UART). 140,924 bytes took 23.9, 23.8 and 23.8 s in 4 KB windows (5.9 kB/s, 0 resent), so the 220 KB
image takes about 37 s; over USB the same image takes 4.2 s. The UART alone is the floor (255 characters a line at
115200 baud, 18.3 s of the 24 s; flash about 3 s, acks 35 ms each). The link is 460800 baud since loader V9 (below): the lines then take 6 s.
A BLE update killed at 14 s and
11 s left the scope in the loader (`RECEIVING,<n>,140924`), and a rerun over BLE, and one over USB, each finished it.

Loader V10 (2026-11-30): XON and XOFF bytes from the bridge are taken out of the received stream (`uart_rx.c`) and USART0's framing,
noise and overrun flags are counted once per event instead of at every poll (`docs/scpi.md` "Flow control"); the loader itself never
pauses (its replies are at most 130 bytes, each only after a host command). V9 loaders in the field keep working with the new bridge:
the bridge sends flow bytes only after a large reply, which a loader never produces.

### 1.5 Mbaud (loader V13, 2026-12-03)

The same steps as V9's below, at 1,500,000 baud: the scope first (over USB: a V12 loader speaks 460800, the new bridge
does not), then the bridge over BLE. Done on the owner's unit 2026-12-03. Loader V15 holds a whole window of lines (above): V13 resent
1-4 lines an update (`-363`), V15 none in three (13.8 s each). `oscupdate.py --ble` prints the loader's UART counters and
errors at the end. A BLE panel left connected during a USB update
feeds the loader its queries, whose `-113` errors the update reads as its own (shared error queue): disconnect it first.

### The fixed 460800 baud link (loader V9 and the main image of the same build)

Main image, loader and the BLE bridge all run USART0 at 460800 from start-up (`docs/scpi.md` "Link rate"); nothing is negotiated.
The lines of an update take 6 s instead of 24, so the 184 KB image should take about 12-14 s over BLE (flash about 4 s and the
acknowledgements stay; 31 s before; unmeasured). **Deployment order, not interchangeable:** the scope first, over BLE at the old rate
(the bridge is still at 115200; this update carries the new main image and loader V9); it reboots at 460800 and about 5 s later
writes loader V9 into the spare slot (a second boot makes stage 0 take it: `oscm.py slots`). Until the bridge is updated BLE reaches the
scope as nothing. Then the bridge by BLE OTA (`c3update.py`, which does not use the UART; its self-test then talks to the scope's
main image at 460800 and rolls back by itself if it does not answer). The loaders V7 and V8 in the slots still speak 115200: an
update through them is possible only with the old bridge, so between the two steps the scope is reached over USB (recovery at
any time: USB, `oscupdate.py` without `--ble`, or SWD for the first install). A bridge flashed before the scope leaves the
bridge's self-test at 460800 against a scope at 115200: it fails and rolls back.

Not yet seen on the scope: a resent line (the model tests cover them); an update over BLE on battery without USB
(needs the owner).
