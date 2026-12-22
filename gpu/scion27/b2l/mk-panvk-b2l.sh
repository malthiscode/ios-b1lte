#!/bin/sh
# B2L: Scion's PanVK engine for the Galaxy S10 (Mali-G76, Bifrost v7), built with Scion's own scripts on this Mac (Intel,
# no Homebrew), into out/panvk:
#   panvk   Mesa 26.2.6 + Scion's patches (tools/ios27/metal/mk-panvk27.sh) for iOS arm64; Mesa builds PanVK's per-arch
#           libraries for v6 and v7 (Bifrost, job manager) and v10-v14 into the one dylib. The DRM shim is ours, for
#           HakiosMali (b2l/panvk-drm over gpu/mesa/hakios-drm), in place of Scion's starbite-drm (StarbiteMali).
#   bridge  libnative_metal_bridge.a for aarch64-apple-ios (tools/ios27/metal2/build-m2v-bridge.sh; M2V_REPIN=1 for the
#           46e7cc96 runtime). metal2vulkan (GPL-2.0+ OR LGPL-3.0+) is cloned under out/panvk/build/m2v, never in the tree.
#   mali    libmali_metal.dylib and mmtest (tools/ios27/metal2/mk-mmtest.sh, MMARCH=7) from our mali-metal tree, over the same shim.
#   bundle  StarbiteMetal.bundle (frontend + bridge + PanVK + libmali_metal; tools/ios27/metal/mk-bundle27.sh) and m2vtest,
#           staged as on the phone under out/panvk/stage (needs Xcode's Metal Toolchain for the frontend's .metal files).
#   relink  PanVK linked again (the end of panvk, alone)
#   gpu/scion27/b2l/mk-panvk-b2l.sh [panvk|relink|bridge|mali|bundle]...       (default: panvk bridge mali bundle)
# Needs (out/panvk, made once, see the hand-over note): hostenv (conda: LLVM 23, clang, SPIRV-LLVM-Translator, SPIRV-Tools,
# pkg-config, bison, flex), libclc-env (conda: libclc), rust (rustup 1.98.0 + aarch64-apple-ios, under out/rust), and
# out/venv312 (python with mako, pyyaml, packaging); meson and ninja from TOOLS.
set -eu
SC=$(cd "$(dirname "$0")/.." && pwd)                    # gpu/scion27
R=$(cd "$SC/../.." && pwd)
O=${O:-$R/out/panvk}
E=${HOSTENV:-$O/hostenv} C=${LIBCLC:-$O/libclc-env}
TOOLS=${TOOLS:-$HOME/Developer/tools/mamba/envs/s10/bin}
export W=$O/metal27
export DEVELOPER_DIR=${DEVELOPER_DIR:-$(xcode-select -p)}
export IOS_SDK=${IOS_SDK:-$(xcrun --sdk iphoneos --show-sdk-path)}
export MESA_TARBALL=${MESA_TARBALL:-$R/out/scion27/mali-metal/out/mesa/mesa-26.2.6.tar.xz}
# only these tools from the envs on PATH (their bin directories also hold a clang, ar and ld)
mkdir -p "$W" "$O/hostbin" "$O/ios"
ln -sfn "${VENV:-$R/out/venv312}" "$W/venv"
tool() { rm -f "$O/hostbin/$2"; printf '#!/bin/sh\nexec %s "$@"\n' "$1/$2" > "$O/hostbin/$2"; chmod +x "$O/hostbin/$2"; }
for t in llvm-config pkg-config bison flex; do tool "$E/bin" $t; done   # (not symlinks: conda's pkg-config finds itself by its path)
for t in meson ninja; do tool "$TOOLS" $t; done
export PATH=$O/hostbin:$PATH

panvk() {
	# the shim PanVK compiles as src/starbite-drm: ours over hakios-drm, with Scion's diagnostics (starbite_diag.c) as they are
	export SBDRM=$O/drm-shim
	rm -rf "$SBDRM" && mkdir -p "$SBDRM"
	cp "$SC"/b2l/panvk-drm/* "$SBDRM"/
	cp "$R/gpu/mesa/hakios-drm/hakios.drm.c" "$SBDRM"/
	cp "$R/gpu/mesa/hakios-drm/xf86drm.h" "$SBDRM/hakios_xf86drm.h"
	cp "$SC/tools/ios27/mesa-ios/starbite-drm/starbite_diag.c" "$SC/tools/ios27/mesa-ios/starbite-drm/starbite_drm_private.h" "$SBDRM"/
	# the host tools' environment (mk-panvk27.sh sources it): conda's LLVM found by llvm-config, its libraries by rpath
	cat > "$O/host-env.sh" <<-EOF
	export PATH=$O/hostbin:\$PATH
	export PKG_CONFIG_PATH=$E/lib/pkgconfig:$E/share/pkgconfig:$C/share/pkgconfig
	export LDFLAGS="-Wl,-rpath,$E/lib"
	EOF
	export B2L_HOST_ENV=$O/host-env.sh
	bash "$SC/tools/ios27/metal/mk-panvk27.sh"
	relink
}

# Mesa links with -undefined dynamic_lookup: about 7400 weak entry points no one defines are left to dyld, which looks each
# up in every image of the process, and ld then writes the old dyld opcodes. Linked again with those names defined as 0
# (what dyld would have found) and with chained fixups, as libmali_metal.dylib has.
relink() {
	b=$W/build/mesa/build-vk26 l=src/panfrost/vulkan/libvulkan_panfrost.dylib t=$O/relink
	mkdir -p "$t"
	(cd "$b" && ninja -t commands -s $l) > "$t/link"
	grep -q -- '-Wl,-undefined,dynamic_lookup' "$t/link" || { echo "relink: another link command than expected"; exit 1; }
	(cd "$b" && sh "$t/link" 2> /dev/null)
	nm -mu "$b/$l" | sed -n 's/.*weak external \([^ ]*\) (dynamically looked up)/\1/p' | sort -u |
		awk '{ print ".private_extern " $1 "\n" $1 " = 0" }' > "$t/absent.s"
	xcrun --sdk iphoneos clang -arch arm64 -mios-version-min=16.0 -c "$t/absent.s" -o "$t/absent.o"
	sed "s|-Wl,-undefined,dynamic_lookup|$t/absent.o -Wl,-fixup_chains -Wl,-dead_strip|" "$t/link" > "$t/link2"
	(cd "$b" && sh "$t/link2" 2> "$t/log") || { cat "$t/log"; exit 1; }
	otool -l "$b/$l" | grep -q LC_DYLD_CHAINED_FIXUPS || { echo "relink: no chained fixups"; exit 1; }
	cp "$b/$l" "$O/ios/"
}

bridge() {
	export CARGO_HOME=${CARGO_HOME:-$R/out/rust/cargo} RUSTUP_HOME=${RUSTUP_HOME:-$R/out/rust/rustup}
	export PATH=$CARGO_HOME/bin:$PATH CARGO_BUILD_JOBS=${CARGO_BUILD_JOBS:-4}
	export M2V_BUILD=$O/build LLVM_AS=${LLVM_AS:-$TOOLS/llvm-as}
	nice -n 10 sh "$SC/tools/ios27/metal2/build-m2v-bridge.sh" ios
	d=m2v-bridge; [ "${M2V_REPIN:-0}" != 1 ] || d=m2v-bridge-repin
	cp "$O/build/$d/ios/libnative_metal_bridge.a" "$O/ios/"
}

# mali-metal (our tree, Bifrost v7) against this Mesa build's v7 libraries and the same DRM shim as PanVK (made by panvk)
mali_env() { export SB=$SC SBDRM=$O/drm-shim MMARCH=7 LLVM_AS=${LLVM_AS:-$TOOLS/llvm-as}; }
mali() {
	mali_env
	TARGETS="mmtest dylib" sh "$SC/tools/ios27/metal2/mk-mmtest.sh"
	cp "$W/stage/mmtest" "$W/stage/libmali_metal.dylib" "$O/ios/"
}

# the bundle (libmali_metal.dylib built in, NATIVE_METAL=0 leaves it out) and m2vtest, then out/panvk/stage as on the phone
bundle() {
	mali_env
	# Xcode's Metal Toolchain, not installed here: the compiler from its image mounted read-only under out/panvk (see the note)
	mt=$O/metal-toolchain-mnt/Metal.xctoolchain/usr/bin/metal
	[ -n "${METAL:-}" ] || [ ! -x "$mt" ] || export METAL="env SDKROOT=$IOS_SDK $mt"
	BRIDGE=${BRIDGE:-$O/ios/libnative_metal_bridge.a} sh "$SC/tools/ios27/metal/mk-bundle27.sh"
	S=$O/stage
	rm -rf "$S" && mkdir -p "$S/System/Library/Extensions" "$S/usr/local/bin" "$S/private/var/tmp"
	cp -R "$W/stage/StarbiteMetal.bundle" "$S/System/Library/Extensions/"
	cp "$W/stage/m2vtest" "$S/usr/local/bin/"
	[ ! -f "$W/stage/mmtest" ] || cp "$W/stage/mmtest" "$S/private/var/tmp/"
	(cd "$S" && find . -type f | sort | xargs ls -la)
}

[ $# -gt 0 ] || set -- panvk bridge mali bundle
for step; do
	case $step in panvk|relink|bridge|mali|bundle) "$step";; *) echo "usage: $0 [panvk|relink|bridge|mali|bundle]..."; exit 2;; esac
done
ls -la "$O/ios"
