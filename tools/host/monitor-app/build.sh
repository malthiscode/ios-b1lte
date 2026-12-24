#!/bin/bash
# build.sh OUT.ipa   S10 Monitor for the phone (dev.s10.monitor, arm64, ad-hoc signed). Then: b2l-usb.py install OUT.ipa
# build.sh OUT.app   the same app for this Mac (Catalyst), to try it without the phone: OUT.app/Contents/MacOS/S10Monitor -selftest
# OUT must stay out of the repository. Needs Xcode with its Metal toolchain.
set -euo pipefail
cd "$(dirname "$0")"
OUT=${1:?usage: build.sh OUT.ipa | OUT.app}
case $OUT in /*) ;; *) echo "build.sh: OUT must be an absolute path" >&2; exit 2 ;; esac
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
# not built yet: Checks.swift, the sensors, sound, network and system tests of the next version
SWIFT="App.swift Core.swift GPU.swift Perf.swift SelfTest.swift Server.swift Smooth.swift"
if [[ $OUT == *.ipa ]]; then
	SDK=$(xcrun --sdk iphoneos --show-sdk-path) TARGET=arm64-apple-ios26.0 AIR=air64-apple-ios26.0 MORE=(-framework OpenGLES)
	APP=$W/Payload/S10Monitor.app; BIN=$APP; RES=$APP; PLIST=$APP/Info.plist PLATFORM=iPhoneOS
else
	SDK=$(xcrun --sdk macosx --show-sdk-path) TARGET=$(uname -m)-apple-ios26.0-macabi AIR=air64-apple-ios26.0-macabi
	MORE=(-Fsystem "$SDK/System/iOSSupport/System/Library/Frameworks" -I "$SDK/System/iOSSupport/usr/lib/swift" -L "$SDK/System/iOSSupport/usr/lib/swift")
	APP=$W/S10Monitor.app; BIN=$APP/Contents/MacOS; RES=$APP/Contents/Resources; PLIST=$APP/Contents/Info.plist PLATFORM=MacOSX
fi
export SDKROOT=$SDK   # or xcrun gives its tools the Mac's
mkdir -p "$BIN" "$RES"
CFLAGS=(-target "$TARGET" -isysroot "$SDK" -Os -fobjc-arc -Wall -Wextra -Werror -DGLES_SILENCE_DEPRECATION)
[[ $OUT == *.ipa ]] || CFLAGS+=(-iframework "$SDK/System/iOSSupport/System/Library/Frameworks")
xcrun clang "${CFLAGS[@]}" -c Sys.m -o "$W/Sys.o"
xcrun swiftc -target "$TARGET" -sdk "$SDK" -O -wmo -swift-version 5 -warnings-as-errors -parse-as-library -module-name S10Monitor \
	-import-objc-header Sys.h $SWIFT "$W/Sys.o" "${MORE[@]}" -framework Metal -framework MetalKit -framework UIKit -o "$BIN/S10Monitor"
xcrun metal -target "$AIR" -Wall -Werror Shaders.metal -o "$RES/default.metallib"

plutil -create xml1 "$PLIST"
for kv in CFBundleIdentifier=dev.s10.monitor CFBundleExecutable=S10Monitor CFBundleName="S10 Monitor" CFBundleDisplayName="S10 Monitor" \
	CFBundlePackageType=APPL CFBundleShortVersionString=1.0 CFBundleVersion=1 MinimumOSVersion=26.0 \
	CFBundleInfoDictionaryVersion=6.0 CFBundleDevelopmentRegion=fr; do
	plutil -insert "${kv%%=*}" -string "${kv#*=}" "$PLIST"
done
plutil -insert UIDeviceFamily -json '[1,2]' "$PLIST"
plutil -insert LSRequiresIPhoneOS -bool YES "$PLIST"
plutil -insert UILaunchScreen -json '{}' "$PLIST"
plutil -insert UIFileSharingEnabled -bool YES "$PLIST"
plutil -insert LSSupportsOpeningDocumentsInPlace -bool YES "$PLIST"
plutil -insert CFBundleSupportedPlatforms -json "[\"$PLATFORM\"]" "$PLIST"
plutil -insert UISupportedInterfaceOrientations -json '["UIInterfaceOrientationPortrait"]' "$PLIST"
plutil -insert CFBundleURLTypes -json '[{"CFBundleURLName":"dev.s10.monitor","CFBundleURLSchemes":["s10monitor"]}]' "$PLIST"
[[ $OUT == *.ipa ]] || { plutil -remove LSRequiresIPhoneOS "$PLIST"; plutil -insert LSMinimumSystemVersion -string 26.0 "$PLIST"; }

/usr/bin/codesign --force --sign - --identifier dev.s10.monitor "$APP"
/usr/bin/codesign --verify --strict "$APP"
rm -rf "$OUT"
if [[ $OUT == *.ipa ]]; then (cd "$W" && /usr/bin/zip -qry "$OUT" Payload); else mv "$APP" "$OUT"; fi
echo "$OUT"
