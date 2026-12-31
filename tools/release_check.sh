#!/bin/zsh
# The whole check, before a release: the ARM build, every host test (labelled "full" included) with clang and
# GCC, the stock boot comparison, the BLE bridge's build (ESP-IDF, tools/idf.sh) and the browser flasher's checks (npm). Needs out/firmware/ (the unit's dump), .venv (tools/requirements.txt) and Verilator (OSS_CAD_SUITE): it fails without the last two.
# Usage: tools/release_check.sh [--allow-no-dump | --meter | --gen] [work_dir]   (default build/release-check, kept so reruns only rebuild what changed)
# The first compiler is clang where it links C++ (else cc); the gateware model's tests run with it alone, on a model built
# with a profile, recorded into work_dir/gw-profile when the design, Verilator, clang or tests/gw_model.cmake changed.
# --allow-no-dump (before a merge): without the HDS25S dump, skip the stock boot comparison and say so. Never for a release.
# --meter, --gen (before a merge): for a branch that changes the meter's or the generator's own files, their tests and docs
# alone (any other is refused): the ARM build and every host test but the gateware model's, of which --gen keeps those
# that run the generator, and the boot comparison where the dump is. Never for a release.
set -e
allow_no_dump=0
part=
if [[ $1 == --allow-no-dump ]]; then allow_no_dump=1; shift; fi
if [[ $1 == --meter || $1 == --gen ]]; then part=${1#--}; shift; fi
root=${0:A:h:h}
typeset -A own=(meter 'src/meter[a-z_]*\.[ch]|src/ui/meter_screen\.[ch]|tests/test_meter[a-z_]*\.c'
  gen 'src/gen[a-z_]*\.[ch]|src/ui/gen_screen\.[ch]|tests/test_(gw_)?gen[a-z_]*\.(c|py)')
if [[ -n $part ]]; then
  base=$(git -C "$root" merge-base main HEAD)
  files=$(git -C "$root" diff --name-only --no-renames "$base"; git -C "$root" ls-files --others --exclude-standard)
  other=$(print -r -- "$files" | grep -vE "^(${own[$part]}|tests/test_ui\.c|tests/ui_preview\.c|docs/.*\.md|[A-Z]+\.md)$" || true)
  if [[ -z $files || -n $other ]]; then
    print -- "--$part is for a branch that changes its own files alone, not:\n${other:-(nothing changed since main)}"
    exit 1
  fi
fi
work=${1:-$root/build/release-check}
gcc=${GCC:-/opt/homebrew/bin/gcc-16}
mkdir -p "$work"
# Every build's jobs: `--parallel` without a number is unlimited with Make (241 compilers at once, 14 GB, 2026-12-26)
cores=$(nproc 2> /dev/null || getconf _NPROCESSORS_ONLN)
half=$(((cores + 1) / 2))  # the two compilers' builds run side by side

print "== ARM build (warning-free)"
cmake -S "$root" -B "$work/arm" -DCMAKE_BUILD_TYPE=Release -DBENCH_E6=OFF -DBENCH_GROUPS= > /dev/null  # bench builds never ship
arm=0
cmake --build "$work/arm" --parallel $cores > "$work/arm.log" 2>&1 || arm=$?  # its status, not a pipe's (an error once passed)
grep -E "warning|error|install.bin:" "$work/arm.log" || true
if (( arm )) || grep -q -i "warning" "$work/arm.log"; then
  print "ARM build failed or has warnings"
  exit 1
fi
if grep -a -q "+bench" "$work/arm/app.bin"; then
  print "app.bin is a bench build (its version carries +bench): reconfigure without the bench options"
  exit 1
fi

# clang simulates the gateware's model 1.5 times faster than GCC. Ubuntu's may pick a GCC folder without libstdc++: the
# newest one it links C++ with is then named to it. Without one the model tests would skip themselves.
first=cc
flags=
if whence clang > /dev/null; then
  print '#include <vector>\nint main() { return std::vector<int>(1)[0]; }' > "$work/probe.cpp"
  for d in "" /usr/lib/gcc/*/*(/NnOn); do
    f=${d:+--gcc-install-dir=$d}
    if clang++ ${f:+"$f"} -fsanitize=address,undefined "$work/probe.cpp" -o "$work/probe" 2> /dev/null && "$work/probe"; then
      first=clang
      flags=$f
      break
    fi
  done
fi
if [[ $first == cc ]]; then print "no clang that links C++ with the sanitizers: cc instead, the gateware model's tests take longer"; fi

# Configures the first compiler's tests; what is missing of the model's profiles is recorded, and a failure only said
configure_first() {
  local cmake=(cmake -S "$root/tests" "-DCMAKE_C_COMPILER=$first" "-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags"
    "-DGW_PROFILE_DIR=${work:A}/gw-profile") log=$work/gw-profile.log start=$SECONDS
  $cmake -B "$work/host-$first" "$@" > "$work/host-$first.cfg.log"
  if [[ -n $part ]] || ! grep -q "has no profile yet" "$work/host-$first.cfg.log"; then return 0; fi
  print "gateware model: recording its profile (none yet for this design, Verilator and clang)"
  rm -rf "$work/gw-record"
  if $cmake -B "$work/gw-record" -DGW_PROFILE_RECORD=ON > "$log" 2>&1 \
     && cmake --build "$work/gw-record" --parallel $half --target gw_profile >> "$log" 2>&1; then
    print "gateware model: profile recorded in $((SECONDS - start)) s"
  else
    print "gateware model: NO PROFILE, recording failed (see $log): its tests only take longer"
  fi
  $cmake -B "$work/host-$first" "$@" > "$work/host-$first.cfg.log"
}

# Both compilers at once. Each builds every test (--meter, --gen: but the gateware model's); those on the model (label
# "model"), which take most of the time simulating the same clocks, run with the first alone.
host() {
  local cc=$1 dir=$work/host-${1:t}
  shift  # the rest: ctest's options
  if [[ $cc == $first ]]; then
    configure_first $models_built
  else
    cmake -S "$root/tests" -B "$dir" -DCMAKE_C_COMPILER="$cc" $models_built > /dev/null
  fi
  cmake --build "$dir" --parallel $half > "$dir.build.log" 2>&1
  ctest --test-dir "$dir" --parallel 8 --output-on-failure "$@" > "$dir.test.log" 2>&1
}
labels="all labels"
some=()
models_built=-DGW_MODEL_ALL=ON
if [[ -n $part ]]; then
  labels="without the gateware model's"
  some=(--label-exclude model)
  models_built=-DGW_MODEL_ALL=OFF
fi
print "== host tests, $labels, $first and ${gcc:t} side by side"
host $first "${some[@]}" &
p1=$!
host "$gcc" --label-exclude model &
p2=$!
s1=0
s2=0
wait $p1 || s1=$?
wait $p2 || s2=$?
for cc in $first "$gcc"; do
  grep -E "tests passed|Total Test time" "$work/host-${cc:t}.test.log" | sed "s/^/${cc:t}: /"
done
if (( s1 || s2 )); then
  print "host tests failed: see $work/host-*.build.log and *.test.log"
  exit 1
fi
# A test that can't be built skips itself: a release needs them all (an archive copy once ran without the model tests)
models=$(ctest --test-dir "$work/host-$first" -N -L model | sed -n 's/^Total Tests: //p')
if (( ${models:-0} < 10 )) \
   || ! ctest --test-dir "$work/host-$first" -N -R '^hds25s$' | grep -q "Total Tests: 1"; then
  print "host tests incomplete: the gateware model's or the tools' left out (set OSS_CAD_SUITE for Verilator; .venv or TOOLS_PYTHON)"
  exit 1
fi
if grep -q -i "warning" "$work"/host-*.build.log; then
  print "host build has warnings: see $work/host-*.build.log"
  exit 1
fi
left="left out: the bridge, the flasher and gateware model tests"
if [[ $part == meter ]]; then
  print "release check --meter: ok ($left, the stock boot comparison)"
  exit 0
elif [[ $part == gen ]]; then
  print "== the gateware model's tests that run the generator"
  dir=$work/host-$first
  runs='gw_(gen|display|fault|groups|selfcal|settings|trgout|ls_zero)'
  # Only their programs are built (ctest itself leaves out one not built yet)
  programs=($(python3 "$root/tools/ci_tests.py" programs "$dir" "$runs"))
  if (( ! $#programs )) || ! cmake --build "$dir" --parallel $cores --target $programs > "$dir.gen.log" 2>&1 \
     || grep -i "warning" "$dir.gen.log" \
     || ! ctest --test-dir "$dir" -R "^$runs" --parallel 8 --output-on-failure --no-tests=error >> "$dir.gen.log" 2>&1; then
    print "failed or has warnings: see $dir.gen.log"
    exit 1
  fi
  grep -E "tests passed|Total Test time" "$dir.gen.log"
  allow_no_dump=1
fi

print "== stock boot comparison"
skipped=""
if (( allow_no_dump )) && [[ ! -e $root/out/firmware/gd32f303-flash-a.bin ]]; then
  skipped=" except the stock boot comparison (no HDS25S dump in out/firmware)"
  print "SKIPPED: no HDS25S dump in out/firmware"
else
  python3 "$root/tools/scope_boot_check.py"
fi

if [[ $part == gen ]]; then
  print "release check --gen: ok$skipped ($left without the generator)"
  exit 0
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
