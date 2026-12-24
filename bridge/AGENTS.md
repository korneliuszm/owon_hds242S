# Agent guide: BLE bridge

Rules for `bridge/`, moved out of the root [AGENTS.md](../AGENTS.md) on 2026-12-19 to keep that file short. The root's
rules apply here too. Paths below are from the repo's root.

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
  header ending in `?`) until its reply line is in, at most 10 s (20 s from the oldest owed line once replies come); with nothing owed, reply data cuts the wait to 30 ms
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
