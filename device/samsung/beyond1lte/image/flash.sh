#!/usr/bin/env bash
# Write an image to the S10's BOOT partition, the phone in TWRP, and read it back. It asks nothing first.
# Nothing else on the phone is written.
#   device/samsung/beyond1lte/image/flash.sh boot.img          (several phones: ADB_SERIAL=..., ADB=path)
set -euo pipefail
image=${1:?an image}; adb=("${ADB:-adb}"); [ -z "${ADB_SERIAL:-}" ] || adb+=(-s "$ADB_SERIAL")
on() { "${adb[@]}" shell "$1" < /dev/null; }
size=$(wc -c < "$image" | tr -d ' '); want=$(shasum -a 256 "$image" | cut -c1-64)
[ "$("${adb[@]}" get-state < /dev/null 2>/dev/null)" = recovery ] || { echo "the phone is not in TWRP" >&2; exit 1; }
[ "$(head -c 8 "$image")" = 'ANDROID!' ] && [ "$size" -le 57671680 ] || { echo "not an image for BOOT" >&2; exit 1; }
on '[ "$(id -u)" = 0 ] && [ "$(getprop ro.boot.em.model)" = SM-G973F ] &&
	[ "$(readlink -f /dev/block/by-name/boot)" = /dev/block/sda14 ] && [ "$(blockdev --getsize64 /dev/block/sda14)" = 57671680 ] &&
	! grep -q "^/dev/block/sda14 " /proc/mounts && echo GUARD_OK' | grep -q GUARD_OK || { echo "not the S10 this is for: nothing written" >&2; exit 1; }
"${adb[@]}" push "$image" /tmp/boot.img < /dev/null
[ "$(on 'sha256sum /tmp/boot.img' | cut -c1-64)" = "$want" ] || { echo "the copy on the phone is not the image: nothing written" >&2; exit 1; }
on 'dd if=/tmp/boot.img of=/dev/block/sda14 bs=4096 conv=fsync && sync && rm -f /tmp/boot.img'
got=$(on "echo 3 > /proc/sys/vm/drop_caches; dd if=/dev/block/sda14 bs=$size count=1 2>/dev/null | sha256sum" | cut -c1-64)
[ "$got" = "$want" ] || { echo "BOOT DOES NOT READ BACK AS WRITTEN: do not restart, flash again" >&2; exit 1; }
echo "written and read back; restart with: adb reboot"
