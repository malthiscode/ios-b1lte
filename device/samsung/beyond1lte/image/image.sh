#!/usr/bin/env bash
# The image for the S10's BOOT partition: firmware, loader, kernel, RAM disk in one file, OUT/boot.img.
#   MU=TREE OUT=DIR device/samsung/beyond1lte/image/image.sh [MORE BOOT ARGUMENTS]
# Before it: firmware.sh (same MU and OUT), kernel/build.sh, and "lunch hakios_beyond1lte-userdebug; mka bootimage".
# IOS: the unpacked iOS (../ios27), with flashboot.apfs and root26-darwin.apfs, the RAM disk (tools/apfs/mkapfs.py) that
# holds the Metal driver of the branch ios-27. The image holds this phone's own identity (tools/identity.py): not to share.
set -euo pipefail
TOP=$(cd "$(dirname "$0")/../../../.." && pwd); cd "$TOP"
MU=${MU:?the Mu-Silicium tree}; OUT=${OUT:?where firmware.sh wrote}; IOS=${IOS:-$TOP/../ios27}; PY=${PYTHON3:-python3}
MOST=57671680   # the BOOT partition
seed=$("$PY" tools/identity.py beyond1lte | grep -o -m1 'identity=[0-9a-fx]*' | head -1)
[ -n "$seed" ] || { echo "no identity from tools/identity.py" >&2; exit 1; }
args="rd=md0 restore=1 -v console_screen=1 console_scale=2 launchd_unsecure_cache=1 ramlog=0xfd910000 root_apfs=ufs_userdata \
ufs=2 ufs_root=userdata bootcpu=6 cpus=8 gpu=0 metal=1 b2l_gpu=native arcturus_hud=0 usb_gadget=5 wifi=0 cpufreq=0 ddr=0 adsp=0 \
sound=0 cam=0 haptic=0 sensors=0 backlight=0 touchscreen=1 buttons=0 battery=0 mali=9 s10_audio=1 s10_backlight=1 s10_dvfs=3 \
s10_haptic=1 s10_bt=1 s10_wifi=1 s10_mic=1 poster_collections=1 fb_gpu=1 torch=3 s10_torch=1 s10_cam=1 ufs_write=1 var_apfs=1 \
tl_console=1 s10_battery=1 s10_rtc=1 s10_gov=2 $*"
"$PY" device/samsung/beyond1lte/mu-boot.py --mu "$MU" --fd "$OUT/SILICIUM_UEFI.fd" \
	--payload-from out/target/product/beyond1lte/boot.img --out "$OUT/boot.img" \
	--clang "${CLANG:-clang}" --objcopy "${OBJCOPY:-llvm-objcopy}" --file "loader.efi=$OUT/loader.efi" \
	--file "resident=$IOS/flashboot.apfs" --file "ramdisk=$IOS/root26-darwin.apfs" --cmdline "${args% } $seed" | grep -v identity= || true
size=$(wc -c < "$OUT/boot.img")
[ "$size" -le $MOST ] || { echo "boot.img is $size bytes, BOOT takes $MOST" >&2; exit 1; }
echo "$OUT/boot.img: $size of $MOST bytes"
