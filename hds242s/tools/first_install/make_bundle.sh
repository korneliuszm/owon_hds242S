#!/usr/bin/env bash
# Build the first-install bundle for the owner: install.bin from build-v12 plus the scripts and the SWD tools.
# Usage: hds242s/tools/first_install/make_bundle.sh OUTDIR   (from the repo root, after building build-v12)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
OUT="${1:?usage: $0 OUTDIR}"
mkdir -p "$OUT/tools/re"
cp "$ROOT/build-v12/install.bin" "$ROOT/build-v12/app.bin" "$OUT/"
(cd "$OUT" && sha256sum install.bin > install.bin.sha256 && sha256sum app.bin > app.bin.sha256)
cp "$ROOT/tools/re/mcuflash.py" "$ROOT/tools/re/spiflash.py" "$ROOT/tools/re/spi_xfer.S" "$OUT/tools/re/"
cp "$(dirname "$0")"/{common.sh,1_backup_dataflash.sh,2_install.sh,3_restore_stock.sh,INSTRUKCJA.md} "$OUT/"
chmod +x "$OUT"/*.sh "$OUT"/tools/re/*.py
echo "bundle in $OUT (built from $(git -C "$ROOT" rev-parse --short HEAD))"
