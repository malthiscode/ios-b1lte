#!/bin/bash
# build.sh OUT.ipa   S10 Arcade for the phone (dev.s10.arcade, arm64, ad-hoc signed): a 3D game, a sight test of the GPU, a growing load. Then: b2l-usb.py install OUT.ipa
# build.sh OUT.app   the same for this Mac (Catalyst): OUT.app/Contents/MacOS/S10Arcade -selftest, or -shot DIR [-plain] for a PNG of every picture (-plain: no MSAA)
# OUT must stay out of the repository. Needs Xcode with its Metal toolchain.
set -euo pipefail
cd "$(dirname "$0")"
OUT=${1:?usage: build.sh OUT.ipa | OUT.app}
case $OUT in /*) ;; *) echo "build.sh: OUT must be an absolute path" >&2; exit 2 ;; esac
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
SWIFT="App.swift Game.swift Renderer.swift"
if [[ $OUT == *.ipa ]]; then
	SDK=$(xcrun --sdk iphoneos --show-sdk-path) TARGET=arm64-apple-ios26.0 AIR=air64-apple-ios26.0 MORE=(-framework SwiftUI)
	APP=$W/Payload/S10Arcade.app; BIN=$APP; RES=$APP; PLIST=$APP/Info.plist PLATFORM=iPhoneOS
else
	SDK=$(xcrun --sdk macosx --show-sdk-path) TARGET=$(uname -m)-apple-ios26.0-macabi AIR=air64-apple-ios26.0-macabi
	MORE=(-Fsystem "$SDK/System/iOSSupport/System/Library/Frameworks" -I "$SDK/System/iOSSupport/usr/lib/swift" -L "$SDK/System/iOSSupport/usr/lib/swift")
	APP=$W/S10Arcade.app; BIN=$APP/Contents/MacOS; RES=$APP/Contents/Resources; PLIST=$APP/Contents/Info.plist PLATFORM=MacOSX
fi
export SDKROOT=$SDK   # or xcrun gives its tools the Mac's
mkdir -p "$BIN" "$RES"
xcrun swiftc -target "$TARGET" -sdk "$SDK" -O -wmo -swift-version 5 -warnings-as-errors -parse-as-library -module-name S10Arcade \
	$SWIFT "${MORE[@]}" -framework Metal -framework MetalKit -framework UIKit -o "$BIN/S10Arcade"
xcrun metal -target "$AIR" -Wall -Werror Shaders.metal -o "$RES/default.metallib"

plutil -create xml1 "$PLIST"
for kv in CFBundleIdentifier=dev.s10.arcade CFBundleExecutable=S10Arcade CFBundleName="S10 Arcade" CFBundleDisplayName="S10 Arcade" \
	CFBundlePackageType=APPL CFBundleShortVersionString=1.0 CFBundleVersion=1 MinimumOSVersion=26.0 \
	CFBundleInfoDictionaryVersion=6.0 CFBundleDevelopmentRegion=fr; do
	plutil -insert "${kv%%=*}" -string "${kv#*=}" "$PLIST"
done
plutil -insert UIDeviceFamily -json '[1,2]' "$PLIST"
plutil -insert LSRequiresIPhoneOS -bool YES "$PLIST"
plutil -insert UILaunchScreen -json '{}' "$PLIST"
plutil -insert CFBundleSupportedPlatforms -json "[\"$PLATFORM\"]" "$PLIST"
plutil -insert UISupportedInterfaceOrientations -json '["UIInterfaceOrientationPortrait"]' "$PLIST"
[[ $OUT == *.ipa ]] || { plutil -remove LSRequiresIPhoneOS "$PLIST"; plutil -insert LSMinimumSystemVersion -string 26.0 "$PLIST"; }

/usr/bin/codesign --force --sign - --identifier dev.s10.arcade "$APP"
/usr/bin/codesign --verify --strict "$APP"
rm -rf "$OUT"
if [[ $OUT == *.ipa ]]; then (cd "$W" && /usr/bin/zip -qry "$OUT" Payload); else mv "$APP" "$OUT"; fi
echo "$OUT"
