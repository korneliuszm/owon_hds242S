#!/bin/zsh
# Everything CI leaves out, before a release: the ARM build, every host test (labelled "full" included) with clang and
# GCC, the stock boot comparison, the BLE bridge's build (ESP-IDF, tools/idf.sh) and the browser flasher's checks (npm). Needs out/firmware/ (the unit's dump), .venv (tools/requirements.txt) and Verilator (OSS_CAD_SUITE): it fails without the last two.
# Usage: tools/release_check.sh [--allow-no-dump] [work_dir]   (default build/release-check, kept so reruns only rebuild what changed)
# --allow-no-dump (before a merge): without the HDS25S dump, skip the stock boot comparison and say so. Never for a release.
set -e
allow_no_dump=0
if [[ $1 == --allow-no-dump ]]; then allow_no_dump=1; shift; fi
root=${0:A:h:h}
work=${1:-$root/build/release-check}
gcc=${GCC:-/opt/homebrew/bin/gcc-16}
mkdir -p "$work"

print "== ARM build (warning-free)"
cmake -S "$root" -B "$work/arm" -DCMAKE_BUILD_TYPE=Release -DBENCH_E6=OFF -DBENCH_GROUPS= > /dev/null  # bench builds never ship
arm=0
cmake --build "$work/arm" --parallel > "$work/arm.log" 2>&1 || arm=$?  # its status, not a pipe's (an error once passed)
grep -E "warning|error|install.bin:" "$work/arm.log" || true
if (( arm )) || grep -q -i "warning" "$work/arm.log"; then
  print "ARM build failed or has warnings"
  exit 1
fi
if grep -a -q "+bench" "$work/arm/app.bin"; then
  print "app.bin is a bench build (its version carries +bench): reconfigure without the bench options"
  exit 1
fi

# Both compilers at once. Each builds every test; those on the gateware's model (label "model"), which take most of the
# time simulating the same clocks, run with the first alone.
host() {
  local cc=$1 dir=$work/host-${1:t}
  shift  # the rest: ctest's options
  cmake -S "$root/tests" -B "$dir" -DCMAKE_C_COMPILER="$cc" > /dev/null
  cmake --build "$dir" --parallel > "$dir.build.log" 2>&1
  ctest --test-dir "$dir" --parallel 8 --output-on-failure "$@" > "$dir.test.log" 2>&1
}
print "== host tests, all labels, clang and ${gcc:t} side by side"
host cc &
p1=$!
host "$gcc" --label-exclude model &
p2=$!
s1=0
s2=0
wait $p1 || s1=$?
wait $p2 || s2=$?
for cc in cc "$gcc"; do
  grep -E "tests passed|Total Test time" "$work/host-${cc:t}.test.log" | sed "s/^/${cc:t}: /"
done
if (( s1 || s2 )); then
  print "host tests failed: see $work/host-*.build.log and *.test.log"
  exit 1
fi
# A test that can't be built skips itself: a release needs them all (an archive copy once ran without the model tests)
models=$(ctest --test-dir "$work/host-cc" -N -L model | sed -n 's/^Total Tests: //p')
if (( ${models:-0} < 10 )) \
   || ! ctest --test-dir "$work/host-cc" -N -R '^hds25s$' | grep -q "Total Tests: 1"; then
  print "host tests incomplete: the gateware model's or the tools' left out (set OSS_CAD_SUITE for Verilator; .venv or TOOLS_PYTHON)"
  exit 1
fi
if grep -q -i "warning" "$work"/host-*.build.log; then
  print "host build has warnings: see $work/host-*.build.log"
  exit 1
fi

print "== stock boot comparison"
skipped=""
if (( allow_no_dump )) && [[ ! -e $root/out/firmware/gd32f303-flash-a.bin ]]; then
  skipped=" except the stock boot comparison (no HDS25S dump in out/firmware)"
  print "SKIPPED: no HDS25S dump in out/firmware"
else
  python3 "$root/tools/scope_boot_check.py"
fi

print "== BLE bridge (ESP-IDF; its own code warning-free)"
bridge=0
"$root/tools/idf.sh" "$root/bridge" -B "$work/bridge" build > "$work/bridge.log" 2>&1 || bridge=$?
grep -E "ble_bridge.bin binary size" "$work/bridge.log" || true
if (( bridge )) || grep -E "bridge/(main|test)/.*(warning|error)" "$work/bridge.log"; then
  print "bridge build failed or has warnings: see $work/bridge.log"
  exit 1
fi
print "== browser flasher (type checks, check:fwupdate and check:swd, build)"
flasher=0
{ npm --prefix "$root/flasher" ci --no-audit --no-fund && npm --prefix "$root/flasher" run build && npm --prefix "$root/flasher" run check; } > "$work/flasher.log" 2>&1 || flasher=$?
grep -E "checks passed" "$work/flasher.log" || true
if (( flasher )); then
  print "flasher failed: see $work/flasher.log"
  exit 1
fi
print "release check: ok$skipped"
