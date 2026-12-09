#!/bin/bash
# system-add-set.sh SET -- add ~/Developer/s10-port/build-metal/SET (scripts/build-metal-scion.sh) to the phone's SYSTEM
# as /SET, writing only the changed 4 MiB blocks (b1l-tools/flash-delta.sh, its guards and read-back). WRITES THE PHONE:
# owner's OK first. After b1l-tools/system-add-fast.sh, with its work files in this worktree's out/live:
#   1. the phone hashes its SYSTEM in place, 8 workers, one sha256 per 4 MiB block (only hashes cross USB);
#   2. compared with the block hashes of our live copy: equal -> no pull; <=256 blocks differ -> only those are pulled,
#      each checked against the phone's hash; otherwise (or no live copy yet) -> full pull checked by the phone's sha256;
#   3. flash-delta reuses the phone's hashes (DEV_HASHES) and saves the new image's hashes (SAVE_HOST_HASHES).
set -euo pipefail
V=$1
R=$(cd "$(dirname "$0")/.." && pwd)
T=$HOME/Developer/s10-port/b1l-tools
A="$HOME/Developer/android/platform-tools/adb -s ${B2L_SERIAL:?set B2L_SERIAL (config/local.env.example)}"
L=$R/out/live
O=${SET_BUILD:-$HOME/Developer/s10-port/build-metal}/$V
DEV=/dev/block/sda25; BYTES=7340032000; BS=4194304
[ -d "$O" ]
[ "$($A get-state </dev/null)" = recovery ]
mkdir -p "$L"; cd "$L"
start=$(date +%s)
hash_image() { python3 -I -c 'import hashlib,sys
with open(sys.argv[1],"rb",buffering=0) as f:
    while b:=f.read(4194304): print(hashlib.sha256(b).hexdigest())' "$1"; }
echo "phone: hashing SYSTEM in place..."
bash "$T/hash-device.sh" $DEV $BYTES > phone.blockhashes
echo "phone hashes in $(( $(date +%s) - start )) s"
# a live copy left by the older full-pull version of this script has no block hashes yet: made once here
[ -f b1l-system-live.img ] && [ ! -f b1l-system-live.blockhashes ] && hash_image b1l-system-live.img > b1l-system-live.blockhashes
changed=-1
if [ -f b1l-system-live.img ] && [ -f b1l-system-live.blockhashes ] && \
   [ "$(wc -l < phone.blockhashes)" -eq "$(wc -l < b1l-system-live.blockhashes)" ]; then
	paste -d' ' phone.blockhashes b1l-system-live.blockhashes | awk '$1!=$2{print NR-1, $1}' > changed.blocks
	changed=$(wc -l < changed.blocks | tr -d ' ')
fi
if [ "$changed" -eq 0 ]; then
	echo "live copy matches the phone block for block: no pull"
elif [ "$changed" -gt 0 ] && [ "$changed" -le 256 ]; then
	# iOS changes SYSTEM by itself at every boot (persistent log, native cache pages): only those blocks are read back
	echo "$changed blocks changed on the phone since the last write: pulling only those"
	while read -r b h <&3; do
		$A exec-out "dd if=$DEV bs=$BS skip=$b count=1 2>/dev/null" </dev/null > block.tmp
		[ "$(shasum -a 256 block.tmp | cut -c1-64)" = "$h" ] || { echo "block $b: pulled bytes differ from the phone's hash" >&2; exit 1; }
		dd if=block.tmp of=b1l-system-live.img bs=$BS seek=$b conv=notrunc 2>/dev/null
	done 3< changed.blocks
	rm -f block.tmp
	cp phone.blockhashes b1l-system-live.blockhashes
else
	echo "live copy unknown or too different: full pull"
	rm -f b1l-system-live.img b1l-system-live.blockhashes
	( $A shell "sha256sum $DEV" </dev/null > system-device.sha256 ) &
	$A exec-out "dd if=$DEV bs=$BS 2>/dev/null" </dev/null > b1l-system-live.img
	wait
	h=$(shasum -a 256 b1l-system-live.img | cut -c1-64); d=$(cut -c1-64 system-device.sha256)
	echo "pull $h device $d"; [ "$h" = "$d" ]
fi
rm -f "b1l-system-$V.img"; cp -c b1l-system-live.img "b1l-system-$V.img"
mnt=$(hdiutil attach -plist -nobrowse -imagekey diskimage-class=CRawDiskImage "b1l-system-$V.img" </dev/null | grep -A1 '<key>mount-point</key>' | grep -o '<string>.*</string>' | sed 's/<[^>]*>//g' | head -1)
[ -n "$mnt" ]; mdutil -i off "$mnt" >/dev/null 2>&1 || true
mkdir -p "$mnt/$V"
for f in "$O"/*; do [ -f "$f" ] && ditto --nohfsCompression "$f" "$mnt/$V/$(basename "$f")"; done
shasum -a 256 "$mnt/$V"/*
sync; hdiutil detach "$mnt" >/dev/null
DEV_HASHES="$L/phone.blockhashes" SAVE_HOST_HASHES="$L/b1l-system-$V.blockhashes" \
	bash "$T/flash-delta.sh" "$L/b1l-system-$V.img" system $DEV $BYTES </dev/null
rm -f b1l-system-live.img; cp -c "b1l-system-$V.img" b1l-system-live.img
mv "b1l-system-$V.blockhashes" b1l-system-live.blockhashes
echo "SYSTEM-OK in $(( $(date +%s) - start )) s"
