#!/usr/bin/env bash
# Read the HDS242S FPGA flash (GD25Q16, 2 MB) over SWD with a J-Link, twice, and compare.
# Scope on and running on its battery; probes and USB unplugged from the scope.
set -euo pipefail
cd "$(dirname "$0")"
OUT="${1:-$PWD/out}"
mkdir -p "$OUT"
for pass in 1 2; do
    echo "== pass $pass"
    openocd -f interface/jlink.cfg -c "transport select swd" -c "adapter speed 1000" \
        -c "set CPUTAPID 0" -f target/stm32f1x.cfg -c "reset_config none" \
        -c "set outdir $OUT" -c "set pass $pass" -f spiread.tcl
    cat "$OUT"/p${pass}_*.bin > "$OUT/fpga_flash_pass$pass.bin"
    rm -f "$OUT"/p${pass}_*.bin
done
ls -l "$OUT"/fpga_flash_pass*.bin
if cmp "$OUT/fpga_flash_pass1.bin" "$OUT/fpga_flash_pass2.bin"; then
    cp "$OUT/fpga_flash_pass1.bin" "$OUT/hds242s_fpga_flash.bin"
    echo "IDENTICAL -> $OUT/hds242s_fpga_flash.bin"
    head -c 64 "$OUT/hds242s_fpga_flash.bin" | od -An -tx1
else
    echo "The two passes differ: do not use them." >&2
    exit 1
fi
