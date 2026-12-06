#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause
# GPU step G5 (docs/gpu/plan.md): Mesa 25.0.7's panfrost (Bifrost compiler) as libOSMesa for iOS 26 arm64e,
# talking to the kernel's HakiosMali service through HakiOS's libdrm stand-in. The source tree is Mesa 25.0.7 +
# gpu/mesa (our files and patches, assembled by tools/srctree.py; it replaced Scion's tools/mesa/*.patch + apply.py).
# Output: $B/out/libOSMesa.8.dylib (install name /usr/local/lib/b2l-gl/libOSMesa.8.dylib), exported-gl.txt, gl.xml.
#   bash scripts/build-mesa.sh            (DRIVERS=softpipe,panfrost by default; MESA_BUILD=out/mesa by default)
set -euo pipefail
RROOT=$(cd "$(dirname "$0")/.." && pwd)
VERSION=25.0.7
B=${MESA_BUILD:-$RROOT/out/mesa}
SDK=$(xcrun --sdk iphoneos --show-sdk-path)
CC=$(xcrun --sdk iphoneos -f clang)
CXX=$(xcrun --sdk iphoneos -f clang++)
TARGET=arm64e-apple-ios26.0
mkdir -p "$B/out"
# Refuses to overwrite a tree with changes that are not in the repository (then: tools/srctree.py gpu/mesa export).
python3 "$RROOT/tools/srctree.py" gpu/mesa assemble --tree "$B/mesa-$VERSION"
cd "$B"
if [ ! -x venv/bin/python3 ]; then
	python3 -m venv venv
	venv/bin/pip -q install mako pyyaml packaging
fi
# The assembled tree is a git checkout (tools/srctree.py); keep the version string the plain "Mesa 25.0.7" it always was.
export MESA_GIT_SHA1_OVERRIDE=
export PATH=$B/venv/bin:$HOME/Developer/tools/mamba/envs/s10/bin:$PATH
# B1L-0075: -fno-ptrauth-returns. The Exynos 9820 has no PAC, so every signed return (retab) of an arm64e function
# is a trap the kernel emulates (~11 us); a draw through Mesa returned from hundreds of functions (1.2-3.4 ms a draw,
# B1L-0074). Signing a return address is private to the function, so leaving it out changes no ABI; signed calls
# through function pointers (blraaz), which callbacks handed to the system rely on, are kept.
# B1L-0076: -fno-ptrauth-calls as well. This kernel's arm64e emulation is the stripped-pointer ABI (b2l_arm64e_compat.c):
# pac* leaves a pointer as it is and aut*/blraa* accept an unsigned one, so unsigned function pointers crossing into
# the system (callbacks) and signed ones coming out of it (dlsym) are the same thing here.
cat > cross.ini.new <<INI
[binaries]
c = ['$CC', '-target', '$TARGET', '-isysroot', '$SDK', '-fno-ptrauth-returns', '-fno-ptrauth-calls']
cpp = ['$CXX', '-target', '$TARGET', '-isysroot', '$SDK', '-fuse-cxa-atexit', '-fno-ptrauth-returns', '-fno-ptrauth-calls']
objc = ['$CC', '-target', '$TARGET', '-isysroot', '$SDK', '-fno-ptrauth-returns', '-fno-ptrauth-calls']
ar = '$(xcrun -f ar)'
ranlib = '$(xcrun -f ranlib)'
strip = '$(xcrun -f strip)'
pkg-config = 'false'
[host_machine]
system = 'darwin'
subsystem = 'ios'
cpu_family = 'aarch64'
cpu = 'arm64'
endian = 'little'
[properties]
needs_exe_wrapper = true
INI
DRIVERS_=${DRIVERS:-softpipe,panfrost}
if ! cmp -s cross.ini.new cross.ini; then rm -rf build-${DRIVERS_//,/-}; mv cross.ini.new cross.ini; else rm -f cross.ini.new; fi
DRIVERS=${DRIVERS:-softpipe,panfrost}
BUILD=build-${DRIVERS//,/-}
# B1L-0089: B2L_MESA_ASSERTS=1 builds Mesa with its assertions on (-Db_ndebug=false); libhakiosair's own __assert_rtn
# (gpu/mesa/air) writes a failed one to the kernel's log and carries on, so the driver's real compile path says which
# shader breaks a rule instead of producing code the Mali stops on. Changing it reconfigures the build directory.
NDEBUG=true; [ "${B2L_MESA_ASSERTS:-0}" = 1 ] && NDEBUG=false
if [ -f $BUILD/build.ninja ] && ! grep -q "b_ndebug=$NDEBUG" $BUILD/.b2l-ndebug 2>/dev/null; then
	meson configure $BUILD -Db_ndebug=$NDEBUG > /dev/null
fi
# B1L-0095: Mesa's shader cache on (the Mali's binaries kept in /b2l-dump/mesa-cache, gpu/mesa/air)
if [ -f $BUILD/build.ninja ] && ! grep -q "shader-cache=enabled" $BUILD/.b2l-shader-cache 2>/dev/null; then
	meson configure $BUILD -Dshader-cache=enabled > /dev/null && echo "shader-cache=enabled" > $BUILD/.b2l-shader-cache
fi
[ -f $BUILD/build.ninja ] || meson setup $BUILD mesa-$VERSION --cross-file cross.ini --wrap-mode=nofallback \
	--prefix=/usr/local/lib/b2l-gl --libdir=. --buildtype=release -Db_ndebug=$NDEBUG \
	-Dplatforms= -Dgallium-drivers="$DRIVERS" -Dvulkan-drivers= -Dglx=disabled -Degl=disabled -Dgbm=disabled \
	-Dosmesa=true -Dllvm=disabled -Dshared-glapi=enabled -Dgles1=disabled -Dgles2=enabled -Dopengl=true \
	-Dzstd=disabled -Dxmlconfig=disabled -Dexpat=disabled -Dshader-cache=enabled -Dvalgrind=disabled \
	-Dlibunwind=disabled -Dglvnd=disabled -Dvideo-codecs= -Dtools= -Dgallium-vdpau=disabled -Dgallium-va=disabled \
	-Dgallium-xa=disabled -Dlmsensors=disabled -Dbuild-tests=false > meson-setup.log
ninja -C $BUILD > ninja.log
echo "b_ndebug=$NDEBUG" > $BUILD/.b2l-ndebug   # (after a good build: a fresh build directory has no file before meson setup)
# B1L-0070: libhakiosair (the Metal driver's compiler library) is not a default target: built by name
ninja -C $BUILD src/gallium/targets/hakiosair/libhakiosair.dylib >> ninja.log
"$(xcrun -f strip)" -x -o out/libOSMesa.8.dylib $BUILD/src/gallium/targets/osmesa/libOSMesa.8.dylib
install_name_tool -id /usr/local/lib/b2l-gl/libOSMesa.8.dylib out/libOSMesa.8.dylib
/usr/bin/codesign --force --sign - out/libOSMesa.8.dylib
nm -gU out/libOSMesa.8.dylib | awk '$3 ~ /^_gl/ { print substr($3, 2) }' > out/exported-gl.txt
cp mesa-$VERSION/src/mapi/glapi/registry/gl.xml out/gl.xml
echo "build-mesa.sh: Mesa $VERSION ($DRIVERS): $B/out/libOSMesa.8.dylib, $(stat -f %z out/libOSMesa.8.dylib) bytes, $(wc -l < out/exported-gl.txt) gl* functions"
