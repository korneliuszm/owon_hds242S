#!/bin/zsh
# Clean-build every shipped image and print "sha256  relative/path", sorted.
# Usage: tools/build_hashes.sh [source_root] [out_dir]
set -e
src=${1:-${0:A:h}/..}
out=${2:-$(mktemp -d)}
src=${src:A}
cmake -S "$src" -B "$out" -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build "$out" --clean-first > /dev/null
cd "$out"
shasum -a 256 app.bin stage0.bin loader_a.bin loader_b.bin install.bin | sort -k2
