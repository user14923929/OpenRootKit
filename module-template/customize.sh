#!/system/bin/sh
# OpenRootKit module installer
# Called by the companion app or adb during module installation.
#
# Available variables (set by the installer framework):
#   MODPATH    - path where this module will be installed
#   TMPDIR     - temporary directory
#   ZIPFILE    - path to the module ZIP being installed
#   ARCH       - device architecture (arm64, arm, x86_64, x86)
#   API        - Android API level
#   MAGISKBIN  - (compat) same as ORK_BIN
#   ORK_BIN    - path to OpenRootKit binaries

# ─── Helper functions ─────────────────────────────────────────────────

ui_print() {
    echo "$1"
}

abort() {
    ui_print "ERROR: $1"
    exit 1
}

require_new_api() {
    [ "$API" -lt "$1" ] && abort "Requires Android API $1 or higher"
}

# ─── Checks ───────────────────────────────────────────────────────────

ui_print "- Installing $(grep '^name=' "$MODPATH/module.prop" | cut -d= -f2)"
ui_print "- Architecture: $ARCH"
ui_print "- Android API:  $API"

require_new_api 26

# ─── Copy files ───────────────────────────────────────────────────────
# Files placed in $MODPATH/system/ will be overlaid on /system at boot.
# Files placed in $MODPATH/vendor/ will be overlaid on /vendor.
#
# Example: to replace /system/bin/something, place it at:
#   $MODPATH/system/bin/something

mkdir -p "$MODPATH/system/bin"
# cp "$TMPDIR/myfile" "$MODPATH/system/bin/myfile"
# set_perm "$MODPATH/system/bin/myfile" root root 0755

ui_print "- Done"