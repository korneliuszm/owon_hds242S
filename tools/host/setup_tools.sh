#!/usr/bin/env bash
# Install the PC tools for the HDS242S work on Debian / Ubuntu:
#   - SEGGER J-Link (from SEGGER's .deb, which apt installs) + OpenOCD as a fallback
#   - flashrom for the CH341A SPI programmer
#   - ARM toolchain and Python for the later steps
# Usage: ./setup_tools.sh [path/to/JLink_Linux_*.deb]
set -euo pipefail

if ! command -v apt-get >/dev/null; then
    echo "This script needs a Debian/Ubuntu system with apt." >&2
    exit 1
fi

SUDO=""
[ "$(id -u)" -ne 0 ] && SUDO="sudo"
TARGET_USER="${SUDO_USER:-$USER}"

echo "== apt packages"
$SUDO apt-get update
REQUIRED=(openocd flashrom usbutils git python3)
# Names differ between Debian and Ubuntu releases: install what this system has.
OPTIONAL=(xxd gcc-arm-none-eabi binutils-arm-none-eabi libnewlib-arm-none-eabi
          libstdc++-arm-none-eabi-newlib gdb-multiarch cmake ninja-build python3-venv python3-pip
          libxrender1 libxrandr2 libxfixes3 libxcursor1 libfreetype6 libfontconfig1 libsm6 libice6)
PKGS=("${REQUIRED[@]}")
SKIPPED=()
for p in "${OPTIONAL[@]}"; do
    if apt-cache policy "$p" 2>/dev/null | grep -q 'Candidate: [^(]'; then
        PKGS+=("$p")
    else
        SKIPPED+=("$p")
    fi
done
$SUDO apt-get install -y "${PKGS[@]}"
[ ${#SKIPPED[@]} -gt 0 ] && echo "Not available here, skipped: ${SKIPPED[*]}"

echo "== SEGGER J-Link"
# SEGGER's licence must be accepted on their site, so the .deb is not downloaded here.
DEB="${1:-}"
if [ -z "$DEB" ]; then
    DEB="$(ls -t "$HOME"/Downloads/JLink_Linux_*_x86_64.deb "$HOME"/Pobrane/JLink_Linux_*_x86_64.deb 2>/dev/null | head -n1 || true)"
fi
if command -v JLinkExe >/dev/null && [ -z "${1:-}" ]; then
    echo "J-Link software already installed: $(command -v JLinkExe)"
elif [ -n "$DEB" ] && [ -f "$DEB" ]; then
    echo "Installing $DEB"
    $SUDO apt-get install -y "$(readlink -f "$DEB")"
else
    cat <<'MSG'
J-Link software not found. Download "J-Link Software and Documentation Pack",
Linux, 64-bit DEB installer, from https://www.segger.com/downloads/jlink/
into ~/Downloads and run this script again (or pass the .deb path).
OpenOCD is installed meanwhile and also works with the J-Link.
MSG
fi

echo "== udev rules (CH341A: 1a86:5512, J-Link: 1366:*)"
$SUDO tee /etc/udev/rules.d/60-hds242s-tools.rules >/dev/null <<'RULES'
SUBSYSTEM=="usb", ATTRS{idVendor}=="1a86", ATTRS{idProduct}=="5512", MODE="0660", GROUP="plugdev", TAG+="uaccess"
SUBSYSTEM=="usb", ATTRS{idVendor}=="1366", MODE="0660", GROUP="plugdev", TAG+="uaccess"
RULES
$SUDO udevadm control --reload-rules
$SUDO udevadm trigger
$SUDO usermod -aG plugdev,dialout "$TARGET_USER"

echo "== check"
command -v JLinkExe >/dev/null && echo "JLinkExe : $(command -v JLinkExe)" || echo "JLinkExe : missing"
echo "openocd  : $(openocd --version 2>&1 | head -n1)"
echo "flashrom : $(flashrom --version 2>/dev/null | head -n1)"
echo "arm gcc  : $(arm-none-eabi-gcc --version 2>/dev/null | head -n1 || echo missing)"
lsusb | grep -qi '1366:' && echo "J-Link connected" || echo "J-Link not connected"
lsusb | grep -qi '1a86:5512' && echo "CH341A connected" || echo "CH341A not connected"

cat <<'MSG'

Done. Log out and back in (or reboot) so the plugdev/dialout groups apply.

MCU flash backup (scope on, running on battery, no probes or USB on the scope):
  JLinkExe -device GD32F303VG -if SWD -speed 1000 -autoconnect 1 -CommandFile backup_mcu.jlink
  (never reset: on this scope a reset drops the power latch)

SPI flash backup with the CH341A (3.3 V only, read twice and compare):
  flashrom -p ch341a_spi -r spi_a.bin && flashrom -p ch341a_spi -r spi_b.bin && cmp spi_a.bin spi_b.bin
MSG
