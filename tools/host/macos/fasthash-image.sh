#!/bin/bash
# Stop any running apply/build hash of macos27-root.sparseimage and recompute the raw-volume SHA-256 with openssl
# (~4x faster than macOS's perl shasum). Rewrites macos27-root.raw.sha256. Needs sudo (raw device). Touches no phone.
#
#   sudo bash ~/Developer/s10-port/b1l-tools/macos/fasthash-image.sh
set -euo pipefail
[[ $EUID -eq 0 ]] || { echo "run with sudo" >&2; exit 1; }
home=$(eval echo "~${SUDO_USER:-root}")
D="$home/Developer/s10-port/macos-root-26B123"
image="$D/macos27-root.sparseimage"
[[ -f "$image" ]] || { echo "missing $image" >&2; exit 1; }

pkill -f 'apply-codesign-off-to-image.sh' 2>/dev/null || true
pkill -f 'shasum -a 256 /dev/rdisk' 2>/dev/null || true
sleep 2
# detach every device still backing the image
while read -r dev; do hdiutil detach "$dev" >/dev/null 2>&1 || hdiutil detach -force "$dev" >/dev/null 2>&1 || true; done < <(
  hdiutil info | awk -v img="$image" '$0 ~ "image-path"{p=($3==img)} p && $1 ~ /^\/dev\/disk[0-9]+$/{print $1}')

dev=$(hdiutil attach -nomount "$image" | awk 'NR==1{print $1}')
trap 'hdiutil detach "$dev" >/dev/null 2>&1 || hdiutil detach -force "$dev" >/dev/null 2>&1 || true' EXIT
raw="/dev/r${dev#/dev/}"
h=$(openssl dgst -sha256 "$raw" | awk '{print $NF}')
printf '%s  raw 64 GiB volume of macos27-root.sparseimage (codesign-off)\n' "$h" | tee "$D/macos27-root.raw.sha256"
chown "${SUDO_USER:-root}" "$D/macos27-root.raw.sha256"
echo "done"
