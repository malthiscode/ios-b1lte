#!/bin/bash
# M4 (docs/macos/dual-boot.md): fill the 64 GiB case-sensitive Journaled HFS+ (HFSX) macOS 27 root. Run with sudo:
#
#   sudo bash ~/Developer/s10-port/b1l-tools/macos/build-macos-root.sh
#
# Root is needed only so numeric owners (root:wheel, _spotlight, ...) are kept, as in build-ios-root.sh.
# Reads ~/Developer/s10-port/macos-root-26B123/{ipsw/*.dmg,dsc-system-lowered}; writes only
# macos27-root.sparseimage there (64 GiB virtual; a raw 64 GiB file does not fit on this disk). Touches no phone.
# Later (M5) it goes to USERDATA at 64 GiB: rd=b2l-userdata b2l_root_off_gib=64 b2l_root_gib=64.
set -euo pipefail
[[ $EUID -eq 0 ]] || { echo "run with sudo" >&2; exit 1; }
user=${SUDO_USER:-root}
home=$(eval echo "~$user")
port="$home/Developer/s10-port"
D="$port/macos-root-26B123"
tools="$port/b1l-tools"
python="$home/Developer/tools/mamba/envs/s10/bin/python3"
nc="$tools/static-translate/nc-static"
image="$D/macos27-root.sparseimage"
log="$D/build-macos-root.log"

for f in "$D/ipsw/OS.dmg" "$D/ipsw/SystemOS.dmg" "$D/ipsw/AppOS.dmg" "$nc" "$tools/copy-tree.py" "$tools/macos/prepare-macos-root.py"; do
  [[ -e "$f" ]] || { echo "missing $f" >&2; exit 1; }
done
[[ -f "$D/dsc-system-lowered/dyld_shared_cache_arm64e" ]] || { echo "missing dsc-system-lowered" >&2; exit 1; }
# M4 option (a): the Security code-signature bypass lives in dsc-system-signoff (prep-codesign-off.sh). Required so a
# fresh build is self-contained; apply-codesign-off-to-image.sh is only for an image built before this existed.
cache_dir="$D/dsc-system-signoff"
[[ -f "$cache_dir/dyld_shared_cache_arm64e" ]] || { echo "missing dsc-system-signoff (run prep-codesign-off.sh)" >&2; exit 1; }
free_gib=$(df -g "$D" | awk 'NR==2{print $4}')
(( free_gib >= 35 )) || { echo "only ${free_gib} GiB free, need ~35" >&2; exit 1; }
if [[ -e "$image" ]]; then   # nothing is deleted: an earlier image is kept with its date
  old="${image%.sparseimage}.before-$(date -r "$image" +%Y%m%d-%H%M).sparseimage"
  [[ ! -e "$old" ]] || { echo "$old exists; move it away first" >&2; exit 1; }
  mv "$image" "$old"; echo "earlier image kept as $old"
fi
exec > >(tee "$log") 2>&1

attached=()
cleanup() {
  for m in "${attached[@]:-}"; do
    [[ -n "$m" ]] || continue
    hdiutil detach "$m" >/dev/null 2>&1 || hdiutil detach -force "$m" >/dev/null 2>&1 || true
  done
}
trap cleanup EXIT
attach() {
  local mnt
  mnt=$(hdiutil attach -plist -nobrowse -owners on "$@" |
    grep -A1 '<key>mount-point</key>' | grep -o '<string>.*</string>' | sed 's/<[^>]*>//g' | head -1)
  [[ -n "$mnt" ]] || { echo "attach failed: $*" >&2; exit 1; }
  echo "$mnt"
}

echo "== 1/8 create 64 GiB HFSX sparse image"
hdiutil create -size 64g -type SPARSE -layout NONE -fs "Case-sensitive Journaled HFS+" -volname B2LMACROOT \
  -o "${image%.sparseimage}"
chown "$user" "$image"

echo "== 2/8 attach"
root=$(attach -readwrite "$image"); attached+=("$root")
os=$(attach -readonly "$D/ipsw/OS.dmg"); attached+=("$os")
sysos=$(attach -readonly "$D/ipsw/SystemOS.dmg"); attached+=("$sysos")
appos=$(attach -readonly "$D/ipsw/AppOS.dmg"); attached+=("$appos")
echo "root=$root os=$os systemos=$sysos appos=$appos"
mdutil -i off "$root" >/dev/null 2>&1 || true
[[ -x "$os/sbin/launchd" && -f "$sysos/System/Library/dyld/dyld_shared_cache_arm64e" ]] || {
  echo "unexpected source layout" >&2; exit 1; }

echo "== 3/8 copy system volume"
"$python" -I "$tools/copy-tree.py" "$os" "$root" --report "$D/copy-os.json"
echo "== 4/8 copy cryptexes (System/Cryptexes/{OS,App} already link to Preboot/Cryptexes)"
cx="$root/System/Volumes/Preboot/Cryptexes"
mkdir -p "$cx"
"$python" -I "$tools/copy-tree.py" "$sysos" "$cx/OS" --report "$D/copy-systemos.json"
"$python" -I "$tools/copy-tree.py" "$appos" "$cx/App" --report "$D/copy-appos.json"
[[ -f "$root/System/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e" ]] || { echo "cryptex link broken" >&2; exit 1; }

echo "== 5/8 merge Data template (existing files kept), launchd settings"
cp -Rpn "$root/System/Library/Templates/Data/." "$root/"
"$python" -I "$tools/macos/prepare-macos-root.py" "$root" --dry-run
"$python" -I "$tools/macos/prepare-macos-root.py" "$root"

echo "== 6/8 PAC-translated dyld cache, in place (same size, inode, owner)"
dyld="$cx/OS/System/Library/dyld"
n=0
for f in "$cache_dir"/dyld_shared_cache_arm64e*; do
  name=$(basename "$f"); dst="$dyld/$name"
  [[ -f "$dst" ]] || { echo "missing target $name" >&2; exit 1; }
  cmp -s "$D/dsc-system-orig/$name" "$dst" || { echo "$name in the image is not the original cache" >&2; exit 1; }
  meta=$(stat -f '%u:%g %Lp %i' "$dst")
  dd if="$f" of="$dst" bs=4m conv=notrunc 2>/dev/null
  cmp -s "$f" "$dst" || { echo "verify failed: $name" >&2; exit 1; }
  [[ $(stat -f '%u:%g %Lp %i' "$dst") == "$meta" ]] || { echo "metadata changed: $name" >&2; exit 1; }
  n=$((n + 1))
done
echo "cache files translated: $n"

echo "== 7/8 standalone arm64e Mach-O files outside the dyld caches, in place"
macho_files() { find "$root" -xdev -type f -size +8k ! -path '*/System/Library/dyld/*' -print0; }
macho_files | xargs -0 "$nc" macho-apply | awk '/^macho-apply|^MACHO|^  /' | sort | uniq -c | sort -rn | head -20
echo "check: no convertible words left"
macho_files | xargs -0 "$nc" macho 2>/dev/null | grep -E 'MACHO TOTAL' | sort | uniq -c

echo "== 8/8 unmount, fsck, hash of the raw volume"
sync
cleanup; attached=()
dev=$(hdiutil attach -nomount "$image" | awk 'NR==1{print $1}'); attached+=("$dev")
fsck_hfs -fn "$dev"
openssl dgst -sha256 "/dev/r${dev#/dev/}" | awk '{print $NF"  raw 64 GiB volume of macos27-root.sparseimage"}' | tee "$D/macos27-root.raw.sha256"
cleanup; attached=()
chown "$user" "$image" "$D/macos27-root.raw.sha256" "$log" "$D"/copy-*.json
du -h "$image"
echo "done: $image"
