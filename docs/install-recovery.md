# Installing the open firmware without a probe, and returning to stock

Status: sections 1 (the stock bootloader) and 3 (return to stock, **not built yet**) are current. Sections 2 and 4
(the recovery design with drive `1:`, `.osm` files and the `0x0800D000` range) are **superseded** by section 6, which
records what was built on 2026-11-30 (stage 0 and two loader slots; user-level description in
[`loader-and-updates.md`](loader-and-updates.md)). Design of 2026-11-29 (the historical
plan, tag `v0.9`). Static analysis of the
owner's dump `out/firmware/gd32f303-flash-a.bin` (stock V8.8.0) and the GD32F303 datasheet Rev3.5; no hardware was
touched. Addresses are absolute. Owon's code stays out of git: this file cites addresses and describes behaviour.
The package obfuscation key is located but deliberately not written down here.

## Summary

- **Owon's bootloader has no signature.** A `.upp` package passes on: an 8-byte additive key (stored in every
  unit's bootloader), a magic string, CRC32s, the model string and a version compare. Anyone with a dump of their
  own unit could build a package holding our app.
- **The Owon path erases the stock app before any code of ours runs.** That means a probe-free install cannot back
  up stock first. Without SWD, and without an image from Owon, a no-probe install is one-way. This corrects
  Phase 8 of the plan, which assumed the installer could copy stock to drive `1:` first.
- **Every Owon install rewrites the per-unit record** (5 pages, about 0.3 s). It also sets a flag that makes stock
  format drive `1:` on its next boot.
- **Recommended:** a small resident loader of ours at `0x0800C800`, with a frozen 2 KB "stage 0" in its first
  page. All later updates, and the return to stock from the owner's own backup, go through it. It never touches
  the bootloader or the per-unit record. The first install is by SWD (the owner's unit, and the default for
  everyone).
- **Decision (owner, 2026-11-29): the first install requires a probe; later installs go over USB.** The first
  install is always over SWD, after a full backup; it puts our loader in place, and every later update and the
  return to stock go through it over USB. Stretch goal: the same updates over BLE, through the ESP32-C3 bridge
  (transparent BLE-UART into USART0, so no C3 reflash). We never build, publish or support Owon-format
  packages, so paths (a) and (b) below are kept as findings only.

## 1. How the stock bootloader decides, checks and installs

### Boot decision (main, `080041FA`)

1. VTOR = `0x08000000` (`0800468C`), board init (`08003DFC`), PA1 made an output (`08004210`).
2. Reads the 16-byte upgrade parameters `0807D000` into RAM `2000F58C` (`08004B5C`): word +0 a firmware CRC
   (below), +4 "stock must reset" flag, +8 `updata_flag`, +12 legacy serial.
3. If `updata_flag == 1`: sets state 9, **clears the flag and rewrites the param page at once** (`08004252` →
   `08004C1C`, an erase of `0807D000` plus a program from RAM, before anything is installed).
4. Legacy-serial move if +12 lies in one of the decimal ranges (`08004256`-`080042DA`): the record is rewritten
   (`08004C40`). This unit has `FFFFFFFF`, so it never fires. **Anything we write to the param page must keep +12 =
   `FFFFFFFF`.**
5. **Starts the watchdog** (`08003DD4` at `080042DE`). This runs on both paths, so the install runs under it.
6. Loop (`080042E4`): reload FWDGT, poll PA0 (power key: PA1 low once the key was released and pressed again).
   State 9 runs the install; any other state jumps to the app (`08000D78`).
7. The jump checks only `(*(0x0800C800) & 0x2FFE0000) == 0x20000000`. If that fails it returns to the loop and
   idles with PA1 low, so the board dies when the key is released. There is no CRC or vector check.

The bootloader never clears `RCU_RSTSCK` (no access to `0x40021024`), so reset-cause flags reach our code.
`.bss` ends at `0x2000FA68` (region table `08007B8C`: RW `0x20000000`+`0xCD4`, ZI `0x20000CD4`+`0xED94`) and its
stack grows down from there. **RAM `0x2000FA68`-`0x2000FFFF` is untouched by the bootloader**, so a mailbox there
*likely* survives a reset (not a power cut).

### Install mode (state 9, `08004318`-`080043DC`)

1. PA1 high (`080046A0(1)`), FPGA ready wait (`080075A8`, no timeout), LCD message "Enter usb downloader mode".
2. Reads the whole 10 KB `0807D800`-`0807FFFF` into RAM `20000DC0` (`08004B74`).
3. Mounts drive `1:` (SPI0 data flash, FatFs) and opens **`1:/Scope.upp`** (RW string `20000BD4`). The app's RW
   data also has `1:/HDS200.upp` (`200000E8`), with no code reference found.
4. `08005760(1)` checks and installs (below). Then it **always** deletes the file (`0800348A`, FatFs unlink), even
   after a failed check.
5. Whatever the result, it sets flag = 0 and **+4 = 1**, rewrites the param page (`080043C4`-`080043D2`), and
   jumps to the app (state 8) with PA1 still high.

How stock arms it: a menu entry (`0802263A`: flag = 1, param write, message `0x1C`), or **holding key code 9 for
about 3.5 s** (countdown `0xDAC`, `0803C020` → `0803677C`). The second path also re-inits USB with mode byte
`20001C70+0x135` = 0, *likely* the mass-storage mode for copying the file. The owner then power-cycles.

The bootloader links GD's USBD library with an HID configuration and an IRQ 20 handler (`08001140`). No call that
starts USB was found on its main path (open question 4).

### Package format and checks (`08005760`)

- Obfuscation: **`plain[n] = (enc[n] + key[n mod 8]) & 0xFF`**, where `n` is the file offset. The key is an 8-byte
  ASCII string in the bootloader at `0x08007B80` (pointer `20000BA4`). Each 0x2800-byte read chunk restarts the key
  phase at the section's start offset. Because 0x2800 is a multiple of 8, that is the same as plain positional
  keying.
- Header: the first 200 bytes (`0xC8`), decoded into `2000F4C4`:

  | Offset | Field | Check |
  |---|---|---|
  | +0x00 | CRC32 (standard, table `080075F4`) over decoded file bytes 4..end | else "upgrade package crc error" |
  | +0x04 | Version string, e.g. `V8.8.0` (parsed from +0x05) | see below |
  | +0x14 | `UpgradePack` | else "upgrade error 1" |
  | +0x20 | 8 section entries × 16 bytes: enable (== 1), file offset, length, CRC32 of the decoded section | per section |
  | +0xA0 | Model, compared with the unit's record +0x3C (`HDS2-25-2S_1`) | else "upgrade error 3" |

- Version: the unit's comes from record +0x14 (`V8.8.0`, parsed from +0x15). Same major, and package ≥ unit
  (minor, then patch), else "upgrade error 4". **Equal versions are accepted.** A trailing `z` (last or
  second-to-last character) skips the compare ("Forced upgrade") and is stripped. The other mode, "Manufacturer
  upgrade" (no model or version check), is never called: the only caller passes 1 (`08004390`).
- Sections, handled in order 0-7:
  - **0, FPGA** (`0800548C`): CRC pass, then chip-erase and program the SPI1 FPGA flash.
  - **1, TXT** (`080060C4`): CRC check, then copies 500 bytes (`0x1F4`) over the start of the RAM copy of the
    record.
  - **4, OS** (`08005DCC`): a CRC pass over the section, then **erase `0x0800C800`-`0x0807CFFF` in one call with
    no watchdog reload** (`08005F20` → `080039B0`, 225 pages). Then it programs 0x2800-byte chunks upward from
    `0x0800C800`, reloading per chunk (`08003B48`), with no read-back verify and **no length bound**. Param +0 =
    CRC32 of `0x0800C800`-`0x0807CFFF` (`08001BE4`).
  - Other slots are ignored.
- After the sections, **on every install that passed the header checks**: the package version is copied into the
  RAM record (+0x14, `08005D8C`), then `0807D800`-`0807FFFF` is erased and the 10 KB rewritten from RAM
  (`08004C40`), then the param page (`08004C1C`).
- A failed header check beeps and returns before any flash write except the param page's. A section whose CRC is wrong is skipped, but the record is
  still erased and rewritten. Every outcome ends with +4 = 1, so stock's next start formats drive `1:`. No retry, no rollback (run in the emulator, 2026-12-28).

### Param word +0 is a firmware CRC, and stock acts on +4

- The app's `0802F314` computes CRC32 over the app range (0x70800 bytes) and then the first 0x177000 bytes of the
  FPGA flash. On the owner's unit this gives **`0x5CC55F13`, exactly the stored word** (checked against
  `fpgaflash.bin`). The About screen shows it (`08027388`).
- At boot (`0803E3BA`), if +4 ≠ 0 (or two keys are held, or `table.bin` is bad), stock clears +4, rewrites the
  param page and runs its **factory reset** (`08037AA4`):
  1. `f_mkfs("1:")`, which formats the drive.
  2. Recreates `1:/system`.
  3. Reloads the record from flash into RAM `20001E30` (`0801BEF0` → `0801BF38`, 0x674 bytes). It writes no
     `1:/txt.bin` (corrected 2026-12-12: this file had said it does).
  4. Restores default settings.
  5. Stores the new combined CRC in +0 (`08037AF4`).
- **So after any Owon install, stock's next boot formats drive `1:`.** An official update does the same, so stock
  must cope with a missing `table.bin`. It holds the settings and a copy of the record (open question 3).
- The same factory reset sits in a menu with a confirm step (`08022354`, messages 6 and 7). Another menu item
  (`080116BE` → `0801BF04`) writes `1:/txt.bin` back into the per-unit record: stock's own TXT restore. Never put a
  `txt.bin` on the drive that didn't come from this unit.

### Timing against the watchdog and power

| Item | Value | Source |
|---|---|---|
| Watchdog | reload 3000, /256 on IRC40K; IRC40K 20-60 kHz, so **12.8-38.4 s** (19.2 s nominal) | `08003DD4`; DS Rev3.5 4.8 |
| Page erase (2 KB) | 45 ms typ, 800 ms max | DS Table 4-21 |
| Word program | 47.5 µs typ, 215 µs max | DS Table 4-21 |
| Owon OS erase, 225 pages, unfed | **about 10.1 s typ**: fits 12.8 s only if pages average under 57 ms | |
| Owon programming, 0x70800 bytes | about 5.5 s typ, fed per 10 KB chunk (0.55 s max per chunk) | |
| Record rewrite, 5 pages + 10 KB | about 0.35 s typ, up to 4.5 s | |

Power-loss outcomes on the Owon path:

- During the OS erase, or before chunk 0 is written: the SP word reads `FF`, the bootloader idles, the board
  switches off. **SWD needed.**
- After chunk 0 is written: the bootloader jumps into a partial image. Only an image built to survive that recovers. With layout V3 stage 0 alone
  doesn't: it halts until loader slot A is complete, 93 % into the image (corrected 2026-12-28).
- During the record rewrite: **the per-unit record is lost**. On this unit it is the only copy (no `TXT.BIN` on
  drive `1:`).

## 2. Ways to install ours

| | (a) Owon bootloader | (b) Stock-firmware side | (c) Our resident loader | (d) SWD only |
|---|---|---|---|---|
| How | `1:/Scope.upp` holding an OS section with our image; armed by key 9 or the menu | Stock's mass-storage mode and the arming above. No firmware upload over SCPI | Stage 0 + Recovery at `0x0800C800`; installs our files from drive `1:` | `tools/re/mcuflash.py write-app` |
| Bricking risk | About 10 s erase window, no fallback until the image is written; unfed erase on a slow chip or fast IRC40K | Same as (a); it is only (a)'s front end | Low: staged and verified before erasing; stage 0 never rewritten; interrupted jobs resume | Lowest: the probe can always rewrite |
| Per-unit record | **Rewritten every time** (and +4 set, so stock formats `1:` next time) | Same as (a) | Never; param page only on return to stock | Never |
| Return to stock | Impossible without an image: stock is erased before our code runs | Same | Yes, from the owner's backup file (section 3) | Yes, `restore-app` (proven 2026-11-29) |
| Owner needs | A package built with the key (from someone's dump); the risks accepted | Same | (a) or (d) once, then only USB | Probe (RP2040 debugprobe or J-Link), case open, 8-pad header |

Notes on (a):

- A package that passes is easy to build: model `HDS2-25-2S_1`, version equal to the unit's (from `*IDN?`, so
  record +0x14 stays byte-identical), OS section only, length ≤ 0x70800, both CRCs.
- **Never produce or publish a package that impersonates Owon's.** It can't be told apart by format: the model
  and `UpgradePack` fields are required. **Owner's decision (2026-11-29): no package builder and no Owon-format
  package, local or published; installing requires a probe.**
- Keep the OS section to stage 0 + Recovery (about 46 KB, 5 chunks): less time in the window, and Recovery
  installs the main firmware itself.

Notes on (b): no SCPI command uploads firmware.

- Factory commands that must never be sent: `:DOWNload:TXT` (writes the record), `:SERial`, `:SECurity`,
  `:Selfcorrec`, `:AUTocalibration`, `:INTernal`, `:PRACTISE:*`.
- No stock command reads internal flash, so stock cannot back itself up.
- Code execution inside stock (a parser bug) could in principle dump the app to drive `1:`. That was not
  researched; it is fragile and version-specific, so not recommended.

What (b) does give probe-free owners:

- Copy all of drive `1:` to a PC (mass-storage mode) before anything else.
- **No safe copy of the record.** The factory reset doesn't write one (corrected 2026-12-12). `:PRACTISE:TXT?`
  (`0803AAF8`, static analysis, never run) *likely* sends it: it saves `1:/<serial>.bin`, sends name, size and the 0x674
  bytes, then deletes the file. But it first sets param +4 = 1 (stock's next boot formats `1:`) and erases and rewrites
  the record from RAM (`0803F868`): a power cut there loses it. It stays on the never-send list.

## 3. Return to stock

**Decided (owner, 2026-12-03): not built.** Stock goes back only over SWD (`tools/re/mcuflash.py restore-app`); the
plan below is kept for reference.

Owon publishes no firmware file for the HDS25S (owner, 2026-11-29; checked again 2026-12-04: Owon's download page has
`Scope.upp` files for the HDS242S/HDS272 V8 line, as FromAtotheZ/OpenHDS found, but none for the HDS25S, so the first
install stays over SWD). The only stock image is the owner's own backup of the app
range, made over SWD. For a unit installed through (a) without a probe, there is none. Recovery can still restore
an image an owner obtains from Owon support (open question 6).

### The backup the owner provides

- `stock-app.bin`: exactly `0x0800C800`-`0x0807CFFF` (0x70800 bytes, erased tail included). On this unit it is
  bytes `0xC800`-`0x7CFFF` of `gd32f303-flash-a.bin`.
- `stock-app.json`, written by the backup tool: MCU unique ID (`0x1FFFF7E8`, 12 bytes), SHA-256 and CRC32 of the
  image, the 16 param bytes from `0807D000`, the record's model and version strings, and the date.
- Recovery reads both from `1:/openscope/stock/`. The owner keeps the originals on the PC: drive `1:` can be
  formatted by stock.

### Checks before anything is erased (all must pass)

1. Size is 0x70800. The sidecar's unique ID matches this MCU (a backup never goes onto another unit).
2. SHA-256 of the file matches the sidecar (copy and transfer errors).
3. **CRC32(file ‖ FPGA flash `0`-`0x176FFF`) equals param word +0.** Stock wrote that word itself, so a match
   proves the file is the app that last ran with this FPGA flash, with no owner bookkeeping. It holds on the
   owner's unit (`0x5CC55F13`). After an Owon install, +0 holds an app-only CRC instead; then check 2 must carry
   it, and Recovery says so. Reading SPI1 is read-only, as stock does (PB12-15 set up, then released).
4. Vector table:
   - SP satisfies the bootloader's own test and is ≤ `0x20010000`, 8-byte aligned.
   - The reset vector is odd and inside the image.
   - Every non-zero entry in 1-15 points into `0x0800C800`-`0x0807CFFF`.
5. The record's model (`HDS2-25-2S_1`) matches the sidecar, and the record's version matches the sidecar's.
6. The last page (`0x0807C800`) of the file is all `FF` (it serves as the job journal, below). On this unit stock
   ends at `0x0807B75F`.
7. Battery above a set level (PC5, `bringup-notes.md` section 9), on USB, and explicit confirmation.

### Order of writes (journaled, resumable)

1. Copy the file to a contiguous file on drive `1:` (already there), and record its physical SPI0 sector range.
2. Write the job record to the journal page `0x0807C800`: source extent, length, CRC, destination, state.
3. Stage 0, running from page 0, erases and programs pages `0x0800D000` up to `0x0807C7FF` from the staged file.
   It reloads the watchdog per page, keeps PA1 high, and masks interrupts.
4. **Page 0 last**, from a copy of the copier in RAM: erase `0x0800C800`, program stock's first 2 KB. This is the one window that cannot be closed
   (about 70 ms typical, at most about 1 s). Stock must own its vector table at `0x0800C800`.
5. Erase the journal page (stock's tail is `FF`). Read back the whole range and compare the CRC.
6. Param page: rewrite it to the sidecar's 16 bytes, so +4 = 0 and +0 matches, and stock boots without formatting
   drive `1:`. Only if it differs: after an SWD install it never changed. A power cut here leaves a blank page,
   so stock does its factory reset once (recoverable).

A power cut before step 4 is harmless: page 0 is still stage 0, which finds the journal and resumes. A cut
between 4 and 5 boots stock with a non-`FF` last page. Stock never reads that page; only the About CRC differs.

## 4. Recommended design (superseded by section 6)

### Layout of the app range (`0x0800C800`-`0x0807CFFF`, 0x70800 bytes)

| Range | Size | Contents |
|---|---|---|
| `0800C800`-`0800CFFF` | 2 KB | **Stage 0**: vector table, mask/SysTick off/PA1 high/watchdog reload, journal resume copier (SPI0 read, FMC page program), choose Recovery or main. Never rewritten, except as the last step of return to stock |
| `0800D000`-`08017FFF` | 44 KB | **Recovery**: header + CRC. USB mass storage of drive `1:`, FatFs, LCD text, keys, installer, backups |
| `08018000`-`0807C7FF` | 402 KB | **Main firmware**: header (magic, board `HDS2-25-2S_1`, length, CRC32, version) and a **commit word, programmed last** |
| `0807C800`-`0807CFFF` | 2 KB | Job journal (ours) |
| `0807D000`- | | Owon's, untouched (param page only in section 3 step 6) |

- **No A/B slots for the main firmware.** Staging in data flash plus a resident Recovery already makes an
  interrupted update safe (no commit word, so Recovery runs). Two 200 KB slots would only add "keep the old
  version running", and would halve the space.
- Recovery updates itself as a job (stage 0 resumes it). Stage 0 needs no update.

### Boot (stage 0)

1. Mask interrupts, stop SysTick, set VTOR. The bootloader's SysTick still runs into its own handler
   (`bringup-notes.md` section 2).
2. PA1 high; reload the watchdog.
3. Journal page holds an unfinished job: resume it.
4. Go to Recovery if any of these holds:
   - a mailbox request at `0x2000FF00` (magic + inverse + CRC, as OpenOSC's design does);
   - a recovery key held at power-on;
   - the main header or commit is invalid;
   - three watchdog resets in a row (`RCU_RSTSCK`) without the main firmware clearing a boot counter in the
     mailbox.
5. Otherwise jump to the main firmware.

### Phases

1. **8.1 (owner's unit, SWD):** stage 0 + Recovery + main written with `mcuflash.py write-app`. Prove the boot
   decisions, the mailbox surviving a reset through the bootloader, and the crash-loop fallback. SWD is the safety
   net throughout.
2. **8.2 Recovery installs the main firmware:**
   - It reads `/openscope/update/*.osm` from drive `1:` over USB mass storage, or a file the main firmware's SCPI
     upload wrote.
   - It checks the whole file (model, length ≤ slot, CRC, vectors) before erasing.
   - It erases page by page with reloads, verifies by CRC read-back, and programs the commit word last.
   - Needs drive `1:` write-back proven in firmware (plan rule: read-only until then). Never format the drive or
     touch `/system/`.
3. **8.3 Backups in Recovery:** on first run, copy `0807D000`-`0807FFFF` (12 KB) to
   `1:/openscope/backup/unit-<uid>.bin` with a hash, and tell the owner to copy it off. Optionally do the same for
   the FPGA flash (read-only).
4. **8.4 Return to stock** as in section 3, first tested on the owner's unit with SWD attached.
5. **8.5 (only if the owner decides) probe-free first install through (a):**
   - Owner steps: copy drive `1:` to the PC; accept that the record has no safe copy (section 2); accept "no return to
     stock without an image".
   - Package: stage 0 + Recovery only, version = the unit's.
   - Rehearse first: in the emulator (bootloader `08005760` with a FatFs stub, local only); then on the owner's
     unit with the repackaged own stock app, SWD attached (the plan's idea); then with the Recovery package.

### Safety rules (for `FreeHDS`)

- **Flash-write code takes a fixed allowed range** (`0x0800D000`-`0x0807CFFF`). Page 0 is allowed only for the
  return-to-stock job, `0x0807D000` only for the param restore. `0x0807D800`-`0x0807FFFF` and `0x08000000`-
  `0x0800C7FF` are never allowed.
- Erase one page at a time and reload the watchdog after each page: 800 ms worst case per page, against 12.8 s.
  Never wait without a reload (FPGA ready, HXTAL), and never start an erase longer than one page.
- Run flash code from RAM whenever the code's own region is being rewritten.
- PA1 high for the whole job. Refuse below a battery threshold. Ignore the power key during a job; whether the
  board has a hardware long-press cut-off is open (question 8).
- Verify the whole source before the first erase. Read back after programming. The commit word or journal state
  goes last.
- Param page writes keep +12 = `FFFFFFFF`, and set +8 = 0 unless deliberately arming Owon's path.
- Our firmware never writes `/system/` or a `txt.bin`, and writes the FPGA flash only through the gateware store
  ([gateware.md](gateware.md)). Check 3 needs that flash byte-identical to the dump over `0`-`0x176FFF`: a return to
  stock first writes the whole 2 MB dump back.

### What the Owon bootloader leaves in place after an install through (a)

- Param page: flag 0, +4 = 1, +0 = CRC32 of the app range alone, +12 unchanged.
- Record: its first `0x8B0` bytes are byte-identical if the package version equals the unit's (otherwise the version string changes); what lies above, past
  the record itself, comes back as the bootloader's FatFs buffers, which overlap its RAM copy (corrected 2026-12-28).
- FPGA flash: untouched without a section 0. `1:/Scope.upp`: deleted. The rest of drive `1:`: unchanged.
- At the jump: PA1 high (upgrade path), watchdog running, SysTick running, VTOR still the bootloader's.

## Open questions, cheapest check first

| # | Question | Cheapest way to settle |
|---|---|---|
| 1 | Does the package model above pass the bootloader? **Yes** (2026-12-28, in the emulator, with the bootloaders of a V7.1.1 and a V8.6.4 unit) | **No hardware:** build locally from the owner's own app (never published) and run `08005760` under Unicorn (`tools/re/fpgaemu.py` base) with `f_read` stubbed; expect "upgrade OS finish" |
| 2 | Is this unit's page erase plus IRC40K fast enough for the unfed 225-page erase? | Time `mcuflash.py restore-app`'s erase (OpenOCD reports it); measure IRC40K from our image (RTC on IRC40K vs SysTick). Matters only for (a) |
| 3 | Is `table.bin` calibration, or settings stock can rebuild? **Both** (from the code, 2026-12-28): the settings, then a full copy of the per-unit record | V8.8.0: record at `0x1C0`; V3.3.3: `0x8EC` bytes, record at `0x1B8`, `0x72C` long ([models.md](models.md#stock-firmware-that-read-protects-the-mcu)). To see on a unit: compare the file with the flash |
| 4 | Does the bootloader ever start USB (HID downloader)? | Static: trace callers of `08006D14`/`080070B0` back to main; then plug USB in during install mode |
| 5 | Does a mailbox at `0x2000FF00` survive a reset through the bootloader? | Phase 8.1 on the unit; static check of the bootloader's stack depth first |
| 6 | Does Owon support supply `.upp` files on request? | Owner asks Owon (owner input) |
| 7 | ~~May a package in Owon's format carrying our code be published?~~ | **Settled 2026-11-29: no; installing requires a probe** |
| 8 | Can the power key cut power in hardware during a job? | Our image holds PA1 high and ignores the key; hold the key 10 s and watch 3V3 |
| 9 | What is key code 9 on the front panel, and is the factory-reset menu reachable for users? | `camshot.py` while browsing stock's menus; key log from the Phase 1 image |

## 6. As built (2026-11-30): stage 0, two loader slots, loader updated from the main image

Sections 4 and 5 above were the plan (Recovery with drive `1:`). What exists is simpler, and decided by the owner
(2026-11-30): the loader must be updatable from the main image without SWD, and never brick on an interrupted
write. `loader-and-updates.md` has the details; `src/layout.h` is the single source of the
addresses, and `tools/check_layout.py` fails when the copies in `tools/re/mcuflash.py` and
`tools/oscupdate.py` differ. `oscm.py` in this section is `tools/host/oscm.py` (it talks to a
running scope over USB or BLE), `camshot.py` the owner's camera script; `oscupdate.py` is in `tools/`, `mcuflash.py` in `tools/re/`.

| Range | Contents |
|---|---|
| `0800C800`-`0800CFFF` | **Stage 0** (1.3 KB): the page Owon's bootloader jumps to (its check: the first word masked `0x2FFE0000` equals `0x20000000`; stage 0's is `0x2000FFF0`). Never updated, no USB, no flash writes |
| `0800D000`-`08018FFF` | Loader **slot A**: image up to 46 KB, header page `08018800` (magic, version, length, CRC-32, check) |
| `08019000`-`08024FFF` | Loader **slot B**, header page `08024800` |
| `08025000`-`0807B7FF` | Main image (up to 346 KB; 213 KB with the loaders it carries) |
| `0807B800`-`0807C7FF`, `0807C800` | Settings, commit record |
| `0807D000`- | Owon's per-unit pages: never written |

Stage 0 starts the valid slot with the higher version (A on a tie); F2 held at power-on starts the other valid
slot (rollback); with no valid slot, the main image if committed (it then rewrites the slots); else it halts with
the power hold on and the Play/Pause light blinking fast (power key held about a second: off). The main image
(`loader_mgr.c`) writes the slot that is not booting whenever its embedded loader has a higher version, at a quiet
moment 5 s after boot or on `:SYSTem:LOADer:UPDate`, with the cell at 3750 mV or more or USB present: header page
erased, image pages erased and programmed, read-back CRC, header last. Every step of that has been cut in
the host tests (`test_loader_update.c`), and the old loader always stays bootable.

### The one-time SWD step (the owner's unit; layout change, so the probe is needed once)

On the newer HDS242S with a 1 MB MCU the same with `install-1mb.bin` (456,720 bytes), which goes to `0800D000`-`0807CFFF`
([models.md](models.md#the-1-mb-boards)); `mcuflash.py` refuses either file on the other board.

1. Backups are in `out/firmware/` already (`gd32f303-flash-a.bin`, `dataflash.bin`, `fpgaflash.bin`); check the
   SHA-256 in `docs/hardware/README.md` and that `0807D000`-`0807FFFF` is in the dump. Nothing in the step touches
   those pages or the bootloader.
2. In this repo: `cmake -S . -B build && cmake --build build`; `build/install.bin` is 458,768 bytes
   (stage 0, slots A and B at version 5, main image, commit record). Run the host tests, then
   `python3 tools/check_layout.py`.
3. Debugprobe on the MCU header, scope on, USB power, battery above half. From the repo root:
   `python tools/re/mcuflash.py write-app build/install.bin`.
   `write-app` first checks the image (stage 0 vectors, both slot headers and CRCs, the main image and its commit
   record) and refuses anything else, including an old-layout `install.bin` or a bare loader or main image, then that there is
   a backup of this scope (since 2026-12-28: `out/backup`, or `--backup out/firmware/gd32f303-flash-a.bin`; in an unfinished write without one, `backup.py` keeps the MCU's flash alone and prints the command that goes on with it). Then it
   does what it always did: freezes the watchdog, halts the core, drives PA1 high, resets the core only, **erases
   `0800C800`-`0807CFFF` in 16-page groups (225 pages, the watchdog fed between them)**, programs the image in
   32 KB chunks, reads the range back and compares it, resets the core. About a minute. It erases the old loader,
   the old main image and the internal settings pages (`0807B800`-`0807C7FF`): since C1 those are only a frozen copy, the settings live in the SPI0 data flash and survive; a unit that never ran C1 starts at defaults. Nothing
   outside `0800C800`-`0807CFFF` is written.
4. The scope restarts into stage 0, slot A, then the main image. Check: `python tools/host/oscm.py slots` answers
   `booting slot A; slot A version 5, slot B version 5 ...; plan CURRENT`.

### Hardware test plan (needs the scope; nothing here needs the probe after step 3)

Done on the scope 2026-11-30: the install, the boot through slot A, and the main image writing slot B at boot (loader
V5, 0.4 s). Steps 3-8 are not recorded as done.

1. **Boot via slot A:** power-cycle; main image up; `oscm.py slots`. Hold F1 at power-on: the loader screen says
   "key held at power-on", `oscupdate.py --status` shows `loader V5 slot A`; F1 again starts the image.
2. **Main writes slot B with a bumped version:** build with `-DLOADER_VERSION=6` (the loader's code is unchanged, the
   version is all that moves), `oscupdate.py build/app.bin`. About 5 s after the new image boots a toast "Updating
   loader" (screen stalls 1-2 s) and `oscm.py slots` gives `booting slot B ... A 5, B 6, this image 6, CURRENT, DONE`
   (`B` boots at once only after the next entry through stage 0). Power-cycle with F1 held: `loader 5 slot B`.
   Repeat with `-DLOADER_VERSION=7`: it writes slot A.
3. **Interrupted write:** with a v8 image, right after `oscupdate.py` reports the running image (inside the 5 s delay,
   USB powered) run `oscm.py loader-cut 3`; the write then stops after 3 flash operations, as a power cut would. Check
   `oscm.py slots`: the booting slot unchanged, the other slot's version 0, last write `CUT`. Power-cycle (and F1):
   the same loader runs. Then `oscm.py loader-update` completes it (`DONE`). (If the write already ran, build the
   next version and try again.) A real cut: pull USB and the cell tap during the toast only if a spare scope exists.
4. **Rollback:** both slots valid and different, hold F2 at power-on, then F1 (or `:SYSTem:LOADer`): the loader names
   the older slot. A main image with a higher loader version then writes the bad slot.
5. **USB and BLE updates in either slot:** from the loader in slot A and in slot B (force one with F2),
   `oscupdate.py build/app.bin` and `oscupdate.py --ble build/app.bin`; the loader screen shows the progress box
   moving without errors in the transfer (`0 resent` as before), and the same box as the power-off hold.
6. **Loader screen:** backlight and panel come up after F1 at power-on (not yet seen on hardware); idle text, F1
   starts, power key held switches off, a failed transfer (kill `oscupdate.py` mid-way) shows "Update failed" and the
   rerun finishes.
7. **Battery gate (optional):** USB unplugged and the cell below 3750 mV: no write, `slots` says `BATTERY`.
8. **Both slots invalid (optional, needs SWD):** erase only the two header pages `08018800` and `08024800` with
   OpenOCD; the main image must start (stage 0 falls back) and rewrite both slots at the 5 s mark.

## 7. Layout V2 and the migration (done 2026-11-30; the migration code is removed)

The owner's unit moved from layout V1 (section 6: loader slots first, main image at `0x08025000`) to V2 (main image at
`0x0800D000` right after stage 0, loader slots A' `0x08064800` and B' `0x08070800` below the commit page, settings in the
data flash) on 2026-11-30, without a probe, through a migration image that installed the V2 loaders, copied the settings
and rewrote stage 0 once (measurements and the design: `docs/plan-layout.md` at tag `v0.9`). The migration image, its tools (`mkmigrate.py`, `mkstage0.py`, `oscm.py migrate`,
`oscupdate.py --rehearse`) and its tests were then deleted; tag `layout-v1-migration`
holds them and this section's runbook, should another unit in V1 ever turn up. Without them a V1 unit is installed over
SWD (`mcuflash.py write-app build/install.bin`, section 6), and `oscupdate.py` refuses a loader that does not answer
`:LOADer:LAYout?`.

## 8. Layout V3 and its migration image M3 (done 2026-12-10; the M3 code is removed)

M3 moved the owner's unit from V2 to V3 on 2026-12-10, following this runbook. Its code was then removed: `src/migrate/`,
the `migrate` build target, `tools/mkmigrate.py`, `mkstage0.py`, `stage0_history.sh`, `stage0_old/`, `oscupdate.py
--migrate` and their tests; tag `layout-v2-migration` holds them. The runbook stays as a record and for any other unit
still on V2: build M3 and run steps 1-5 from a copy of that tag (`git archive layout-v2-migration | tar -x -C <dir>`),
whose `oscupdate.py` still has `--migrate`; this tree's refuses a V2 loader. Step 6 and SWD recovery work from this tree.

Layout V3 shrinks the loader slots from 48 KB to 32 KB (A `0x0806C800`, B `0x08074800`) so that the main image may grow
to 382 KB, and needs a stage 0 tagged 3 (the plan: `docs/plan-layout-v3.md`). A unit on V2 moves once, without a probe,
through M3 (`build/migrate.bin`): the V3 main image plus `src/migrate/`, small enough for the V2 loader. Under the V2
stage 0 it is an ordinary main image that writes no loader slot by itself (`:SYSTem:LOADer:SLOTs?` says `STAGE0`); on
the owner's command it writes both V3 slots, rewrites stage 0 (V2 to V3) in one short window, and jumps into the new
loader. Only the window, about 75 ms, can leave a unit that needs the probe.

`hds.py` below is `tools/host/hds.py` (`--ble` for the bridge); run everything from this repo's root with
this repo's .venv. USB is the safer link (no radio between steps), but the cell gate applies with USB too.

1. **Before:** the unit runs a V2 build (loader V20 or older: `python tools/oscupdate.py --status` from the loader says
   layout V2). Charge the cell to 3.9 V or more (the command refuses below 3900 mV, USB or not). Keep the probe at hand
   if one exists; nothing below needs it unless the window is cut.
2. **Build:** `cmake -S . -B build && cmake --build build`, then `tools/release_check.sh`. The build checks M3
   (`tools/mkmigrate.py`: fits V2's 350 KB, carries the marker, the V3 loader and the V3 stage 0 page) and prints
   `migrate.bin: <n> of 358400 bytes ...`.
3. **Install M3:** `python tools/oscupdate.py --migrate build/migrate.bin` (or `--ble`). The V2 loader writes it like any
   update and starts it. `oscupdate.py` sends M3 only with `--migrate` and only to a V2 loader; the browser flasher
   refuses V2 loaders altogether. A cut here leaves the V2 loader in charge: run it again. Until step 5, the way back is
   any V2 `app.bin` through `:SYSTem:LOADer` (still the V2 loader).
4. **Check:** `python tools/host/hds.py query ":SYSTem:LAYout:MIGRate?"`. Wanted:
   `stage0=known-old`, `stage0_tag=2`, `v2_slotA`/`v2_slotB` the V2 loaders, `slotA=0,slotB=0`, `cell_mv` 3900 or more,
   `ready=yes`; note `blob_crc=XXXXXXXX`. With `ready=no`, `why=` lists every reason. `stage0=unknown` means a V2 stage 0
   build M3 does not carry: stop, save the page with
   `python -c "import sys; sys.path.insert(0, 'tools/host'); from hds25s import HDS25S; open('out/stage0_page.bin', 'wb').write(HDS25S().query_ieee(':SYSTem:LAYout:MIGRate:PAGE?'))"`
   and add it to `tools/stage0_old/` only once it is known to be one of our V2 builds (`tools/stage0_history.sh`).
5. **Migrate:** `python tools/host/hds.py query ":SYSTem:LAYout:MIGRate XXXXXXXX" ":SYSTem:ERRor?"`
   with the CRC from step 4; the error query answers `0,"No error"`. The screen says "Layout update: do not power off";
   300 ms later the screen stalls about 2 s (slot A, then slot B: erase, program, read back, header last), then the
   window (~75 ms), then the scope jumps into the V21 loader from slot A (loader screen, Play/Pause light alternating
   red and green). `python tools/oscupdate.py --status` then says layout V3.
6. **Install the V3 main image:** `python tools/oscupdate.py build/app.bin`. Then `hds.py query ":SYSTem:LOADer:SLOTs?"`:
   `A,21,21,21,CURRENT,...`, and `:SYSTem:LAYout:MIGRate?` is no longer known (app.bin has no M3 code).

What a power cut (or a flash fault) does at each point:

| When | Result | What to do |
|---|---|---|
| Step 3 | The V2 loader stays in charge | Run step 3 again |
| Step 5 before the window (the slot writes) | The first erase invalidates V2's B'; A' lasts until slot A's image reaches its header. The V2 stage 0 starts A' (which starts M3) or, with no V2 slot left, M3 directly: a working scope, without a loader meanwhile | Steps 4-5 again: M3 finishes the slots and goes on |
| Step 5, a slot write fails without a cut | Toast "Layout update failed", `last=loader slot write failed: run it again`; no window | Step 5 again |
| Step 5, the window fails without a cut | Three tries, then the V2 page is written back the same way (`last=stage 0 write failed, the V2 stage 0 is back`): M3 runs on through the V2 stage 0 | Step 5 again |
| Step 5, **cut inside the window** | The bootloader refuses the page (the board switches off) or junk runs: dead until the probe | Probe on the MCU header: `python tools/re/mcuflash.py write-stage0 build/stage0.bin` (the same order as the window). It refuses, with nothing written, a scope without a loader slot this stage 0 can start (slot writes come before the window, so here both are valid). Stage 0 V3 then starts the V3 loader A; then step 6 |
| Step 5, the window and the V2 restore both fail | `last=FAILED: stage 0 needs SWD`; M3 halts with the power held and the watchdog fed | Leave it on, attach the probe, `write-stage0` as above |
| After the window, before step 6 | The V3 stage 0 starts loader A, which starts M3 (still committed; M3 under a V3 stage 0 is a normal main image) | Step 6 |
| Step 6 | The V3 loader stays in charge | Step 6 again |

Done: the owner's unit runs V3 (stage 0 tag 3, loaders V21 and since V22), M3 is tagged `layout-v2-migration` and
deleted from the tree (plan, step 3 of the work).
