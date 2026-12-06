#!/bin/bash
# M4 option (a): swap the signature-bypassed dyld cache into an already-built macos27-root.sparseimage.
# One-shot, for the image build-macos-root.sh produced BEFORE it learned about dsc-system-signoff. A fresh
# build-macos-root.sh now writes dsc-system-signoff itself, so this is only needed once. Run with sudo:
#
#   sudo bash ~/Developer/s10-port/b1l-tools/macos/apply-codesign-off-to-image.sh
#
# Replaces, in place (same size/inode/owner), each cache subfile that differs between dsc-system-lowered (what the
# build wrote) and dsc-system-signoff (PAC-translated + Security bypass). Verifies the image still holds the lowered
# bytes first, then re-runs fsck_hfs and rewrites the raw SHA-256. Touches no phone.
set -euo pipefail
[[ $EUID -eq 0 ]] || { echo "run with sudo" >&2; exit 1; }
home=$(eval echo "~${SUDO_USER:-root}")
D="$home/Developer/s10-port/macos-root-26B123"
image="$D/macos27-root.sparseimage"
rel="System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld"
for d in "$image" "$D/dsc-system-lowered" "$D/dsc-system-signoff"; do
  [[ -e "$d" ]] || { echo "missing $d" >&2; exit 1; }
done
hdiutil info | grep -q "$image" && { echo "image is attached; detach it first" >&2; exit 1; }

attached=""
cleanup() { [[ -z "$attached" ]] || { hdiutil detach "$attached" >/dev/null 2>&1 || hdiutil detach -force "$attached" >/dev/null 2>&1 || true; attached=""; }; }
trap cleanup EXIT

mnt=$(hdiutil attach -plist -nobrowse -owners on -readwrite "$image" |
  grep -A1 '<key>mount-point</key>' | grep -o '<string>.*</string>' | sed 's/<[^>]*>//g' | head -1)
[[ -n "$mnt" ]] || { echo "attach failed" >&2; exit 1; }
attached="$mnt"
dyld="$mnt/$rel"
[[ -f "$dyld/dyld_shared_cache_arm64e" ]] || { echo "cache not found in image" >&2; exit 1; }

n=0
for f in "$D/dsc-system-signoff"/dyld_shared_cache_arm64e*; do
  name=$(basename "$f")
  cmp -s "$f" "$D/dsc-system-lowered/$name" && continue   # unchanged by the bypass: skip
  dst="$dyld/$name"
  [[ -f "$dst" ]] || { echo "missing $name in image" >&2; exit 1; }
  cmp -s "$D/dsc-system-lowered/$name" "$dst" || { echo "$name in the image is not the lowered cache" >&2; exit 1; }
  meta=$(stat -f '%u:%g %Lp %i' "$dst")
  dd if="$f" of="$dst" bs=4m conv=notrunc 2>/dev/null
  cmp -s "$f" "$dst" || { echo "verify failed: $name" >&2; exit 1; }
  [[ $(stat -f '%u:%g %Lp %i' "$dst") == "$meta" ]] || { echo "metadata changed: $name" >&2; exit 1; }
  echo "signed-off: $name"; n=$((n + 1))
done
echo "cache subfiles replaced: $n"
sync
cleanup

dev=$(hdiutil attach -nomount "$image" | awk 'NR==1{print $1}'); attached="$dev"
fsck_hfs -fn "$dev"
openssl dgst -sha256 "/dev/r${dev#/dev/}" | awk '{print $NF"  raw 64 GiB volume of macos27-root.sparseimage (codesign-off)"}' \
  | tee "$D/macos27-root.raw.sha256"
cleanup
chown "${SUDO_USER:-root}" "$D/macos27-root.raw.sha256"
echo "done"
