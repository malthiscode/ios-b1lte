#!/usr/bin/env bash
# The loader, and Mu's UEFI firmware for the S10 with that loader inside: OUT/loader.efi and OUT/SILICIUM_UEFI.fd.
#   MU=TREE OUT=DIR device/samsung/beyond1lte/image/firmware.sh
# MU: the Mu-Silicium tree made on the branch ios-27 (python3 tools/srctree.py boot/firmware/mu assemble), its BaseTools
# built. IOS: the unpacked iOS (../ios27). CLANG_BIN: a directory with clang and lld-link. The tree is put back at the end.
set -euo pipefail
TOP=$(cd "$(dirname "$0")/../../../.." && pwd)
MU=$(cd "${MU:?the Mu-Silicium tree}" && pwd); mkdir -p "${OUT:?where to write}"; OUT=$(cd "$OUT" && pwd)
export IOS=${IOS:-$TOP/../ios27} PYTHON_COMMAND=${PYTHON3:-python3}
[ -s "$IOS/DeviceTree.bin" ] || { echo "no $IOS/DeviceTree.bin: the loader would hold no iPhone's identity" >&2; exit 1; }
LOADER_OUT=$OUT LOADER_CFLAGS='-DPAYLOAD_BASE=0x8E000000ULL -DPAYLOAD_MAX_SIZE=0x08000000ULL -DPAYLOAD_PARTITION="BOOT" -DLOG_PARTITION_DQMDBG' \
	bash "$TOP/arch/arm64/boot/build.sh"

PKG=$MU/Platforms/Samsung/beyond1ltePkg; DRIVERS=$MU/Silicon/Samsung/SamsungPkg/Drivers; HERE=$TOP/device/samsung/beyond1lte/mu
KEEP=$(mktemp -d)
CHANGED=("$PKG/Include/DXE.inc" "$PKG/beyond1lte.dsc" "$PKG/Drivers/B2LTouchDxe/B2LTouchDxe.c" "$DRIVERS/UfsDxe/UfsDxe.c" "$DRIVERS/UfsDxe/UfsDxe.h")
EFI=$PKG/B2LXnuEmbedded/XnuLoader.efi
for i in "${!CHANGED[@]}"; do cp -p "${CHANGED[$i]}" "$KEEP/$i"; done
[ ! -f "$EFI" ] || cp -p "$EFI" "$KEEP/efi"
put_back() {
	for i in "${!CHANGED[@]}"; do cp -p "$KEEP/$i" "${CHANGED[$i]}"; done
	if [ -f "$KEEP/efi" ]; then cp -p "$KEEP/efi" "$EFI"; else rm -f "$EFI"; fi
	rm -rf "$PKG/Drivers/B2LUsbDeviceDxe" "$KEEP"; rm -f "$DRIVERS"/UfsDxe/*.orig
}
trap put_back EXIT
cp "$OUT/loader.efi" "$EFI"
patch -s -p1 -d "$DRIVERS" < "$HERE/ufs-flush.patch"
rm -rf "$PKG/Drivers/B2LUsbDeviceDxe"; cp -R "$HERE/B2LUsbDeviceDxe" "$PKG/Drivers/"
# the USB driver in; the touch driver's timer off (the kernel reads the chip); each change must have been made once
"$PYTHON_COMMAND" - "$PKG" <<'E'
import sys
def change(path, old, new):
    text = open(path).read()
    assert text.count(old) == 1, f'{path}: {old!r} is there {text.count(old)} times'
    open(path, 'w').write(text.replace(old, new))
p, usb = sys.argv[1], '  %sbeyond1ltePkg/Drivers/B2LUsbDeviceDxe/B2LUsbDeviceDxe.inf\n'
open(p + '/Include/DXE.inc', 'a').write(usb % 'INF ')
touch = '  beyond1ltePkg/Drivers/B2LTouchDxe/B2LTouchDxe.inf\n'
change(p + '/beyond1lte.dsc', touch, touch + usb % '')
change(p + '/Drivers/B2LTouchDxe/B2LTouchDxe.c', ' TimerPeriodic,\n', ' TimerCancel,\n')
E
export WORKSPACE=$MU EDK_TOOLS_PATH=$MU/Mu_Basecore/BaseTools B2L_BOARD=beyond1lte
export EDK_TOOLS_BIN=$EDK_TOOLS_PATH/Source/C/bin CLANG_BIN=${CLANG_BIN:-$(dirname "$(command -v clang)")}/
export PATH=$EDK_TOOLS_PATH/BinWrappers/PosixLike:$EDK_TOOLS_BIN:$CLANG_BIN:$PATH
PACKAGES_PATH=$MU/Mu_Basecore:$MU/Platforms/Samsung:$MU/Common/Mu:$MU/Common/Mu_OEM_Sample:$MU/Silicon/Samsung:$MU/Silicon/Silicium
for d in Silicium-ACPI Silicium-ACPI/Platforms/Samsung Silicium-ACPI/SoCs/Samsung; do [ ! -d "$MU/$d" ] || PACKAGES_PATH=$PACKAGES_PATH:$MU/$d; done
export PACKAGES_PATH
(cd "$MU" && build -a AARCH64 -t CLANGPDB -b RELEASE -n 4 -p beyond1ltePkg/beyond1lte.dsc \
	-D FD_BASE=0xC9000000 -D FD_SIZE=0x400000 -D FD_BLOCKS=0x400 -D ENABLE_SECUREBOOT=0 -D DEVICE_MODEL=0)
cp "$MU/Build/beyond1ltePkg/RELEASE_CLANGPDB/FV/SILICIUM_UEFI.fd" "$OUT/"
