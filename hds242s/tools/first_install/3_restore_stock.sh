#!/usr/bin/env bash
# Way back: write stock V12.1's application range in bank 0 back from the full 1 MB backup of this unit.
# Checks first that bank 1 (0x08080000-0x080FBFFF) still matches the backup.
# Usage: ./3_restore_stock.sh path/to/hds242s_flash.bin
source "$(dirname "$0")/common.sh"
DUMP="$(readlink -f "${1:?usage: $0 hds242s_flash.bin (the full 1 MB backup)}")"
check_sum "$DUMP" c1b3ec08d978f9e5904e484b1a319e51ea2845190fc67b54a53548ecf12fb73e
cd "$HERE"
python3 tools/re/mcuflash.py --interface "$IFACE" --speed "$SPEED" restore-app --force "$DUMP"
