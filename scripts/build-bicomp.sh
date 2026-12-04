#!/bin/bash
# B1L-0224: rebuild b2l-bicomp (userspace/mesa/b2l-bicomp.c) against $B/build-host-pan (debug Mesa, assertions on)
# with whatever src/compiler/air currently holds. Usage: bash scripts/build-bicomp.sh
set -euo pipefail
B=${MESA_BUILD:-$(cd "$(dirname "$0")/.." && pwd)/out/mesa}
R=$(cd "$(dirname "$0")/.." && pwd)
export SDKROOT=$(xcrun --sdk macosx --show-sdk-path) PATH=$B/venv/bin:$HOME/Developer/tools/mamba/envs/s10/bin:$PATH
export CC=$(xcrun --sdk macosx -f clang) CXX=$(xcrun --sdk macosx -f clang++)
# the debug Mesa build with panfrost's tools (options as in the original hand-made build-host-pan, 2026-11-22)
if [ ! -f "$B/build-host-pan/build.ninja" ]; then
	(cd "$B" && meson setup build-host-pan mesa-25.0.7 --buildtype=debug -Db_ndebug=false \
		-Dplatforms= -Dgallium-drivers= -Dvulkan-drivers= -Dglx=disabled -Degl=disabled -Dgbm=disabled \
		-Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dosmesa=false -Dllvm=disabled -Dshared-glapi=disabled \
		-Dzstd=disabled -Dxmlconfig=disabled -Dexpat=disabled -Dshader-cache=disabled -Dvalgrind=disabled \
		-Dlibunwind=disabled -Dglvnd=disabled -Dvideo-codecs= -Dtools=panfrost -Dgallium-vdpau=disabled \
		-Dgallium-va=disabled -Dgallium-xa=disabled -Dlmsensors=disabled -Dbuild-tests=false > meson-host-pan.log)
fi
cd "$B/build-host-pan"
L="src/compiler/air/libair.a src/panfrost/compiler/libpanfrost_bifrost.a src/panfrost/compiler/libpanfrost_bifrost_disasm.a src/panfrost/compiler/valhall/libpanfrost_valhall_disasm.a src/panfrost/util/libpanfrost_util.a src/panfrost/shared/libpanfrost_shared.a src/compiler/nir/libnir.a src/compiler/libcompiler.a src/util/libmesa_util.a src/util/libmesa_util_sse41.a src/util/libxmlconfig.a src/c11/impl/libmesa_util_c11.a src/util/blake3/libblake3.a"
ninja all $L >/dev/null   # some of them (libair...) have no consumer in this build, so name them all
CMD=$(python3 - <<'PY'
import json, shlex
e = [e for e in json.load(open('compile_commands.json')) if e['file'].endswith('bifrost_compile.c')][0]['command']
out, skip = [], False
for x in shlex.split(e):
    if skip: skip = False; continue
    if x in ('-o', '-c', '-MF', '-MQ'): skip = True; continue
    if x == '-MD' or x.endswith('bifrost_compile.c'): continue
    out.append(x)
print(shlex.join(out))
PY
)
eval "$CMD -Wno-missing-prototypes -I../mesa-25.0.7/src/panfrost -Isrc/panfrost -I../mesa-25.0.7/src/compiler/air -Isrc/compiler/air -c '$R/userspace/mesa/b2l-bicomp.c' -o b2l-bicomp.o"
out=$(clang -g b2l-bicomp.o $L $L -lz -lc++ -o b2l-bicomp 2>&1) || { echo "$out" >&2; echo 'build-bicomp.sh: link failed' >&2; exit 1; }
echo "$out" | grep -v warning || true
echo "$B/build-host-pan/b2l-bicomp"
