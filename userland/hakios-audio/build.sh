#!/bin/bash
# HakiosAudio.driver for iOS 27 on the S10. Output: ~/Developer/s10-port/build-audio/$V/{HakiosAudio, Info.plist}.
# SYSTEM gets /$V (GL_BUILD=~/Developer/s10-port/build-audio b1l-tools/system-add-fast.sh $V); the kernel publishes it
# to /System/Library/Audio/Plug-Ins/HAL/HakiosAudio.driver/ (kernel/overlay/bsd/kern/b2l_audio_seed.h, B2L_HAUD_V).
set -euo pipefail
V=${V:-b2l-audio-v3}
D=$(cd "$(dirname "$0")" && pwd)
O=~/Developer/s10-port/build-audio/$V
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
rm -rf "$O"; mkdir -p "$O"
xcrun --sdk iphoneos clang -target arm64e-apple-ios26.0 -isysroot "$SDK" -O1 -Wall -bundle -framework CoreFoundation \
	-DHAKIOS_IOS27 -I"$D" -o "$O/HakiosAudio" "$D/audio_plugin.c"
/usr/bin/codesign --force --sign - --identifier com.hakios.audio "$O/HakiosAudio"
cp "$D/Info.plist" "$O/Info.plist"
plutil -lint "$O/Info.plist"
shasum -a 256 "$O"/*
