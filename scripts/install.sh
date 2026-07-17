#!/usr/bin/env bash
# OpenRootKit installer
# Patches the device initramfs and installs binaries over adb.
#
# Usage:
#   ./scripts/install.sh [--boot <boot.img>] [--arch <arm64|arm>]
#
# Requirements:
#   - adb in PATH, device connected in recovery or with root shell
#   - mkbootimg / unpack_bootimg (from AOSP tools or magiskboot)
#   - Built binaries in build/bin/

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(dirname "$SCRIPT_DIR")"
BUILD_DIR="$ROOT_DIR/build"
BIN_DIR="$BUILD_DIR/bin"

ARCH="arm64"
BOOT_IMG=""

# ─── Colors ───────────────────────────────────────────────────────────
RED='\033[0;31m'; GREEN='\033[0;32m'; YELLOW='\033[1;33m'
CYAN='\033[0;36m'; NC='\033[0m'

info()    { echo -e "${CYAN}[*]${NC} $*"; }
success() { echo -e "${GREEN}[✓]${NC} $*"; }
warn()    { echo -e "${YELLOW}[!]${NC} $*"; }
error()   { echo -e "${RED}[✗]${NC} $*"; exit 1; }

# ─── Argument parsing ─────────────────────────────────────────────────
while [[ $# -gt 0 ]]; do
    case "$1" in
        --boot)  BOOT_IMG="$2"; shift 2 ;;
        --arch)  ARCH="$2";     shift 2 ;;
        --help)
            echo "Usage: $0 [--boot <boot.img>] [--arch <arm64|arm>]"
            exit 0 ;;
        *) error "Unknown argument: $1" ;;
    esac
done

# ─── Checks ───────────────────────────────────────────────────────────
info "OpenRootKit installer v$(grep ORK_VERSION_STR "$ROOT_DIR/include/ork.h" | grep -o '"[^"]*"' | tr -d '"')"

command -v adb    >/dev/null || error "adb not found in PATH"
command -v cpio   >/dev/null || error "cpio not found in PATH"

# Check device is connected
if ! adb get-state >/dev/null 2>&1; then
    error "No device connected. Connect via adb and retry."
fi

info "Device: $(adb shell getprop ro.product.model 2>/dev/null | tr -d '\r')"
API=$(adb shell getprop ro.build.version.sdk 2>/dev/null | tr -d '\r')
info "Android API: $API"
[[ "$API" -lt 26 ]] && error "Requires Android 8.0 (API 26) or higher"

# ─── Check built binaries ─────────────────────────────────────────────
for bin in init_patch rootd su sudo; do
    [[ -f "$BIN_DIR/$bin" ]] || error "Missing binary: $BIN_DIR/$bin (run cmake --build first)"
done

# ─── Push binaries ────────────────────────────────────────────────────
info "Pushing binaries to device..."

adb shell "mkdir -p /data/adb/ork/modules"

for bin in rootd su sudo; do
    adb push "$BIN_DIR/$bin" "/data/adb/ork/$bin"
    adb shell "chmod 0755 /data/adb/ork/$bin"
    adb shell "chown root:root /data/adb/ork/$bin"
    success "Pushed $bin"
done

# ─── Write default policy ─────────────────────────────────────────────
info "Writing default policy..."
adb shell "cat > /data/adb/ork/policy.json << 'EOF'
{
  \"version\": 1,
  \"comment\": \"OpenRootKit policy - edit to add app entries\",
  \"entries\": []
}
EOF"
success "Default policy written"

# ─── Patch initramfs ──────────────────────────────────────────────────
patch_initramfs() {
    local boot_img="$1"
    local work_dir
    work_dir="$(mktemp -d)"
    trap "rm -rf $work_dir" RETURN

    info "Unpacking boot image..."
    command -v magiskboot >/dev/null || error "magiskboot not found (install Magisk tools)"

    cp "$boot_img" "$work_dir/boot.img"
    cd "$work_dir"
    magiskboot unpack boot.img

    if [[ -f ramdisk.cpio ]]; then
        info "Patching initramfs..."
        mkdir -p ramdisk
        cpio -i -d -F ramdisk.cpio -D ramdisk 2>/dev/null || true

        # Rename original init
        if [[ -f ramdisk/init ]]; then
            mv ramdisk/init ramdisk/init.orig
            success "Renamed /init → /init.orig"
        else
            warn "No /init found in ramdisk, skipping rename"
        fi

        # Install our init shim
        cp "$BIN_DIR/init_patch" ramdisk/init
        chmod 0750 ramdisk/init

        # Also place rootd in /sbin
        mkdir -p ramdisk/sbin
        cp "$BIN_DIR/rootd" ramdisk/sbin/rootd
        chmod 0750 ramdisk/sbin/rootd

        # Repack
        find ramdisk | cpio -o -H newc > ramdisk_new.cpio
        mv ramdisk_new.cpio ramdisk.cpio
        magiskboot repack boot.img boot_patched.img
        success "Repacked boot image: $work_dir/boot_patched.img"

        cp "$work_dir/boot_patched.img" "$(dirname "$boot_img")/boot_patched.img"
        info "Patched image: $(dirname "$boot_img")/boot_patched.img"
        info "Flash with: fastboot flash boot $(dirname "$boot_img")/boot_patched.img"
    else
        error "No ramdisk found in boot image"
    fi
}

if [[ -n "$BOOT_IMG" ]]; then
    [[ -f "$BOOT_IMG" ]] || error "Boot image not found: $BOOT_IMG"
    patch_initramfs "$BOOT_IMG"
else
    warn "No --boot image specified. Binaries pushed but initramfs not patched."
    warn "rootd will NOT auto-start on boot."
    warn "To start rootd manually: adb shell /data/adb/ork/rootd"
fi

echo ""
success "OpenRootKit installation complete!"
info "To verify: adb shell /data/adb/ork/rootd --status"
