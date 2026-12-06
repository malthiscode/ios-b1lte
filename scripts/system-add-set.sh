#!/bin/bash
# system-add-set.sh SET -- add ~/Developer/s10-port/build-metal/SET (scripts/build-metal-scion.sh) to the phone's SYSTEM
# as /SET: fresh read-only pull of SYSTEM (hash-checked), files copied in without HFS compression, then only the changed
# 4 MiB blocks are written (b1l-tools/flash-delta.sh, its guards and read-back). WRITES THE PHONE: owner's OK first.
# After b1l-tools/system-add-gl.sh, with its work files in this worktree's out/live instead of the original checkout's.
set -euo pipefail
V=$1
R=$(cd "$(dirname "$0")/.." && pwd)
A="${ADB:-adb} -s ${B2L_SERIAL:?set B2L_SERIAL (config/local.env.example)}"
L=$R/out/live
O=${SET_BUILD:-$HOME/Developer/s10-port/build-metal}/$V
[ -d "$O" ]
[ "$($A get-state </dev/null)" = recovery ]
mkdir -p "$L"; cd "$L"; rm -f b1l-system-live.img
( $A shell "sha256sum /dev/block/sda25" </dev/null > system-device.sha256 ) &
$A exec-out "dd if=/dev/block/sda25 bs=4194304 2>/dev/null" </dev/null > b1l-system-live.img
wait
h=$(shasum -a 256 b1l-system-live.img | cut -c1-64); d=$(cut -c1-64 system-device.sha256)
echo "pull $h device $d"; [ "$h" = "$d" ]
rm -f "b1l-system-$V.img"; cp -c b1l-system-live.img "b1l-system-$V.img"
mnt=$(hdiutil attach -plist -nobrowse -imagekey diskimage-class=CRawDiskImage "b1l-system-$V.img" </dev/null | grep -A1 '<key>mount-point</key>' | grep -o '<string>.*</string>' | sed 's/<[^>]*>//g' | head -1)
[ -n "$mnt" ]; mdutil -i off "$mnt" >/dev/null 2>&1 || true
mkdir -p "$mnt/$V"
for f in "$O"/*; do [ -f "$f" ] && ditto --nohfsCompression "$f" "$mnt/$V/$(basename "$f")"; done
shasum -a 256 "$mnt/$V"/*
sync; hdiutil detach "$mnt" >/dev/null
bash "$HOME/Developer/s10-port/b1l-tools/flash-delta.sh" "$L/b1l-system-$V.img" system /dev/block/sda25 7340032000 </dev/null
rm -f b1l-system-live.img; cp -c "b1l-system-$V.img" b1l-system-live.img
echo SYSTEM-OK
