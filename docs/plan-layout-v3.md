# Layout V3: 32 KB loader slots, stage 0 rewritten over USB (plan and as built, 2026-12-10)

**Historical: done on the owner's unit 2026-12-10.** M3, the migration image described here, was removed afterwards
(step 3 below); its code, tools and tests are at tag `layout-v2-migration`, and the file names below are that tag's.
Runbook: `install-recovery.md` section 8; current layout: `loader-and-updates.md`.

Owner, 2026-12-10: the loaders are 23.3 KB at `-Os` (V20), so the slots shrink from 48 KB to 32 KB and stage 0 is
rewritten once over USB, with no probe. V17 (34.5 KB) does not fit a 30 KB slot image, so both slots get the new loader.
The design follows the V1 -> V2 migration (`docs/plan-layout.md` at tag `v0.9`, code at tag `layout-v1-migration`), which
moved the owner's unit on 2026-11-30. V3 is simpler: the main image stays at `0x0800D000`, and the settings stay in the
data flash; only the slots and stage 0 change.

## The map

| Range | V2 (now) | V3 |
|---|---|---|
| `0x0800C800`-`0x0800CFFF` | stage 0 (tag version 2) | stage 0 (tag version 3, the V3 slot addresses) |
| `0x0800D000`- | main image, up to 350 KB (`0x080647FF`) | main image, up to 382 KB (`0x0806C7FF`) |
| `0x08064800`-`0x080707FF` | slot A' (header `0x08070000`) | main image |
| `0x0806C800`-`0x080747FF` | (A' and B') | **slot A''** (header `0x08074000`) |
| `0x08070800`-`0x0807C7FF` | slot B' (header `0x0807C000`) | from `0x08074800`: **slot B''** (header `0x0807C000`) |
| `0x0807C800` | commit record | unchanged |

`layout.h`: `SLOT_SIZE` `0x8000`, `LAYOUT_NUMBER` 3, `STAGE0_VERSION` 3; everything else follows. The loader built for V3
is V21 (its link changes). The slots stay in the slow flash, so the fast flash is unchanged.

## The migration image M3

M3 is the next main image built with `-DMIGRATE_FROM_V2`: linked at `0x0800D000` as always, under V2's 350 KB, so the
V2 loader installs it as a normal update (`oscupdate.py --migrate m3.bin`; the panel's updater does not offer it). It
carries the V3 loader (slot A's link and B's patch, as `loader_blobs.c` does now), the V3 stage 0 page and the V2 stage 0
page (to put back). When it boots under a stage 0 tagged 2, it writes no slot on its own (`loader_mgr` stays out), and
reports `:SYSTem:LAYout:MIGRate?`: stage 0 class (V2 known by CRC, V3, unknown), slots in both layouts, power, the blob
CRC to type, ready or why not.

`:SYSTem:LAYout:MIGRate <crc>` (owner command, the V3 stage 0 blob's CRC so nothing starts by accident). Preconditions,
checked again just before each write: stage 0 classed known V2; blobs check (CRC, vectors, tags); cell at 3900 mV or more
(USB connected or not); no reply streaming, no power key, no auto off; settings flushed. Then:

| Step | What | Power cut during or after it |
|---|---|---|
| 1 | Write slot A'' (header erased first, programmed last; the existing `loader_update.c`, V3 constants). Its header erase lands in B''s image, so B' is invalid at once; A' lasts until A'''s image pages reach A''s header (`0x08070000`, 14 KB in: the 23 KB loader gets there) | V2 stage 0 starts A' while it is valid (it starts M3), else the committed main image (M3); M3 repeats the command: a working scope, without a loader once A' is gone |
| 2 | Write slot B'' (its header page is B''s old one, `0x0807C000`; V2 stage 0 rejects it: its CRC runs from B''s old base) | as step 1 |
| 3 | Both slots judged valid with V3's `slots.c` | as step 1 |
| 4 | **Stage 0 window**: interrupts off, watchdog fed; erase `0x0800C800`, program the body from `+8`, then the reset vector, the stack word last (low half, then high: the commit point); read back and compare. On a mismatch repeat up to three times, then put the V2 page back the same way (the unit then boots M3 through V2 stage 0, without a loader) | **Inside the window (about 75 ms, under 1 s worst case): only a probe recovers it** (`mcuflash.py write-stage0`). Before the erase or after the last half-word: harmless |
| 5 | Jump to stage 0 V3 with the mailbox set: the V21 loader's screen | – |
| 6 | `oscupdate.py app.bin` (the V3 main image, no migration code) through V21 | the loader stays; rerun |

## Work, in commits

1. **Layout V3**: `layout.h`, stage 0 tag 3, loader V21, `mkinstall.py`, `mkslots.py`, the tools' copies (`oscupdate.py`,
   `mcuflash.py` with `write-stage0` for recovery, the panel's `update.ts` and `gd32.ts`), `check_layout.py`, `test_slots`,
   `test_flash_policy`, docs. Not deployable on its own.
2. **M3**: `stage0_update.c` and its tests from tag `layout-v1-migration` (classification, window order, retry, restore,
   a power cut at every half-word), a new `migrate.c` and its flow test (a cut at every step above), `flash_policy` letting
   only `stage0_update.c` write the stage 0 page and only in M3, `oscupdate.py --migrate`, the runbook.
3. After the owner's unit runs V3: tag `layout-v2-migration`, then delete M3's code (as after V2). Done 2026-12-10:
   `src/migrate/`, the `migrate` target, `MIGRATE_FROM_V2` and `layout.h`'s `V2_*`, `flash_policy_stage0` (no image
   writes stage 0 again), `mkmigrate.py`, `mkstage0.py`, `stage0_history.sh`, `stage0_old/`, `oscupdate.py --migrate`
   and the M3 tests; `loader_mgr_stage0_ok`, the `STAGE0` status and `oscupdate.py`'s refusal of a V2 loader stay.

## Rules (AGENTS.md) for M3 only

"Stage 0 is written only over SWD" and "never the slot that booted" get one exception: M3 writes stage 0 once, from
known V2 to V3, on the owner's command, and writes both slots (owner, 2026-12-10). Every other image keeps the rules.

## Risk

The one step that can need a probe is the stage 0 window (step 4): power lost or a flash fault in those ~75 ms leaves a
scope that only a probe can start. Everything before it, including both slot writes, leaves a working scope. Afterwards the
F2 rollback works again from the next loader version on (both slots hold V21 until then).

## As built (2026-12-10, run on the owner's unit the same day)

Commit 1 is layout V3 as in the map; commit 2 is M3. The runbook is `docs/install-recovery.md` section 8.

- **Guard** (commit 1, every main image): `loader_mgr_stage0_ok()` reads stage 0's tag; below `STAGE0_VERSION` the main
  image writes no slot (no automatic write, `:SYSTem:LOADer:UPDate` gives -200), `:SYSTem:LOADer:SLOTs?` says `STAGE0`
  in its status field, and `:SYSTem:LOADer` still works (the older stage 0 judges its own slots).
- **M3** (`-DMIGRATE_FROM_V2`, target `migrate`, built by default): `app` plus `src/migrate/` (`migrate.c`,
  `stage0_update.c`, `slots_v2.c`: `slots.c` compiled with V2's slot size) and `stage0_blobs.c` from `tools/mkstage0.py`
  (the V3 page and the known V2 page, `tools/stage0_old/480b85ceda8c.bin`: the one V2 stage 0 build of all 44 V2
  commits, `tools/stage0_history.sh`). `layout.h` keeps V2's constants (`V2_*`); under `MIGRATE_FROM_V2` the image is
  linked to end below V2's slot A', so the link fails if M3 outgrows V2, and `tools/mkmigrate.py` checks the result.
  `flash.c` arms the stage 0 page (`flash_policy_stage0`) only in M3 and only from `stage0_update.c`'s window.
- **Commands:** `:SYSTem:LAYout:MIGRate?` (key=value: `image` (the marker), `stage0` class, `stage0_tag`, `page_crc`,
  `blob_crc`, `blob_ver`, `v2_slotA`/`v2_slotB`, `slotA`/`slotB`, `loader`, `cell_mv`, `usb`, `ready`, `why`, `last`,
  `window_us`), `:SYSTem:LAYout:MIGRate:PAGE?` (the stage 0 page, 2 KB IEEE block) and `:SYSTem:LAYout:MIGRate <crc>`.
- **Gates:** the page a known V2 build, the blob's CRC, vectors and tag, the typed CRC, the cell at 3900 mV (USB or
  not), the V3 loader blob good; the work runs only from the main loop's quiet moment (no key, no reply going out, no
  power box, no self calibration or other flash work) 300 ms after the toast, and settings are flushed first. Auto off
  is not checked separately: the command line itself counts as activity and the work starts 300 ms later. Every gate
  is checked again when the work starts, and the window checks again that both V3 slots are valid.
- **Sizes** (Arm GNU 15.3.Rel2): `migrate.bin` 255,192 of V2's 358,400 bytes; `app.bin` 246,692 of 391,168; loaders V21
  23,340 bytes each of 30,720; stage 0 2,040 bytes (page CRC-32 `054BDDCC`): 646 half-words, a window of about 76 ms
  (45 ms erase + 47.5 µs a half-word, typical).
- **Tests:** `test_stage0_update` (classification, every refusal, write order, retries, restore, a cut at every step
  with torn half-words, SWD recovery), `test_migrate` (no writes under V2's stage 0, status, PAGE?, refusals, gates
  rechecked, a failed slot write and its rerun, M3 under the V3 stage 0), `test_migration_flow` (a cut at every flash
  step of both slot writes and the window, three tears each: before the window the V2 stage 0 boots a V2 loader or M3
  and the rerun finishes; inside it the unit is dead and SWD's `write-stage0` revives every case; after it the V3
  loader A starts), `test_mkstage0.py` (the generator, `mkmigrate.py` and the real V2 page), `test_flash_policy`
  (stage 0 range), `test_oscupdate.py` (`--migrate`).
