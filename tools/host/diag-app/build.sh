#!/bin/bash
# build.sh [OUT.ipa] -- B2LDiag.ipa (dev.b2l.diag, arm64, ad-hoc signed): the port's test and diagnostic app.
# Sideload: b2l-usb.py install B2LDiag.ipa --launch ; every test without a touch: b2l-usb.py open b2ldiag://all
# The shaders go in as source (Shaders.metal), compiled on the phone: no Metal toolchain needed on the Mac.
set -e
cd "$(dirname "$0")"
OUT=${1:-$PWD/B2LDiag.ipa}
W=$(mktemp -d)
APP=$W/Payload/B2LDiag.app
mkdir -p "$APP"
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
xcrun --sdk iphoneos clang -target arm64-apple-ios26.0 -isysroot "$SDK" -Os -fobjc-arc -Wall -Werror \
	-Wno-deprecated-declarations -DGLES_SILENCE_DEPRECATION \
	-framework UIKit -framework Foundation -framework AVFoundation -framework AVFAudio -framework AudioToolbox \
	-framework CoreHaptics -framework CoreMotion -framework CoreBluetooth -framework Metal -framework MetalKit \
	-framework GLKit -framework OpenGLES -framework QuartzCore -framework CoreGraphics main.m -o "$APP/B2LDiag"
cp Shaders.metal "$APP/"
P=$APP/Info.plist
plutil -create xml1 "$P"
for kv in CFBundleIdentifier=dev.b2l.diag CFBundleExecutable=B2LDiag CFBundleName=B2LDiag "CFBundleDisplayName=B2L Diag" \
	CFBundlePackageType=APPL CFBundleShortVersionString=1.0 CFBundleVersion=1 MinimumOSVersion=26.0 \
	CFBundleInfoDictionaryVersion=6.0 CFBundleDevelopmentRegion=fr \
	"NSMicrophoneUsageDescription=Test du micro (niveau pendant 2 s)" \
	"NSBluetoothAlwaysUsageDescription=Test de l'état du Bluetooth" \
	"NSCameraUsageDescription=Test de la lampe et des caméras" \
	"NSMotionUsageDescription=Test des capteurs de mouvement"; do
	plutil -insert "${kv%%=*}" -string "${kv#*=}" "$P"
done
plutil -insert UIDeviceFamily -json '[1]' "$P"
plutil -insert LSRequiresIPhoneOS -bool YES "$P"
plutil -insert UIRequiresFullScreen -bool YES "$P"
plutil -insert UILaunchScreen -json '{}' "$P"
plutil -insert CFBundleSupportedPlatforms -json '["iPhoneOS"]' "$P"
plutil -insert CFBundleURLTypes -json '[{"CFBundleURLName":"dev.b2l.diag","CFBundleURLSchemes":["b2ldiag"]}]' "$P"
/usr/bin/codesign --force --sign - --identifier dev.b2l.diag "$APP"
/usr/bin/codesign --verify "$APP"
rm -f "$OUT"
(cd "$W" && /usr/bin/zip -qr "$OUT" Payload)
rm -rf "$W"
echo "$OUT"
