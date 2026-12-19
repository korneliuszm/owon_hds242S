#!/bin/zsh
# idf.py on the BLE bridge or another ESP-IDF firmware: tools/idf.sh <firmware dir> <idf.py args>, e.g. bridge build flash.
# ESP-IDF from $IDF_PATH, else ../../SDKs/esp-idf beside the repo (owner's SDK layout); version: IDF_VERSION below.
set -e
IDF_VERSION=v6.1.1
here=${0:A:h}
fw=${1:?usage: tools/idf.sh <firmware dir> <idf.py args>}
shift
fw=${fw:A}
idf=${IDF_PATH:-${here:h:h:h}/SDKs/esp-idf}  # repo = here:h; SDKs/ is two above the repo
if [[ ! -f $idf/export.sh ]]; then
  print -u2 "no ESP-IDF at $idf: set IDF_PATH, or clone $IDF_VERSION there and run its install.sh esp32c3"
  exit 1
fi
have=$(git -C $idf describe --tags 2>/dev/null || print unknown)
if [[ $have != $IDF_VERSION ]]; then
  print -u2 "note: ESP-IDF at $idf is $have, this repo is tested with $IDF_VERSION"
fi
source $idf/export.sh > /dev/null
exec idf.py -C $fw "$@"
