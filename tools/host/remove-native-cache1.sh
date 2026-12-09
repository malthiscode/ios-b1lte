#!/bin/bash
# remove-native-cache1.sh MOUNT -- delete iOS 26's native-cache store b2l-cache.bin from a mounted SYSTEM volume, now
# that the menu boots iOS 27 only (its store is b2l-cache-2.bin, kept). Meant as system-add-fast.sh's ADD_CMD:
#   ADD_CMD="bash tools/host/remove-native-cache1.sh" bash tools/host/system-add-fast.sh remove-native-cache1
set -euo pipefail
mnt=$1
[[ -f "$mnt/b2l-cache-2.bin" ]] || { echo "$mnt/b2l-cache-2.bin missing: refusing to remove the only store" >&2; exit 1; }
[[ -f "$mnt/b2l-cache.bin" ]] || { echo "no $mnt/b2l-cache.bin: nothing to remove" >&2; exit 1; }
ls -l "$mnt/b2l-cache.bin"
rm "$mnt/b2l-cache.bin"
df -k "$mnt" | tail -1
