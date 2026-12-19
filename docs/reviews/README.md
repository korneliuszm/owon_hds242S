# Reviews

One row per review. Each review file states at its top which commit(s) it read.

**Rule:** every review records the commit(s) it read, and the next review of that kind covers only
`git diff <recorded commit>..HEAD` plus a re-check of the findings still open in the previous one.

| Date | Kind | Commit reviewed | File |
|---|---|---|---|
| 2026-11-30 | Codebase (architecture, size, tests, bugs, docs) | Hardware-OpenHDS `9f322f26d8b36a286fd03bc7d306578b82c3da0e`; Tools-Bench `9130a89b20fb5e5bb751be8e4f044636e3199108` (host side) | removed 2026-12-01 (fixed; tag `v0.9`) |
| 2026-11-30 | OpenOSC pull requests and issues | OpenOSC main `b6f90b3`, then the delta to `2ada125` (the file's "Read at" lines) | removed 2026-12-01 (tag `v0.9`); conclusions in [../openosc-compare.md](../openosc-compare.md) |
| 2026-11-30 | OpenOSC user interface comparison | OpenOSC main `83af8b8` (the file's "Read at" line) | [../openosc-compare.md](../openosc-compare.md) |
| 2026-12-01 | Day review (Fable): firmware and hds25s tools | Hardware-OpenHDS `63d4a6b~1..7c12380`; Tools-Bench `f968ea8~1..84ad4f0` | not saved; fixes in 0.8 and 0.9 (CHANGELOG) |
