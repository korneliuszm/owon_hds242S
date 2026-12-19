#!/usr/bin/env bash
# Step 1: back up the SPI0 data flash (stock's drive) over SWD, read twice and compared.
# Read only. Ends with a core-only reset: the scope restarts into stock (power hold kept high).
source "$(dirname "$0")/common.sh"
need arm-none-eabi-as
cd "$HERE"
python3 tools/re/spiflash.py --interface "$IFACE" --speed "$SPEED" dump spi0
ls -l out/firmware/dataflash.bin && cp out/firmware/dataflash.bin hds242s_v12.1_dataflash.bin
echo "OK: hds242s_v12.1_dataflash.bin (send it over)"
