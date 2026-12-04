#!/bin/bash
# B1L-0422: the macOS build of the Metal driver (same sources as build-metal-scion.sh, iOS), for macOS's WindowServer.
# libhakiosair (Mesa, C only: libSystem, libz, IOKit) is the iOS build retagged macOS with vtool; libhakiosmetal and the
# plug-in are compiled against the macOS SDK. The plug-in sets RWA_CPU_FALLBACK=1: without the Mali, Mesa's softpipe.
# Installed on the macOS root as /redwood/lib/{libhakiosair,libhakiosmetal}.dylib and
# /System/Library/Extensions/B2LMetal<set>.bundle (the name the kernel publishes as MetalPluginName).
# Output: ~/Developer/s10-port/build-metal/$V-macos.
set -euo pipefail
V=${V:-b2l-metal-v169}
R=$(cd "$(dirname "$0")/.." && pwd)
O=~/Developer/s10-port/build-metal/$V-macos
T=$O.src
SDK=$(xcrun --sdk macosx --show-sdk-path)
CC="xcrun --sdk macosx clang -target arm64e-apple-macos26.0 -isysroot $SDK -O2 -fno-ptrauth-returns -fno-ptrauth-calls -Wno-deprecated-declarations -Wno-unused"
M=${MESA_BUILD:-$(cd "$(dirname "$0")/.." && pwd)/out/mesa}/build-softpipe-panfrost/src/gallium/targets/hakiosair/libhakiosair.dylib
rm -rf "$O" "$T"; mkdir -p "$O" "$T"
cp "$R"/userspace/metal/scion/*.m "$R"/userspace/metal/scion/*.h "$T/"
/usr/bin/vtool -set-build-version macos 26.0 26.5 -replace -output "$O/libhakiosair.dylib" "$M"
/usr/bin/install_name_tool -id /redwood/lib/libhakiosair.dylib "$O/libhakiosair.dylib" 2>/dev/null || true
$CC -dynamiclib -install_name /redwood/lib/libhakiosmetal.dylib -I"$T" \
	-framework Foundation -framework IOKit -framework Metal -framework IOSurface -lobjc \
	-o "$O/libhakiosmetal.dylib" "$T/hakiosmetal_air.m" "$T/hakiosdrawable.m"
P=B2LMetal${V#b2l-metal-}
mkdir -p "$O/$P.bundle/Contents/MacOS"
$CC -bundle -o "$O/$P.bundle/Contents/MacOS/$P" "$R/userspace/metal/b2l_metal_plugin.m" \
	-framework Foundation -framework IOKit -lobjc "$O/libhakiosmetal.dylib"
cat > "$O/$P.bundle/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleIdentifier</key><string>dev.b2l.metal.$P</string>
	<key>CFBundleName</key><string>$P</string>
	<key>CFBundleExecutable</key><string>$P</string>
	<key>CFBundlePackageType</key><string>BNDL</string>
	<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
	<key>CFBundleVersion</key><string>1</string>
	<key>CFBundleSupportedPlatforms</key><array><string>MacOSX</string></array>
	<key>NSPrincipalClass</key><string>B2LMetalUIDevice</string>
</dict>
</plist>
PLIST
python3 "$R/scripts/unsign-branches.py" "$O"/*.dylib "$O/$P.bundle/Contents/MacOS/$P"
for f in "$O"/*.dylib "$O/$P.bundle/Contents/MacOS/$P"; do /usr/bin/codesign --force --sign - "$f"; done
rm -rf "$T"
find "$O" -type f -exec shasum -a 256 {} \;
