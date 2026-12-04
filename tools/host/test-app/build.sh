#!/bin/bash
# build.sh [OUT.ipa] -- B2LHello.ipa (dev.b2l.hello, arm64, ad-hoc signed), the test app for b2l-usb.py install
set -e
cd "$(dirname "$0")"
OUT=${1:-$PWD/B2LHello.ipa}
W=$(mktemp -d)
APP=$W/Payload/B2LHello.app
mkdir -p "$APP"
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
xcrun --sdk iphoneos clang -target arm64-apple-ios26.0 -isysroot "$SDK" -Os -fobjc-arc -Wall -Werror -Wno-deprecated-declarations \
	-framework UIKit -framework Foundation main.m -o "$APP/B2LHello"
plutil -create xml1 "$APP/Info.plist"
for kv in CFBundleIdentifier=dev.b2l.hello CFBundleExecutable=B2LHello CFBundleName=B2LHello \
	CFBundleDisplayName="B2L Hello" CFBundlePackageType=APPL CFBundleShortVersionString=1.0 CFBundleVersion=1 \
	MinimumOSVersion=26.0 CFBundleInfoDictionaryVersion=6.0; do
	plutil -insert "${kv%%=*}" -string "${kv#*=}" "$APP/Info.plist"
done
plutil -insert UIDeviceFamily -json '[1]' "$APP/Info.plist"
plutil -insert LSRequiresIPhoneOS -bool YES "$APP/Info.plist"
plutil -insert CFBundleSupportedPlatforms -json '["iPhoneOS"]' "$APP/Info.plist"
/usr/bin/codesign --force --sign - --identifier dev.b2l.hello "$APP"
/usr/bin/codesign --verify "$APP"
rm -f "$OUT"
(cd "$W" && /usr/bin/zip -qr "$OUT" Payload)
rm -rf "$W"
echo "$OUT"
