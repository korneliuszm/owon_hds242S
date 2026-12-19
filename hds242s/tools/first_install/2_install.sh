#!/usr/bin/env bash
# Step 2: install FreeHDS (install.bin) into 0x0800D000-0x0807FFFF over SWD. The bootloader (below 0x0800D000),
# flash bank 1 (stock's application tail) and Owon's pages from 0x080FC000 are never written.
source "$(dirname "$0")/common.sh"
cd "$HERE"
check_sum install.bin "$(cut -d' ' -f1 install.bin.sha256)"
python3 tools/re/mcuflash.py --interface "$IFACE" --speed "$SPEED" write-app install.bin
