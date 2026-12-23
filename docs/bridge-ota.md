# The BLE bridge and its updates without USB (2026-11-23)

The bridge is the ESP32-C3 inside the scope (`bridge/`, ESP-IDF, MIT): BLE Nordic UART Service on one side, the scope's
USART0 on the other. Build `tools/idf.sh bridge build`; the first install is over the C3's USB (`tools/idf.sh bridge flash`,
scope on, else the C3 sleeps); later ones over BLE with `tools/c3update.py bridge/build/ble_bridge.bin` (this repo's .venv).

Once the C3 is installed in the scope, USB is out of reach. The bridge needs a wireless update path, and a way back
if an update goes wrong.

**Status (2026-11-23): working on the scope's C3.** `bridge/` has the two-slot layout
(`partitions.csv`), bootloader rollback and the update service (`main/ota.c`); host side `tools/c3update.py`.
Tested over the air: normal update (564 kB in 18 s, ~31 kB/s), rollback of an image that fails its self-test, and
a wrong SHA-256 rejected, each leaving the bridge on confirmed firmware and the meter reading over BLE. Not yet
tested: a dropped link mid-transfer (Tests, 4); the owner decided not to (2026-11-24). No pairing (Security: decided,
risk accepted). Updates over BLE are in use (the bridge has been updated this way since 2026-11-24, latest 2026-11-30).

- **Erase as you go.** `esp_ota_begin` with the image size erases it all up front: seconds with the flash busy,
  and the BLE link dropped (supervision timeout) before `READY`. `OTA_WITH_SEQUENTIAL_WRITES` erases each sector
  just before writing it; same speed, link stays up.

## Recommendation: BLE update, with rollback

- **Same radio and tools as today.** A second GATT service on the bridge, and a host script built on `bleak` like
  `hds25s_ble.py` (`tools/c3update.py`). No Wi-Fi, so no credentials and nothing extra to keep in the build.
- **Speed.** The image is ~525 kB. With MTU 247 and writes without response, expect roughly 20–40 kB/s from macOS,
  so 15–30 s per update. Request 2M PHY if macOS accepts it.
- **Flash layout.** Replace the single `factory` partition with `otadata` + `ota_0` + `ota_1` (1.5 MB each on the
  4 MB flash). ESP-IDF's `esp_ota_*` API writes the inactive slot and switches on success.
- **Rollback.** `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`: a new image boots "pending verify" and must prove itself
  (BLE up, scope answers `*IDN?` over the UART) before `esp_ota_mark_app_valid_cancel_rollback()`. If it crashes or
  never confirms, the next boot returns to the previous image.

## Protocol (as built)

Service `a7f2c4e0-5b1d-4c8e-9f3a-2d6b8e1c0001`: control `…0002` (write, notify; text) and data `…0003` (write
without response: 4-byte little-endian offset, then bytes).

| Host writes (control) | Bridge notifies |
|---|---|
| `BEGIN <size> <sha256 hex>` | `READY <max bytes per data write>` (sectors are erased as data arrives) |
| data at offsets 0..size | `ACK <bytes received in order>` every 2 kB, at the end, and once on resent or lost data |
| `END` | `OK rebooting into <slot>`, then reboots; or `ERR <why>` (size, SHA-256, image check) |
| `ABORT` | nothing; the running image is untouched |
| `VERSION` | `VERSION <app version> <running slot> <confirmed\|pending>` |
| `STATS`, `STATS CLEAR` | The bridge's own counters (`diag.c`, kept in RTC memory across resets and deep sleep), eight lines `STATS 1`..`STATS 8` (power, uart, notify, ble, link, flow, mem, reply), then `STATS END`; never forwarded to the scope. `tools/c3update.py --stats [--clear]` |

- The host keeps at most 4 kB in flight; with no ACK for 2 s it resends from the last ACK.
- During an update the bridge holds a power-management lock (no light sleep). A disconnect aborts it.
- After the reboot, a new image runs a self-test before anything else: the scope must answer `*IDN?` over the
  UART (an `OWON,HDS...`, `FreeHDS,HDS...`, `OpenHDS,HDS...` or `OpenScopemeter,HDS...` identity, so stock, FreeHDS (also under its old names) and its loader
  all pass; never an `OpenOSC,` identity, not even the main images of 2026-12-11, which answered as one for a few hours),
  and BLE must start. Then it marks itself confirmed; otherwise it reboots, and the bootloader returns to the
  previous slot. The scope must be on for an update.

## Tests

On the scope's C3, scope on:
1. `c3update.py --version`.
2. Update with the normal build: lands in the other slot, confirmed.
3. Rollback: `idf.sh bridge -B bridge/build-fail -DSELFTEST_FAIL=1 build`, then
   update with `build-fail/ble_bridge.bin`: it must come back in the old slot.
4. Dropped link: switch Bluetooth off on the Mac mid-transfer; the old image keeps running; the update works again.
5. Wrong SHA-256 (edit the script's digest once): `ERR sha256 mismatch`.

## Clock (built 2026-12-03)

The scope keeps no time while it is off (no 32 kHz crystal: [internals.md](internals.md#clock)); the bridge stays powered and
its clock runs on in deep sleep (ESP-IDF's `gettimeofday`, on the RTC timer from the internal RC: it drifts, so a host's newer
setting always wins). Its offset and *stamp* (the UTC at which a host set the time; 0 = none) are in RTC memory, lost only
with power. The one exception to the bridge's transparency (owner, 2026-12-03): with no BLE host connected and the scope's
line high, `clock_task` sends `:SYST:CLOC:SYNC? <utc>,<offset>,<stamp>` 2 s after the bridge starts (the scope's power-on
wakes it), 2 s after a host leaves, and every 10 min; the scope keeps the newer stamp and replies with its time, which
`uart_task` takes up to its line end and never forwards (`bridge/main/clocksync.h`). A reply with a stamp as new as the
bridge's or newer is adopted. Up to three tries, 1 s each, when the reply is not a sync reply (the loader's `error`); twenty at the start, since the
scope's boot outlasted the first three (2026-12-03: a power cycle left the scope without time until the next sync; with
twenty, the next power cycle brought it back unasked, about 3 s behind the Mac after the scope had been on 3 min).
`tests/test_clocksync.c` runs the header against the scope's real command. Checked on the scope: the bridge, updated, took the
scope's time at its start and normal traffic followed.

**Drift while off (2026-12-04).** Overnight on the 136 kHz RC the clock gained 341 s in 6.1 h (1.55 %). ESP-IDF calibrates
that RC against the 40 MHz crystal while awake but drops the RTC supply to about 0.6-0.8 V in deep sleep, so the rate in
sleep differs (the datasheet gives no accuracy or drift figure for either RC). Two changes, both app-only (the bootloader
keeps the slow clock the app chose): the slow clock is the 17.5 MHz RC / 256 (`sdkconfig.defaults`; ESP-IDF calls it
steadier, about 5 µA more in deep sleep, owner: acceptable), and the bridge learns the error that remains
(`bridge/main/clockrate.h`, tested in `test_clocksync.c`). It notes its time when deep sleep starts and at wake takes
`ppm / (1e6 + ppm)` of the time slept off, before the first sync; a sync that brings a newer stamp (a host set the time)
turns its error over at least 2 h of deep sleep since the last setting into the new rate, kept in RTC memory and NVS
(namespace `clock`, one key per slow clock source: `ppm_8md256`, `ppm_rc`). Not done yet, pending the first nights'
numbers: an external 32 kHz crystal (GPIO0/GPIO1, case open), waking now and then to recalibrate, and the host tools
setting the time on every connect.

## Signal level (built 2026-12-06)

OpenOSC's `SYST:WIRE:RSSI?` answers `wifi,ble,apClients` in dBm, the scope reporting what its Wireless Module measured.
Here only the bridge knows the BLE level, and the scope answers the query (owner, 2026-12-06: the bridge need not be
strictly transparent, but it answers no command itself, so the scope's replies stay in order). When a host's line is
`SYST:WIRE:RSSI?` alone (either form, any case, a leading `:`; under 24 characters), `nus_access` appends the link's
level from `ble_gap_conn_rssi` (a local HCI read on the host task, no radio traffic) before the line end, as
`SYST:WIRE:RSSI? -67`; the scope replies `NAN,-67,0` (`src/zoyi_scpi.c`). Over USB, with an older bridge or when the read
fails (HCI's 127), nothing is appended and the reply is `NAN,NAN,0`. A query inside a `;` line is passed on untouched.
The matching is `bridge/main/rssitag.h`, run against the scope's command in `tests/test_zoyi_scpi.c`. Fyfar's OpenOSC Panel asks
every 5 s over Bluetooth (from its 0.23.7 level, which `SYST:CAP?` `OPENOSC=` gives the fork), shows the level in its status bar and warns at -81 dBm or a poll slower
than 1 s ([panel.md](panel.md)). Order: the scope first (it answers with or without the level), then the bridge.
Checked on the scope (2026-12-06, both updated over BLE): `NAN,NAN,0` with the old bridge, then `NAN,-75,0`, `-74`, `-75`
with the new one at the desk; `SYST:WIRE:RSSI?;*IDN?` passed on untagged. The panel's status bar and warning were not
looked at in a browser.

## Binary replies (built 2026-12-11, host-tested; not yet run on the scope)

So that a BLE host, Fyfar's OpenOSC Panel among them, gets binary replies as USB gives them. The scope sends every
binary reply on USART0 as one line `B64 <padded base64>\r\n` ([scpi.md](scpi.md#over-ble-usart0)); before 2026-12-11 the
bridge passed those lines on and the host decoded them. The scope is unchanged: on the UART the base64 keeps a reply one
line whatever its bytes, and the bridge's line-end decisions (30 ms or 250 ms awake, the reply count below, the clock sync's
capture) rest on that. Now `uart_task` decodes them (`bridge/main/b64rx.h`): a line that starts with `B64 ` reaches the
host as its decoded bytes, without the line's own `\r\n`; every other line passes untouched (text keeps its `\r\n`). So a
block arrives as `#<d><len><data>\n`, the `\n` the scope sends after a block over USB too, and `DISP:DATA? PNG` as the bare
PNG, ending at its IEND chunk.

- **Where.** In `uart_task`, after the clock sync's capture and before the FIFO: the FIFO and the radio then carry the
  decoded bytes (3/4 of the line's: a 10 KB PNG is 10 KB over the radio, not 13.3; `test_flow_link`'s 150 KB reply needs
  7.7 s of a 20 kB/s radio instead of about 10 s), the XON/XOFF levels measure what the radio still has to carry, and
  `notify_task` stays a plain copier. The awake decision and the reply count read the raw UART bytes, where a `\n` always
  ends a line.
- **Streaming, small.** About 12 bytes of state and a 1 KB output buffer beside `uart_task`'s 1 KB read buffer; a line of any
  length (a 40 KB PNG is a 54 KB line) arrives in any pieces. A held `B6` that turns out to be text goes out with the next
  byte, so the output is at most 3 bytes longer than the input of one call.
- **Damage.** A stray character, a line cut inside a quad, or bytes the UART lost (driver ring or hardware FIFO overflow)
  in a `B64` line: what was decoded has gone out, the rest of that line is dropped, and the next line starts in step;
  counted in `STATS 8` (`b64_lines`, `b64_bad`). A host reading a block by its length then times out instead of taking the
  next reply's bytes; an old bridge's host caught the same damage as a failed base64 decode.
- **Hosts.** `tools/host/hds25s_ble.py` frames a raw block (by its length, with the `\n`) and a PNG (by its chunks), and still
  decodes the `B64` lines of an older bridge; `oscupdate.py --ble` reads only text. Order: the bridge alone (the scope is
  unchanged), with the host library (`tools/host/`) updated before or with it: an older `hds25s_ble.py` reads a raw block as data that
  ends at a 0.25 s pause.
- **Tests.** `bridge/test/test_b64rx.c` (ctest `bridge_b64rx`: every length's padding at every split, text and blocks mixed
  in pieces of 1-300 bytes, damage and loss), and `tests/test_flow_link.c` runs the scope's real `uart_scpi.c` through it:
  the host gets the 150 KB reply byte for byte as USB sends it.

## Slow replies (built 2026-12-11, host-tested; not yet run on the scope)

The bridge light-sleeps between BLE events with no UART wake: a host's write keeps it awake 2 s, cut to 30 ms after the last
reply byte at a line end (250 ms mid-line). A reply that started later than 2 s was lost; our old panel sent an empty line
every second to keep the bridge up, upstream's sends nothing. Now the bridge stays awake while a host's query waits for its
reply (`bridge/main/replywait.h`):

- **What is owed.** `nus_access` reads the host's lines as the scope will (`src/scpi.c`): a line gets one reply line, its `;`
  parts joined, exactly when one part's header (its first word) ends in `?`, unknown queries included (`error`). `;` inside
  quotes does not split; `?` as a parameter (`SYST:MODE ?`) is a setter; a line over 256 characters is dropped by the scope,
  unanswered, and owes nothing. `uart_task` pays one off for each `\n` the scope sends toward the host.
- **Bound: 10 s** after the last query line out or reply line in (`REPLYWAIT_MS`), and, once a reply is in with lines still
  owed, 20 s after the oldest of them (`REPLYWAIT_ALL_MS`; 2026-12-21, host tests only). A reply doesn't say which line it
  answers, so a line never answered left one owed behind every later reply, and a host polling more often than every 10 s
  kept the bridge awake for good. 20 s leaves two slow replies in turn their 10 s each; the newest line has its 10 s
  whatever came before it. Only a host that keeps lines queued without a gap for 20 s, one of them never answered, loses the wait early, and with
  it a slow reply due just then. Auto Setup runs in the background (the AUTO
  key), so no query waits out its 15 s; the slowest replies are the loader's `:LOADer:END?` (`oscupdate.py` gives it 10 s)
  and a screenshot (0.3-0.9 s). A wait that runs out is given up and counted (`STATS 8 wait_expired`); a connect or
  disconnect clears it. While anything is owed, every awake deadline (`awake_for`) is at least the wait's.
- **Power.** Unchanged for setters, for replies that come within 2 s (all but a few) and between commands. A query that
  never gets its reply (lost on the line, dropped as `-363`) costs 10 s awake instead of 2 s, at most 20 s under a host's
  polling. A reply of several lines
  (`LOG?`) is paid off at its first line, then the old 30 ms rule holds.
- **Tests.** `bridge/test/test_replywait.c` (ctest `bridge_replywait`: lines, splits, the bounds, a lost line under polling, the ms clock's wrap) and
  `tests/test_zoyi_scpi.c` (the rule against `scpi_execute` on 20 lines).

## Scope UART rate: one fixed rate, 1.5 Mbaud since 2026-12-03

**1,500,000 baud since 2026-12-03** (loader V13; scope first over USB, then the bridge): a BLE read of the scope's screen
view fell from 85-93 ms to 39-64 ms, a two-channel record from about 1 s to 0.35-0.42 s; `baudtest.py` 5/5 shots, no drops,
an XOFF pause on a record with no loss. Exact divider on the GD32 (`0x50`); the C3's RX FIFO interrupt at 32 bytes; flow headroom
6 KB and an early second XOFF (`flow.h`). 2 Mbaud would gain about 3 ms a read and halve the margins. The history below is of 460800.

### 460800 (built 2026-11-30)

The bridge-to-scope UART was 115200 and the limit of everything bulk: a screenshot (153,608 bytes as 204,816 base64 characters)
took 18 s, 97 % of the line's 11,520 bytes a second, and a BLE update of the 184 KB image 31 s, of which the lines (1,076 of 255
characters) were 24 s, flash about 4 s and the 46 acknowledgements about 2 s. The radio was not the limit: the bridge's own update
path moved 31 kB/s (564 kB in 18 s), more than the UART's 11.5 kB/s; connection interval and MTU are in `STATS 4` (`itvl`, `mtu`) but
were never recorded. **Now both ends run 460800 from start-up** (owner, 2026-11-30: in development, nothing deployed to mix):
`bridge/main/link_baud.h` (`LINK_BAUD`) and `src/uart_baud.h` (`UART_LINK_BAUD`), compared by
`tools/check_layout.py` (ctest `layout`). No negotiation, lease or control command. The scope's side receives and sends by DMA
(`docs/scpi.md` "Link rate"). Rates: the GD32 divides 120 MHz (460800 is BAUD `0x104`, +0.16 %), the C3 its 40 MHz XTAL (-0.002 %,
ESP-IDF knowledge, not measured): within 0.3 %, far inside a frame's 3-4 %. Expected: an update 12-14 s (lines 6 s, flash 4 s, acks
2 s; 14 s if the radio carries only 31 kB/s), a screenshot 4.5-7 s: **the scope's TX has no flow control**, so the radio has to carry the
screenshot's 46 kB/s or the bridge's 8 KB UART ring (0.18 s) overflows and `notify` drops after 0.6 s of full BLE buffers; `baudtest.py`
shows it (`dropped_*`, `ring_peak`, `fifo_ovf`). 921600 is an experiment, not the default (92 kB/s of radio; the update gains under
2 s): build both ends with it (`tools/idf.sh bridge -DLINK_BAUD=921600 build` then `c3update.py`; scope `cmake -DUART_BAUD=921600`), run
`baudtest.py`, build back. The bridge's deep sleep, its `1 ms low` scope-off check and the self-test are unchanged (a character is never
low for 1 ms at any of these rates). `STATS 2` shows `baud=`.

**Deployment, scope first** (the two must match, and the bridge's self-test depends on it): 1. the scope's main image over BLE at the old
rate (`oscupdate.py --ble`, the bridge still at 115200); it reboots at 460800 and writes loader V9 into the spare slot about 5 s later (a
second boot for stage 0 to take it). From here the bridge cannot reach the scope; use USB. 2. The bridge image over BLE (`c3update.py`
does not use the UART); its self-test asks the scope's main image `*IDN?` at 460800 (`OWON`, `FreeHDS`, `OpenHDS` and `OpenScopemeter` identities
pass, the loader's too) and rolls back by itself if there is no answer, so the scope must be in its main image, not a loader. Recovery:
the scope over USB at any time (`oscupdate.py`); the bridge over BLE (its OTA is independent of the UART), or a rollback.

**Hardware checks, in order** (assumptions marked in the scope repo's `docs/todo.md` item 20): 1. scope main image update over BLE
(the last at 115200), power-cycle, `oscm.py status` over USB works. 2. `c3update.py bridge/build/ble_bridge.bin`:
`--version` shows the new slot confirmed (not rolled back), `--stats` shows `baud=460800`. 3. `python tools/baudtest.py`: 5/5 screenshots
whole, 4.5-7 s each, `dropped_bytes=0`, `fifo_ovf=0`, scope framing and overrun flags 0; a failure with `ring_peak` near 8192 or
`dropped_*` above 0 is the radio, with scope flags above 0 it is the scope's receive. 4. `oscm.py slots` shows 9 and 9, then
`oscupdate.py --ble` of the image already installed: 12-14 s, 0 resent. 5. Only then 921600, if wanted. If a step fails, the scope is reachable
over USB and the bridge over BLE; going back needs both ends rebuilt with 115200 (`-DUART_BAUD=115200`, `-DLINK_BAUD=115200`).

## Flow control, the UART FIFO and the link requests (built 2026-11-30, host-tested; not yet run on the scope)

The first run at 460800 (`baudtest.py`) lost every screenshot: 0 of 5 whole, `ring_peak` 8192 (full), `fifo_ovf` 9, `notify.ok` 3,275,
`enomem_retries` 2,306, connection interval 30 ms, MTU 247. The radio carries less than the line, and the scope's TX had no flow control.

- **XON/XOFF toward the scope** (`main/flow.h`, tested by ctest `bridge_flow` (`bridge/test/test_flow.c`) and, with the scope's real code,
  `tests/test_flow_link.c`). The UART driver's 8 KB ring is emptied by the UART task into a FIFO (below); the
  FIFO's level decides: **XOFF (0x13) at or above `high` = size - max(3 KB, size/8), XON (0x11) at or below `low` = max(1 KB, high/4)**.
  What can still arrive after an XOFF: the scope's main-loop pass before it sees the byte (a few ms, 0.5 KB per 10 ms), up to 0.25 KB
  the bridge's own TX had queued ahead of it, and this side's check interval (events, and every 10 ms while paused): about 1.3 KB, so
  the 3 KB floor of headroom is twice that, with the driver ring behind it. While holding the scope the bridge repeats XOFF every
  250 ms (the scope ends a pause by itself 1 s after the last XOFF), and after letting go it repeats XON twice, 250 ms apart. **Flow
  bytes are sent only after the FIFO first passed `high`**, never for a short reply: an image that does not know them (an older
  scope image) is not disturbed by every command, and the OTA self-test's `*IDN?` never meets one.
- **The FIFO** (`main/fifo.h`, `fifo_setup()`): after BLE has started, as large as the heap allows, up to 16 KB (owner, 2026-11-30: a PNG screenshot or deep record is at most about 13 KB of base64,
  so it needs no pause; XON/XOFF covers the 40 KB worst case), in 4 KB steps, always leaving 48 KB of free heap (more BLE
  connections, OTA, light sleep's CPU retention, which allocates 1.7 KB when it prepares to sleep: `CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP`,
  dynamic strategy); never below 8 KB (a block `fifo_reserve()` takes from the heap before BLE starts, kept when no larger one fits and freed otherwise; it was a static 8 KB block that sat unused beside the heap one). Light sleep keeps all the C3's SRAM, so a large block
  does not conflict with it (ESP-IDF's sleep documentation; unchecked on this build). Its size, the free heap at that moment and the
  heap's minimum are in `STATS 7` (`mem`) and the boot log. Two tasks: `uart` (priority 12) takes the driver's ring into the FIFO and
  never blocks on the radio; `notify` (11) sends the FIFO out one MTU at a time and keeps the sleep lock while it drains.
- **A 1 kHz FreeRTOS tick** (`sdkconfig.defaults`): a notification that finds the BLE buffers full retried every 10 ms (100 Hz); now every
  ms. The idle-before-sleep threshold stays 30 ms (30 ticks). A guess at what limited the 20 kB/s: the retry delay was a third of a
  30 ms interval.
- **Link requests** (`link_request()`, 1 s after each connection, 0.7 s apart, one at a time because the link layer runs one procedure
  at a time): 251-byte data packets (`ble_gap_set_data_len(251, 2120)`), the 2M PHY (`ble_gap_set_prefered_le_phy`, 2M only), and a
  connection interval of 7.5-15 ms, latency 0, 4 s supervision (`ble_gap_update_params(6, 12)`). What the stack returned is `STATS 5`
  (`rc_dle`, `rc_phy`, `rc_itvl`: 0 means the request was sent, not that the central agreed) and what the central granted is `phy`
  (tx*16+rx: 34 = 2M/2M, 17 = 1M/1M), `dle_tx`/`dle_rx` (octets), `itvl` (1.25 ms units; 12 = 15 ms) and, in `STATS 4`, `conn_updates`. A
  refusal or no answer leaves the link as it is; nothing here is waited for. Apple's guidelines ask for an interval of at least 15 ms
  and a maximum 15 ms above the minimum, so macOS may ignore a 7.5 ms minimum (guess: it commonly grants 15 ms).
- **`STATS 5`-`7`**: `link phy dle_tx dle_rx rc_dle rc_phy rc_itvl itvl`; `flow xoff xon repeats pause_ms_max fifo_peak fifo_drop high low`;
  `mem fifo heap_at_fifo heap_free heap_min largest_block`.

**Deployment** (both orders pass the bridge's OTA self-test: it asks `*IDN?`, and the answer is short; **the scope first is
the safe one**): 1. the scope's main image over BLE (`oscupdate.py --ble`): the bridge, old or new, is transparent to it; the scope strips
flow bytes, pauses at XOFF and, about 5 s after boot, writes loader V10 into the spare slot (`oscm.py slots`: 10 and 10 after a second
boot). 2. The bridge over BLE (`c3update.py`): its self-test talks to the new scope's `*IDN?`. A new bridge with an old scope works until
a reply large enough to pass `high` (a screenshot): then XOFF bytes land in the scope's line ring and spoil the next command, and the
screenshot loses data as before. So do not take screenshots between the two steps. Recovery as before (USB for the scope, BLE or rollback
for the bridge).

**Expected**: the scope sends a screenshot in 4.5 s (46 kB/s of base64); the host has all of it when the radio has carried 205 KB: 10 s at
20 kB/s, 6.8 s at 30 kB/s, 4.6 s at 45 kB/s. With a FIFO of 64 KB or more and a 20 kB/s radio the scope is not paused at all, or once.

**Hardware checks, in order** (the counters to read are those of `baudtest.py`'s last two lines; the scope's checks are
`docs/todo.md` item 21): 1. scope image, then `c3update.py --version` after the bridge image (confirmed, not
rolled back). 2. `c3update.py --stats`: `mem fifo=` (16384 expected, owner 2026-11-30: screenshots are PNGs of <= 13 KB base64, 10 KB decoded since 2026-12-11; if less, say how much heap BLE left: `heap_at_fifo`,
`heap_min`), `link` after a BLE session. 3. `python tools/baudtest.py`: 5/5 whole; `notify.dropped_bytes` 0, `uart.fifo_ovf` 0,
`uart.buf_full` 0, `flow.fifo_drop` 0, the scope's pause timeouts 0; `flow.xoff` 0 or a few, `link.phy` 34, `link.dle_tx` 251, `ble.itvl` 12
(or 24 if the central ignored the request), and the seconds per shot against the expected times above. 4. A pause that matters: the
same run with an 8 KB FIFO (build with `FIFO_TARGET` lowered) shows `flow.xoff` above 0 and still 5/5 whole.

## Security

The bridge accepts any BLE connection, so anyone in range could flash it. **Decided (owner, 2026-11-24): no pairing**;
a hobby project, risk accepted. If that changes: LE Secure Connections pairing with a passkey before the update
service accepts writes; stronger, signed images (ESP-IDF secure boot v2 or app signature checking), which is heavier
and needs key handling.

## Alternatives considered

- **Wi-Fi update on demand** (a BLE command makes the C3 join Wi-Fi and pull the image over HTTP from the Mac):
  faster (seconds), but needs Wi-Fi credentials on the device, adds ~300 kB of Wi-Fi stack to every build, and
  more peak current during the update.
- **Espressif's `ble_ota` component** (esp-iot-solution, component manager): ready-made, with an app. Worth
  checking before writing our own; our protocol is small, though, and a custom one fits the existing host tools.
- **A physical way in**: route the C3's USB to a hidden connector, or a 3-pin UART boot header reachable from the
  battery door. Not isolated while connected, but the only recovery if both images fail.

## Order of work

1. **Before the case is closed:** flash, over USB, a build with the OTA partition table and rollback enabled. The
   partition table can't safely be changed over the air later.
2. Update service and `tools/c3update.py`; test on the spare C3: normal update, update over a dropped link
   (resume), a deliberately broken image (rollback), wrong SHA-256 (rejected).
3. Pairing or signing (Security).
4. Then the same tests on the scope's C3 before installing it.
