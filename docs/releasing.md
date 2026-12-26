# Releasing

The rules for versions, tags, releases and history, moved out of [AGENTS.md](../AGENTS.md) on 2026-12-19 to keep that
file short. Paths are from the repo's root.

- **Versions and tags only at a release** (owner, 2026-12-01): changes collect under "Unreleased" in `CHANGELOG.md`. A
  release starts with a Fable review from the last one's commit, its fixes committed and logged in `docs/reviews.md` (owner,
  2026-12-04); then it bumps `VERSION` (`main.c`), tags `v<version>` and makes a GitHub release with `app.bin`, `install.bin`, `install-1mb.bin`
  and the bridge's `ble_bridge.bin` built from the tag, their SHA-256 in the notes (the pair must match). Build them in a
  `git archive` copy, the bridge with that copy as the current directory and `IDF_PATH` set (`idf.sh` takes the firmware
  folder from the current directory and the SDK from beside the script).
  **Our FPGA image** (owner, 2026-12-21): from the release's commit, `tools/gw_build.py --top fh_bench_top --commit <hash> --seed <n>`
  (the first seed that meets timing and passes `drivers.py`), then `tools/gateware.py pack ... --build <ID>`, published as
  `freehds-fpga-<version>.fpga` with its SHA-256, the seed and the build ID in the notes, never in git. A release whose gateware is
  unchanged may carry the last one's image again. The notes say on which models it ran (so far the HDS242S; the HDS25S untested).
  **Then the page:** `gh workflow run flasher-pages.yml --ref main`, once the GitHub release is published, so the browser flasher
  carries its files (only `main` may deploy; a release's own event runs on the tag and would be refused); check
  `https://jlpoltrack.github.io/FreeHDS/release/release.json` shows the new version. Other tags only mark archives (`pre-squash-*`,
  `layout-v1-migration`, `layout-v2-migration`).
  **Version format X.Y.Z from 0.15.0** (owner, 2026-12-03: one scheme across repos, as ECK and GPIB-Adapters): `VERSION`
  is `"X.Y.Z"`, tags `vX.Y.Z`, CHANGELOG headings `## X.Y.Z (date)`, GitHub release titles "FreeHDS vX.Y.Z" (as ECK's
  "ECK vX.Y.Z"). Tags v0.7-v0.14 keep their names, and tools keep accepting X.Y: units in the field report it.
- **The README's pictures, every release** (owner, 2026-12-25): with the release's firmware on a scope, run
  `.venv/bin/python tools/readme_shots.py` (1X probe from Gen Out to CH1), look at all four, and put the model and version in the
  caption under them. They go into the release's commit. Reason: they still showed 0.19.0's screens at 0.24.0.
- **History: one commit per release** (owner, 2026-12-04, as ECK): commit work between releases as normal commits; the
  release squashes every commit since the last tag into `FreeHDS vX.Y.Z: <summary>` (body: the squashed subjects),
  tags it (annotated, the same title) and force-pushes `main` and the tag. First `git bundle create
  backups/git-history/pre-squash-<date>.bundle --all` and a `pre-squash-<date>` tag on the old head (a second that day:
  `<date>b`; it keeps the hashes the docs quote reachable); then fix those hashes (`docs/reviews.md`).
