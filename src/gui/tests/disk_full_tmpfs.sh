#!/bin/sh
# Real ENOSPC for the "Prepare graphics" session: runs the session test with its
# store on a 2 MB tmpfs, mounted in a private user + mount namespace (no root, no
# trace outside the namespace). Skips (77) where unprivileged namespaces are off.
#   disk_full_tmpfs.sh <thps_p8_gui_native_translation_session_test>
set -eu
test_bin=$1
unshare -rm true 2>/dev/null || { echo "disk_full_tmpfs: skipped, no unprivileged mount namespace"; exit 77; }
dir="$HOME/.cache/project8-native/tmp/disk-full-tmpfs"
mkdir -p "$dir"
status=0
unshare -rm sh -c 'mount -t tmpfs -o size=2m tmpfs "$1" && THPS_P8_DISK_FULL_ROOT="$1" exec "$2"' \
  sh "$dir" "$test_bin" || status=$?
rmdir "$dir" 2>/dev/null || true
exit "$status"
