#!/bin/bash
# unpack.sh's layout made on macOS, where 7z and ipsw are not needed: an encrypted image (.aea) is opened by
# macOS's aea with the key Apple's server gives for it (AEA_KEY: a program that prints it from the file's
# first 64 KB, base64:KEY), the APFS image is mounted read only with its owners (hdiutil), and copied.
#
#   darwin/tools/unpack-macos.sh IPSW MODEL [DIR]      MODEL: the board of the build identity, e.g. n104ap
#
# Writes DIR/rootfs, DIR/cryptex/os, DIR/cryptex/app, DIR/dyld, DIR/rootfs.slt (a listing in 7z's -slt form,
# with owners and modes, for select-system.py), DIR/var.skel, DIR/DeviceTree.bin, DIR/BuildManifest.plist.
set -euo pipefail
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
[ $# -ge 2 ] && [ $# -le 3 ] || { sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 1; }
IPSW=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
MODEL=$2
OUT=${3:-$(dirname "$IPSW")}
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
: "${AEA_KEY:?AEA_KEY: a program that prints base64:KEY for the first 64 KB of an .aea file}"
WORK=$OUT/unpack.tmp
mkdir -p "$WORK"
MNT=
cleanup() { [ -n "$MNT" ] && hdiutil detach -force "$MNT" > /dev/null 2>&1; rm -rf "$WORK"; }
trap cleanup EXIT
unzip -o -q -j "$IPSW" BuildManifest.plist -d "$OUT"
python3 -I - "$OUT/BuildManifest.plist" "$MODEL" > "$WORK/parts" <<'PY'
import plistlib, sys
m = plistlib.load(open(sys.argv[1], 'rb'))
ids = [b for b in m['BuildIdentities'] if b['Info'].get('DeviceClass') == sys.argv[2]]
if not ids:
    sys.exit(f'unpack-macos.sh: no build identity for {sys.argv[2]}')
man = ids[0]['Manifest']
for key, name in (('OS', 'rootfs'), ('Cryptex1,SystemOS', 'cryptex/os'), ('Cryptex1,AppOS', 'cryptex/app'),
                  ('DeviceTree', 'devicetree')):
    print(name, man[key]['Info']['Path'])
PY
image() { # the disk image out of the IPSW, decrypted, in WORK; its path on stdout
	local image=$WORK/$(basename "$1")
	unzip -o -q -j "$IPSW" "$1" -d "$WORK"
	if [ "${image%.aea}" != "$image" ]; then
		head -c 65536 "$image" > "$WORK/head"
		aea decrypt -i "$image" -o "${image%.aea}" -key-value "$("$AEA_KEY" "$WORK/head")"
		rm "$image"; image=${image%.aea}
	fi
	echo "$image"
}
unpack() { # NAME PATH
	local dir=$OUT/$1 image
	if [ -f "$dir/.done" ]; then echo "unpack-macos.sh: $1: there already"; return; fi
	[ -d "$dir" ] && chmod -R u+w "$dir"; rm -rf "$dir"; mkdir -p "$dir"   # (copied read-only directories stop rm)
	echo "unpack-macos.sh: $1: $2"
	image=$(image "$2")
	MNT=$(hdiutil attach -readonly -nobrowse -owners on -noverify "$image" | awk -F'\t' '/\/Volumes\//{print $NF}' | tail -1)
	[ -d "$MNT" ] || { echo "unpack-macos.sh: $2 did not mount" >&2; exit 1; }
	if [ "$1" = rootfs ]; then
		python3 -I "$HERE/slt-listing.py" "$MNT" > "$OUT/rootfs.slt"
		python3 "$HERE/mkvarskel.py" "$OUT/rootfs.slt" > "$OUT/var.skel"
		echo "unpack-macos.sh: var.skel: $(grep -c . "$OUT/var.skel") entries"
	fi
	# copied from a mount that ignores owners: with them, what only root may read stops rsync (rootfs.slt has them)
	hdiutil detach "$MNT" > /dev/null
	MNT=$(hdiutil attach -readonly -nobrowse -owners off -noverify "$image" | awk -F'\t' '/\/Volumes\//{print $NF}' | tail -1)
	rsync -a --exclude /.fseventsd --exclude /.Trashes --exclude /.file "$MNT/" "$dir/"
	hdiutil detach "$MNT" > /dev/null; MNT=
	rm "$image"
	touch "$dir/.done"
	echo "unpack-macos.sh: $1: $(du -sh "$dir" | cut -f1)"
}
while read -r name path; do
	if [ "$name" = devicetree ]; then
		[ -s "$OUT/DeviceTree.bin" ] || echo "unpack-macos.sh: no DeviceTree.bin, decode $path yourself" >&2
	else
		unpack "$name" "$path"
	fi
done < "$WORK/parts"
ln -sfn cryptex/os/System/Library/Caches/com.apple.dyld "$OUT/dyld"
echo "unpack-macos.sh: done in $OUT"
