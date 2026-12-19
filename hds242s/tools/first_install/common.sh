# Shared by the first-install scripts: J-Link over OpenOCD, the HDS242S V12 board.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export FREEHDS_BOARD=HDS242S_V12
IFACE="${IFACE:-interface/jlink.cfg}"
SPEED="${SPEED:-500}"  # SWD clock in kHz: lower it (SPEED=200) after a parity error
need() { command -v "$1" >/dev/null || { echo "missing: $1 (run setup_tools.sh)" >&2; exit 1; }; }
need openocd
need python3
check_sum() {  # file sha256
    local got; got="$(sha256sum "$1" | cut -d' ' -f1)"
    [ "$got" = "$2" ] || { echo "$1: sha256 $got, expected $2: wrong file" >&2; exit 1; }
}
