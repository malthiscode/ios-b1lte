#!/bin/bash
# build.sh [OUT] -- appinst (arm64, ad-hoc signed with its entitlements), for the boot image: /hakios/bin/appinst, and in
# etc/rc.jobs the line "/hakios/bin/appinst watch &" before the other jobs. OUT must stay out of the repository.
set -e
cd "$(dirname "$0")"
OUT=${1:?usage: build.sh OUT}
xcrun --sdk iphoneos clang -target arm64-apple-ios26.0 -Os -fobjc-arc -Wall -Wextra -Werror -framework Foundation appinst.m -o "$OUT"
/usr/bin/codesign --force --sign - --identifier dev.s10.appinst --entitlements appinst.entitlements "$OUT"
/usr/bin/codesign --verify "$OUT"
echo "$OUT"
