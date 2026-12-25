#!/bin/sh
# mmtest for the phone (M1 of docs/ios27/NATIVE-METAL.md): mali-metal (the native Metal driver's encoder and objects) and
# mali-metal/mmtest/mmtest.c, linked against the Panfrost libraries of the bundle's own Mesa build (mk-panvk27.sh's
# build-vk26: the same Mesa 26.2.6 and patches) and the repository's starbite-drm, arm64, ad hoc signed -> $W/stage/mmtest
# (unstripped copy in $W/sym). Nothing of it goes into the bundle or the root: it is pushed to /private/var/tmp for the test
# (notes: phone sheet N1). Off by default in every sense: no process loads mali-metal from this.
#   DEVELOPER_DIR=<Xcode 16.4> [W=...] tools/ios27/metal2/mk-mmtest.sh   (after mk-panvk27.sh)
#   SYNTAX_ONLY=1 ... : compile every file with -fsyntax-only and stop (no Mesa build needed beyond its source and the
#                       generated headers of build-vk26; the check the Mac mini can run in a few MB)
#   TARGETS="mmtest dylib" ...: also (or with TARGETS=dylib only) $W/stage/libmali_metal.dylib, the driver as the bundle's
#                       frontend opens it when /var/local/mtl2-native lists a process (mk-bundle27.sh builds it in unless NATIVE_METAL=0):
#                       exports mmd_abi, mmd_abi_count and mm_set_refusal_hook only (tools/ios27/metal/gen-native-dispatch.py)
set -e
W=${W:-$PWD/build/metal27}; SB=${SB:-$(cd "$(dirname "$0")/../../.." && pwd)}; cd "$SB"
: "${DEVELOPER_DIR:?set DEVELOPER_DIR to an Xcode}"; export DEVELOPER_DIR
CC="xcrun --sdk iphoneos clang -arch arm64 -mios-version-min=16.0"
MB=$W/build/mesa/build-vk26
MM=$SB/mali-metal
DRM=${SBDRM:-$SB/tools/ios27/mesa-ios/starbite-drm}   # B2L: SBDRM=<dir> another DRM shim (ours, for HakiosMali)
MMARCH=${MMARCH:-6}   # B2L: MMARCH=7 for the G76 (Bifrost v7): Mesa's v7 libraries and -DPAN_ARCH=7
O=$W/mmtest
[ -f "$MB/compile_commands.json" ] || { echo "mk-mmtest: no $MB (run tools/ios27/metal/mk-panvk27.sh first)"; exit 1; }
rm -rf "$O" && mkdir -p "$O/gen" $W/stage $W/sym

# The generated ABI (every nmb_* of the bridge, a refusing stub for each one mali-metal does not implement).
python3 "$MM/tools/gen-stubs.py" tools/ios27/metal2/bridge/NativeMetalObjects.h "$MM/src/objects.c" "$O/gen"
python3 "$MM/tools/compiler-id.py" "$O/gen/mm_compiler_id.h"

# Mesa's include paths and definitions for Panfrost v6, from the compile command of pan_desc.c in the v6 library (as
# mali-metal/tools/mesa-host.sh takes them for the host).
python3 - "$MB" "$O/mesa.cflags" "$MMARCH" <<'EOF'
import json, os, shlex, sys
build, out = sys.argv[1], sys.argv[2]
for e in json.load(open(os.path.join(build, "compile_commands.json"))):
    if e["file"].endswith("src/panfrost/lib/pan_desc.c") and "libpan-arch-v" + sys.argv[3] in e.get("command", e.get("output", "")):
        args = shlex.split(e["command"])
        break
else:
    sys.exit("mk-mmtest: no compile command for the v6 descriptor library in " + build)
keep = []
for a in args:
    if a.startswith("-I"):
        keep.append("-I" + os.path.normpath(os.path.join(e["directory"], a[2:])))
    elif a.startswith("-D") and not a.startswith("-DPAN_ARCH") and shlex.quote(a) == a:
        # (the string-valued definitions, PACKAGE_VERSION and the like, are only for Mesa's own .c files; they would
        # need a second round of shell quoting through $(cat ...), so they are left out)
        keep.append(a)
keep.append("-I" + os.path.join(build, "src/panfrost/lib"))
open(out, "w").write(" ".join(keep) + "\n")
EOF
MESA_CFLAGS=$(cat "$O/mesa.cflags")
AIR=$SB/tools/mesa/air
FLAGS="-std=c11 -O2 -g -Wall -Werror -Wno-unused-function -DPAN_ARCH=$MMARCH -Wno-shift-count-overflow -I$MM/include -I$MM/src -I$MM/tables/include -I$DRM -Itools/ios27/metal2/bridge -I$O/gen -I$AIR"
# The test frame's Metal shaders (mali-metal/shaders/mm_tri_*.ll, AIR written by hand) as bitcode arrays. Xcode has no
# llvm-as: LLVM_AS names one (Homebrew's LLVM by default).
LLVM_AS=${LLVM_AS:-/opt/homebrew/opt/llvm/bin/llvm-as}
[ -x "$LLVM_AS" ] || command -v "$LLVM_AS" >/dev/null 2>&1 || { echo "mk-mmtest: no llvm-as at $LLVM_AS (set LLVM_AS=)"; exit 1; }
for s in mm_tri_vs mm_tri_fs mm_tint_vs mm_tint_fs mm_fc_fs mm_mrt_fs mm_fetch_fs mm_tg_cs mm_sample_cs mm_texw_cs mm_ballot_cs mm_scratch_cs mm_sample1d_cs mm_vid_vs mm_np_fs mm_sm_fs mm_fcfold_fs mm_devbuf_vs mm_devbuf_fs mm_devbuf_unused_fs mm_fcscratch_fs mm_ahole_vs; do
	"$LLVM_AS" "$MM/shaders/$s.ll" -o "$O/gen/$s.bc"
done
python3 "$MM/shaders/embed.py" "$O/gen/mm_tri_air.h" mm_tri_vs_bc="$O/gen/mm_tri_vs.bc" mm_tri_fs_bc="$O/gen/mm_tri_fs.bc" \
	mm_tint_vs_bc="$O/gen/mm_tint_vs.bc" mm_tint_fs_bc="$O/gen/mm_tint_fs.bc" \
	mm_fc_fs_bc="$O/gen/mm_fc_fs.bc" mm_mrt_fs_bc="$O/gen/mm_mrt_fs.bc" mm_fetch_fs_bc="$O/gen/mm_fetch_fs.bc" \
	mm_tg_cs_bc="$O/gen/mm_tg_cs.bc" mm_sample_cs_bc="$O/gen/mm_sample_cs.bc" mm_texw_cs_bc="$O/gen/mm_texw_cs.bc" \
	mm_ballot_cs_bc="$O/gen/mm_ballot_cs.bc" \
	mm_scratch_cs_bc="$O/gen/mm_scratch_cs.bc" mm_sample1d_cs_bc="$O/gen/mm_sample1d_cs.bc" \
	mm_vid_vs_bc="$O/gen/mm_vid_vs.bc" mm_np_fs_bc="$O/gen/mm_np_fs.bc" mm_sm_fs_bc="$O/gen/mm_sm_fs.bc" mm_fcfold_fs_bc="$O/gen/mm_fcfold_fs.bc" mm_devbuf_vs_bc="$O/gen/mm_devbuf_vs.bc" mm_devbuf_fs_bc="$O/gen/mm_devbuf_fs.bc" mm_devbuf_unused_fs_bc="$O/gen/mm_devbuf_unused_fs.bc" mm_fcscratch_fs_bc="$O/gen/mm_fcscratch_fs.bc" \
	mm_ahole_vs_bc="$O/gen/mm_ahole_vs.bc"
# compile SRC OBJ FLAGS...: to OBJ, or with SYNTAX_ONLY=1 a syntax check only
compile() {
	src=$1; obj=$2; shift 2
	# shellcheck disable=SC2086
	if [ -n "${SYNTAX_ONLY:-}" ]; then $CC "$@" -fsyntax-only "$src"; else $CC "$@" -c "$src" -o "$obj"; fi
	objs="$objs $obj"
}

TARGETS=${TARGETS:-mmtest}
objs=""
for f in "$MM/src/encoder.c" "$MM/src/frame.c" "$MM/src/shaders.c" "$MM/src/air.c" "$MM/src/objects.c" "$MM/src/fake_gpu.c" "$MM/src/drm_gpu.c" \
	"$MM/tables/src/mmt_raster.c" "$MM/tables/src/mmt_blend.c" "$MM/tables/src/mmt_format.c" \
	"$MM/tables/src/mmt_sampler.c" "$MM/tables/src/mmt_depth.c" "$MM/tables/src/mmt_pass.c"; do
	# shellcheck disable=SC2086
	compile "$f" "$O/$(basename "$f" .c).o" $FLAGS $MESA_CFLAGS
done
# The AIR front end (tools/mesa/air: its meson.build's libair list; the bundle's Mesa build does not have it), with
# Mesa's own warning set rather than -Werror.
for f in air_bitcode air_fc air_layout air_metallib air_module air_print air_stitch air_lower_nir air_to_nir air_intrinsics; do
	# shellcheck disable=SC2086
	compile "$AIR/$f.c" "$O/$f.o" -std=c11 -O2 -g -Wall -Wno-override-init -Wno-unused-function -Wno-unknown-warning-option -I$AIR $MESA_CFLAGS
done
# shellcheck disable=SC2086
compile "$O/gen/stubs.c" "$O/stubs.o" -std=c11 -O2 -g -Wall -Werror -I$MM/include -Itools/ios27/metal2/bridge -I$O/gen
for f in starbite_drm starbite_diag; do
	# shellcheck disable=SC2086
	compile "$DRM/$f.c" "$O/$f.o" -O2 -g -Wall -I$DRM $MESA_CFLAGS
done
drv_objs=$objs
# shellcheck disable=SC2086
compile "$MM/mmtest/mmtest.c" "$O/mmtest.o" $FLAGS $MESA_CFLAGS
if [ -n "${SYNTAX_ONLY:-}" ]; then
	echo "mk-mmtest: every file compiles for iOS arm64 (syntax only)"
	rm -rf "$O"
	exit 0
fi

# The Panfrost libraries mali-metal uses, from the bundle's Mesa build (the list of mesa-host.sh, where they exist).
libs=""
for l in src/panfrost/lib/libpan-arch-v$MMARCH.a src/panfrost/lib/libpan-format-v$MMARCH.a src/panfrost/lib/libpanfrost_lib.a \
	src/panfrost/compiler/bifrost/libpanfrost_bifrost.a src/panfrost/compiler/midgard/libpanfrost_midgard.a \
	src/panfrost/compiler/libpanfrost_compiler.a src/panfrost/compiler/bifrost/libpanfrost_bifrost_disasm.a \
	src/panfrost/compiler/bifrost/valhall/libpanfrost_valhall_disasm.a src/panfrost/compiler/midgard/libpanfrost_midgard_disasm.a \
	src/panfrost/genxml/libpanfrost_decode.a src/panfrost/genxml/libpandecode-arch-v$MMARCH.a src/panfrost/model/libpanfrost_model_lib.a \
	src/panfrost/shared/libpanfrost_shared.a src/compiler/nir/libnir.a src/compiler/libcompiler.a src/util/libmesa_util.a \
	src/util/blake3/libblake3.a src/c11/impl/libmesa_util_c11.a; do
	if [ -f "$MB/$l" ]; then libs="$libs $MB/$l"; else echo "mk-mmtest: (no $l in the bundle's Mesa build; linking without it)"; fi
done
case " $TARGETS " in *" mmtest "*)
	# shellcheck disable=SC2086
	$CC -o $W/sym/mmtest $objs $libs -framework IOKit -framework CoreFoundation -lc++ -lz -Wl,-dead_strip
	cp $W/sym/mmtest $W/stage/mmtest
	xcrun strip -x $W/stage/mmtest && codesign -f -s - $W/stage/mmtest
	ls -la $W/stage/mmtest ;;
esac
case " $TARGETS " in *" dylib "*)
	# Every symbol the frontend dlsyms (gen-native-dispatch.py); native-dispatch-test.sh checks this line against it.
	printf '_mmd_abi\n_mmd_abi_count\n_mm_set_refusal_hook\n_mm_set_log_hook\n_mm_b2l_import_surface\n_mm_b2l_command_buffer_sent\n_mm_texture_set_swizzle\n_mm_library_new_stitched\n_mm_render_draw_indirect\n_mm_compute_dispatch_indirect\n' > "$O/exports"
	# shellcheck disable=SC2086
	$CC -dynamiclib -install_name @loader_path/libmali_metal.dylib -o $W/sym/libmali_metal.dylib $drv_objs $libs \
		-exported_symbols_list "$O/exports" -framework IOKit -framework CoreFoundation -lc++ -lz -Wl,-dead_strip
	cp $W/sym/libmali_metal.dylib $W/stage/libmali_metal.dylib
	xcrun strip -x $W/stage/libmali_metal.dylib
	# arm64e (CPU_SUBTYPE_ARM64E | the ABI version bit): iOS's dyld refuses plain arm64 in its arm64e processes.
	printf '\002\000\000\200' | dd of=$W/stage/libmali_metal.dylib bs=1 seek=8 conv=notrunc 2> /dev/null
	[ "$(xxd -s 8 -l 4 -p $W/stage/libmali_metal.dylib)" = 02000080 ] || { echo "mk-mmtest: not arm64e"; exit 1; }
	codesign -f -s - $W/stage/libmali_metal.dylib
	ls -la $W/stage/libmali_metal.dylib ;;
esac
rm -rf "$O"
