# HDS25S horizontal position (stock V8.8.0)

Status: 2026-11-30, from the stock app (static reading and `fpgaemu.py` emulation); **nothing here was checked on
the scope yet**. How stock moves the trigger point left or right of the screen centre (`:HORizontal:OFFSet`, the
front panel's horizontal position), at every timebase, running and stopped. Register meanings:
[`fpga-registers.md`](fpga-registers.md); trigger-delay compensation (`22`/`24`): its "Calibration formulas".

Confidence as in `fpga-registers.md`: **E** = the emulated stock app wrote exactly this; **S** = read from the
code, not run; ***likely*** = inferred. Addresses are in `out/firmware/gd32f303-flash-a.bin`.

## Summary

- **The offset is a count of display columns, `h`** (settings `20001C70` +0x80, int32): 25 per division, 300
  on the screen. Positive `h` puts the trigger point left of centre (more of the record after the trigger),
  as the owner's bench notes, `hds25s/docs/protocol.md` measured. Stock also keeps it as a time, +0x88 (int64, ps) = `h` × the column time, and
  re-derives `h` from that time when the timebase changes, so the trigger time stays put.
- **Running, `h` changes only the pre- and post-trigger counts (`15`/`17`)**. The screen window (`1C`, `1E`,
  `20`, `22`) is the same for every `h`: the FPGA always shows the middle of the record, and the trigger lands
  `h` columns left of centre. `24` changes too, at interpolated timebases only (sub-sample phase, already in
  `cal_tdelay()`).
- **Stopped, `h` pans the window over the stored record (`1C`, plus `60`/`61` and `24`)**, then `11` = 1.
  The pre/post counts are not touched.
- **Roll mode (100 ms/div and slower, Auto sweep, running) ignores the offset**: stock forces `h` = 50 (2 div),
  keys do nothing, and the pre-roll `h` comes back when roll ends.
- Limits: running, −(record/2) samples to +5,000,000 samples of trigger delay, in columns; stopped, the screen
  centre anywhere within the record. Step: 1 column (0.04 div) per key press, accelerating to 5 columns per
  100 ms when held.

## State and code

| What | Where | Notes |
|---|---|---|
| `h`, columns (1/25 div) | settings +0x80 (int32) | `:HORizontal:OFFSet?` prints `h` / 25 as `%.2f` |
| Trigger time offset, ps | settings +0x88 (int64) | `h` × column time; written whenever `h` is set by SCPI, a key or roll |
| Column time, ps | `20000100` (int64), from the table at `20001A28` by timebase (+0x90) | s/div / 25: 200 at 5 ns … 4e13 at 1000 s |
| Samples per column `f0`, columns per sample `f4` | timebase struct `20001BF0` +0, +4 (float) | `f4` = 1 / `f0`; +8 = rate index into `08046AA4` |
| Centre of the screen as a record sample | settings +0x98 (double) | `1C` + 150 × `f0` (3999.0 at 1 ms, 8K), from `0803B758` |
| Snapshot at stop | `20001A08` (copy of the timebase block +0x80 …) | +8: the time offset at capture, +0x18: the centre sample at capture |
| Roll flag; saved `h` | `20000130`; `20000194` | roll entry and exit `0803FB8C` |

| Function | Does |
|---|---|
| `08016594(step, user)` | **The setter.** New `h` = `h` + step, clamped (below); then the full setup `0804132C(0)` running, or the window redraw `0804132C(1)` stopped. `user` = 1 for SCPI and keys (beep at a limit; +0x88 updated), 0 for a timebase change |
| `0801A86C` | SCPI set: `h` = trunc(value × 25) (double), stored, then `08016594(0, 1)`; returns error 4 when the clamp changed it |
| `0802FE28` and its twin (call at `0802FFA4`) | Left / Right keys with the HOR menu active: `08016594(+step, 1)` / `(−step, 1)` (Left → `h` + 1: E, key 13 after key 7) |
| `08027480`, `0803D978` | `08016594(−h, 1)`: back to 0. *Likely* the HOR menu's reset item and a reset key (S) |
| `0802055C` | Timebase change: `h` = +0x88 / column time (int64, truncated), then `08016594(0, 0)` (clamp, apply) |
| `08020E1C` | Running pre/post counts → `20000150`, `20000154` (written to `15`, `17` by `0804132C`) |
| `0803FE0C(stopped)` | Window start `20000140` (→ `1C`), start in columns `20000148`, first/last column `2000015C`/`20000160` (→ `60`/`61`) |
| `0803B758(stopped)` | `24`'s offset-dependent part (`20000164`) and the centre sample +0x98 |

## Running: pre- and post-trigger counts

`08020E1C`, the HDS25S branch (the other branch is for "_LS" and "20" models). Let D = record length (8000 or
4000) and **D′ = D + 2 × (48 − (D/2 mod 48))**: 8064 at 8K, 4032 at 4K. `s` = ADC samples per 125 MHz FPGA
clock: 2 at 250 MS/s, 1 at 125 MS/s, 0 below. Float steps are single precision where stock uses them.

- **`f4` ≤ 0.9 (one or more samples per column: 200 ns/div and slower; 500 ns and slower with two channels):**
  pre = trunc(D′/2 − 1 − f32(`h` × `f0`)).
- **`f4` > 0.9 (interpolated: 100 ns/div and faster with one channel, 200 ns and faster with two):** with n = trunc(`f4`),
  r = n − (150 mod n) + 1, pre = trunc(D′/2 − f32((`h` + r) / `f4`) + c), where c = 1 if 150 is a multiple of
  trunc(`f4` × `s`) (or that is 0), else 0. In samples this is still about −`h` × `f0`.
- **250 MS/s (`s` = 2):** pre is then rounded toward zero to an even number (`20000138` keeps the remainder).
- pre is capped at D′; **post = D′ − pre**, with pre as computed. **`15` = max(pre, 0)**, `17` = post (so a
  delay beyond the record gives `15` = 0 and `17` = D′ − pre, e.g. 5,004,033).

`h` = 0 gives the known 4031/4033 (125 MS/s and below) and 4030/4034 (250 MS/s). `hcheck` (below) compared this
model, and the running limits below, with the emulated app at every non-roll timebase (5 ns-50 ms), 8K and 4K,
one and two channels, 17 offsets each: 1122 cases, no difference.

Examples (8K, one channel, E):

| s/div | `f0` | `h` = +25 (1 div) | `h` = −25 | `h` = +1 |
|---|---|---|---|---|
| 5 ns | 0.05 | 4030 / 4034 | 4032 / 4032 | 4030 / 4034 |
| 10 ns | 0.1 | 4028 / 4036 | 4032 / 4032 | 4030 / 4034 |
| 50 ns | 0.5 | 4018 / 4046 | 4042 / 4022 | 4030 / 4034 |
| 100 ns | 1 | 4006 / 4058 | 4056 / 4008 | 4030 / 4034 |
| 1 µs | 10 | 3780 / 4284 | 4280 / 3784 | 4020 / 4044 |
| 5 µs | 25 | 3406 / 4658 | 4656 / 3408 | 4006 / 4058 |
| 1 ms | 20 | 3531 / 4533 | 4531 / 3533 | 4011 / 4053 |

At interpolated timebases one column is a fraction of a sample, so `15`/`17` move only every few columns; the
rest of the move is in `24` (`h` = 0, +1, +2, +25 at 5 ns: `24` = −6, −7, −8, −31). That is `cal_tdelay()`'s
"fine0" term with `h` = the offset, emulated and already checked by `calformulas.py` with offsets up to
±400 columns. Nothing else in the window changes with `h` while running (`1C`, `1E`, `20`, `22`, `25` as in
the timebase table).

## Limits

Running (`08016594`, E at every timebase above): **min = −trunc((D/2) / `f0`)**, **max = trunc(5,000,000 /
`f0`)** columns (f32 division). In other words the trigger may sit up to half a record right of centre, and up to
5 M samples (a delay of 5e6 × sample period) left of it:

| s/div (one channel, 8K) | `f0` | min | max |
|---|---|---|---|
| 5 ns | 0.05 | −80000 (−3200 div) | 1e8 (4e6 div: 20 ms of delay) |
| 100 ns | 1 | −4000 (−160 div) | 5,000,000 |
| 200 ns | 2 | −2000 (−80 div) | 2,500,000 |
| 1 µs | 10 | −400 (−16 div) | 500,000 |
| 5 µs, 10 µs, 50 µs | 25 | −160 (−6.4 div) | 200,000 (8000 div) |
| 2 µs, 20 µs, 100 µs … 50 ms | 20 | −200 (−8 div) | 250,000 (10000 div) |

4K halves min. With two channels `f0` is that of 125 MS/s. A SCPI value past a limit is clamped and stock
beeps (`08043456` with wrap off; `0801AE54`); the reply to `?` is the clamped value (`-100` gave `-8.00` at
1 ms). Keys clamp the same way.

Stopped: the limits keep the screen centre on the record. With X = the time offset at capture (snapshot +8),
c = its centre sample (+0x18), Ts the captured sample period, T the column time now: min = trunc((X − c·Ts) / T),
max = trunc((X + (D − c)·Ts) / T) (double). At 1 ms, 8K: −199 … +200 (E); at 100 ns: −3999 … +4001 (E).

## Step

- SCPI: any multiple of 0.04 div (trunc(value × 25)), so `0.05` sets 0.04.
- Keys (`080396F4`, S; the step counter is SysTick's 1 ms `20000084`): **1 column per press** (E). Held, after
  0.6 s 1 column per 100 ms, after 0.9 s 3, after 1.3 s 5 (2 div/s).
- Centre detent (`0803E2CC`, S): when an accelerated step (|step| > 1) would cross 0 from `h` < 100, `h` stops at
  0 and stays there while the key is held fast; it moves on after the step drops back to 1.

## Roll mode

Roll is on at 100 ms/div and slower only with **Auto sweep, running, XY off** (`0803FB8C`; timebase index ≥ 22).
Entering it: `h` is saved to `20000194`, set to **50** (2 div; +0x88 to match), `26` = 1. While rolling,
`08016594` returns before clamping or writing anything, so keys do nothing and SCPI only stores its value
(E: `:HORizontal:OFFSet 1` at 100 ms wrote no register, `?` read `1.00`). `08020E1C` is not called, so `15`/`17`
keep the values of the last non-roll setup (E: 3531/4533 carried over from 1 ms with `h` = 25). `1C` in roll
= D/2 − (150 − 50)·`f0` − 1 (`0x7CF`). Leaving roll restores the saved `h`, discarding what SCPI stored.

In Normal or Single sweep the slow timebases do not roll and behave like any other (E: 100 ms and 10 s, Normal:
same pre/post and limits as 1 ms).

## Stopped: panning the stored record

`08016594` → `0804132C(1)` → `0803FE0C(1)` and `0803B758(1)`. Only the window is rewritten (`03`, `22`, `1C`,
`1E`, `20`, `25`, `24`, `27`, `60`, `61`, `6C`-`71`), then `11` = 1 (E).

- Δh = (time offset now − time offset at capture) / column time now (int64).
- Window start in columns: S = f32(`f4` × c − 150 + Δh), c = the centre sample at capture. **`1C` = S / `f4`**
  (truncated), i.e. the capture's start + Δh × `f0` samples; `20000148` = trunc(S).
- **`60`/`61`** (first/last display column with data): when S < 0, first = −S (+1, a stock quirk); last = first
  + min(record columns − S, 300) − 1, capped at 299. So panning past either end blanks the columns without data.
- **`24`** = the calibration fine value − (trunc(S) mod trunc(`f4`)) at interpolated timebases (`f4` ≥ 1), and
  just the calibration value otherwise. The running sub-sample phase is carried in c, so the stopped value at
  `h` = 0 equals the running one (5 ns: −6; +1 column → −7, +25 → −11). Float-sensitive: see open questions.

| 1 ms, 8K, stopped (E) | `1C` | `60` | `61` |
|---|---|---|---|
| `h` = 0 | 999 | 0 | 299 |
| +1 div (25) | 1499 | 0 | 299 |
| −4 div (−100) | −1000 | 51 | 299 |
| +7 div (175) | 4499 | 0 | 175 |
| +8 div (200, max) | 4999 | 0 | 150 |
| −7.96 div (−199, min) | −2981 | 150 | 299 |

**Zoom while stopped** (timebase change): `h` = +0x88 / new column time (1 ms → 500 µs: `h` 25 → 50), clamped
to the new stopped limits, and the window recomputed the same way with the new `f0`; `1E` and `22` follow the
new column step (5 ms from a 1 ms capture: `1E` = 100, `1C` = −11001, `60`/`61` = 111/189, E).

## Overview

| Timebase (one channel, 8K) | Running: registers, formula | Running limits (columns) | Stopped | Step | Conf. |
|---|---|---|---|---|---|
| 5-100 ns (interpolated, `f4` ≥ 1) | `15`/`17`: D′/2 − (`h` + r)/`f4` (+1), even; `24` via `cal_tdelay(h)` | −4000/`f0` … 5e6/`f0` | `1C` += Δh·`f0` (fractional), `24` −= start mod `f4` | 1 col = 1/`f4` sample | E (formula E-checked) |
| 200 ns-2 µs (250 MS/s) | `15` = D′/2 − 1 − `h`·`f0`, rounded to even; `17` = D′ − that | −4000/`f0` … 5e6/`f0` | `1C` += Δh·`f0`; `60`/`61` | `f0` samples | E |
| 5 µs-50 ms (125 MS/s and below) | `15` = D′/2 − 1 − `h`·`f0`; `17` = D′ − `15` | −160 or −200 … 200,000 or 250,000 | `1C` += Δh·`f0`; `60`/`61` | `f0` samples | E |
| 100 ms-1000 s, Auto | roll: `h` = 50 forced, offset ignored, `15`/`17` stale | none | as above once stopped (*likely*: roll entry needs running) | none | E |
| 100 ms-1000 s, Normal/Single | as 5 µs-50 ms | as 5 µs-50 ms | as above | `f0` samples | E |

Key acceleration and the centre detent: S. The FPGA's response to any of this: not measured.

## Tools

Scratch scripts used for this (not committed; rebuild from the descriptions): an `fpgaemu.Emu` driver that
sends `:HORizontal:SCALe`, `:RUNNing STOP` and `:HORizontal:OFFSet` and prints the last write per register plus
`h`, `f0`, `f4`; `hcheck`, the model above against the emulator. `fpgasweep.py ":HORizontal:SCALe 5.0ns"
":HORizontal:OFFSet 1" ...` shows the same register changes; `fpgasweep.py --keys 7 13` presses HOR, then Left.

## Implementation sketch for `scope.c` (FreeHDS)

State: `static int32_t hoff;` (columns) and `static int64_t hoff_ps;` beside `tb`; `timebase.c` gains
`timebase_col_ps(i)` (s/div / 25 in ps) and `timebase_spc(i, one_channel)` (`f0` as float, from `step` and
`interp`: `f0` = step / interp).

1. **`timebase.c`, hardware-free:** `void timebase_trigger(unsigned i, bool one_ch, unsigned depth, int32_t h,
   uint32_t *pre, uint32_t *post)` with the two formulas, the even rounding at 250 MS/s and the `max(pre, 0)`
   (as `08020E1C`); `void timebase_hlimits(unsigned i, bool one_ch, unsigned depth, int32_t *lo, int32_t *hi)`.
   `timebase_acq()` keeps `pre`/`post` for `h` = 0 and calls the new function, so `test_timebase.c` still
   matches the sweep. Host test: the emulated cases above (generate them like `cal_cases.h`).
2. **`acq_of()`:** pass `hoff` to `timebase_trigger()` and to `cal_tdelay(..., hoff, &d)` (it is 0 today). In
   roll, use the pre/post last written (or simply `h` = 0's), and treat `h` as 50 for `1C` (`ROLL_START`
   already is that).
3. **`scope_set_hoff(int32_t h)`** (SCPI) and **`scope_hoff_step(int dir)`** (keys): clamp to the limits,
   set `hoff_ps = h × col_ps`; running → `setup_current()` (full setup, `10` = 1); stopped → the stopped window
   (`scope_deep_restore()`'s path, extended below); roll → store only. On a timebase change: `hoff =
   hoff_ps / col_ps(new)`, then clamp. Keys: 1 column per press first; acceleration and the centre detent
   later (UI only).
4. **Stopped pan:** keep, at stop, the capture's `f0`, `start` (`1C`) and `hoff`; window start in columns
   S = start·`f4` + (hoff − hoff_at_stop)·(col time ratio); write `1C` = S/`f4`, `60`/`61` as above, then `11`
   = 1. Do the non-interpolated timebases first (`f4` < 1: `24` stays the calibration value); at 5-100 ns
   also `24` = fine − (S mod `f4`).
5. **SCPI:** `:HORizontal:OFFSet <div>` → trunc(div × 25), clamp (stock: error 4 when clamped, value kept),
   `?` → `%.2f` of `h`/25 (replaces today's fixed `0.00`). `:DATa:WAVe:SCReen:HEAD?`'s `HOFFSET` = `h`.
6. Screen: the trigger marker on the top edge at column 150 − `h` (off-screen arrow beyond ±150, as stock's
   marker; *likely*), and the memory bar (`08023818`) if we draw one.

**Checks on the scope (Gen Out → CH1 loopback, 1 kHz square or a 1 MHz sine, Normal sweep, rising edge at 0 V):**

- 1 ms, 5 µs, 1 µs, 200 ns and 20 ns: `h` = ±25 and ±100 move the edge exactly 1 and 4 div (the screen read's
  index of the crossing moves by `h` × 2 values, two per column); `h` = ±1 moves it one column (at 20 ns, a
  fifth of a sample: look at the `24` part).
- The limits: −8 div at 1 ms shows the trigger at the right edge with the record start at the left; a large
  positive delay (`h` = 2500 at 1 ms = 100 ms delay) still triggers, with `15` = 0.
- 250 MS/s: an odd number of columns at 1 µs (`h` = 1 → `15` −10) and the even rounding at 200 ns (`h` = 1 →
  2 samples) leave no half-sample jitter.
- Stopped: pan ±1, ±7 and past the ends at 1 ms; the blank columns must match `60`/`61`, and `:DATa:WAVe:
  SCReen:CH1?` must follow the pan. Then zoom 1 ms → 500 µs → 5 ms while stopped.
- Roll at 100 ms (Auto): the offset must be ignored; leave roll and see the old offset back.

## Open questions

| Question | Check |
|---|---|
| **`f0` on the hardware at 5 ns, 200 ns and 2 µs.** The scope's `1E`/`22` there imply a samples-per-column float the emulator doesn't produce (`fpga-registers.md`, "Fast timebases on hardware": ~135888.9 at 2 µs). Pre/post at `h` = 0 matched, but every formula here multiplies `h` by `f0`, so stock's offset at those timebases may misbehave on the real scope. Our firmware should use the nominal `f0` | SWD: read `20001BF0` at those timebases; or set `h` = 1 there and log `15` with `fpgalog.py` |
| Does the FPGA place the trigger at pre-trigger sample `15` + the window's fixed start, so the edge lands exactly `h` columns left of centre at every timebase? | The loopback checks above |
| D′ is 64 (8K) or 32 (4K) samples longer than the record: what happens to the extra samples? | Deep read with a delayed trigger; compare `15` + `17` with `1A` |
| Stopped `24` at interpolated timebases depends on float rounding of the stored centre (+0x98: 3999.05 at 5 ns) | SWD: read +0x98 and `24` after Stop at 5 ns, then compare a pan of +1 column |
| `24` while waiting for a trigger in Normal sweep: stock redraws with `0804132C(1)` then reads `4A` (`080167E6`) | SWD log of a key press while READy |
| What the error 4 from the SCPI handler does to the reply (nothing is sent on a set) | `raw.py` with `:HORizontal:OFFSet -100` at 1 ms, then `*IDN?` |
