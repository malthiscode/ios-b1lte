#!/bin/bash
# M4 option (a), reproducible prep: build dsc-system-signoff = dsc-system-lowered + Security signature bypass.
# No sudo. Produces ~/Developer/s10-port/macos-root-26B123/dsc-system-signoff (APFS clone of dsc-system-lowered,
# then patch-macos27-codesign-off.py applied). Security's symbol addresses come from the pristine cache in
# SystemOS.dmg (the lowered cache fails the extractor's signature check, and only the code bytes differ, not the
# layout, so the addresses are identical). Touches no phone.
#
#   bash ~/Developer/s10-port/b1l-tools/macos/prep-codesign-off.sh
set -euo pipefail
home="$HOME"
D="$home/Developer/s10-port/macos-root-26B123"
tools="$home/Developer/s10-port/b1l-tools/macos"
work=$(mktemp -d)
trap 'hdiutil detach "$work/mnt" >/dev/null 2>&1 || true; rm -rf "$work"' EXIT

[[ -f "$D/dsc-system-lowered/dyld_shared_cache_arm64e" ]] || { echo "missing dsc-system-lowered" >&2; exit 1; }
[[ -f "$D/ipsw/SystemOS.dmg" ]] || { echo "missing ipsw/SystemOS.dmg" >&2; exit 1; }

# tiny wrapper over the OS dyld-cache extractor bundle
cat > "$work/extract.c" <<'EOF'
#include <stdio.h>
#include <dlfcn.h>
int main(int c, char **v) {
  void *h = dlopen("/usr/lib/dsc_extractor.bundle", RTLD_NOW);
  if (!h) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
  int (*fn)(const char *, const char *, void (^)(unsigned, unsigned)) =
    dlsym(h, "dyld_shared_cache_extract_dylibs_progress");
  if (!fn) { fprintf(stderr, "dlsym failed\n"); return 2; }
  return fn(v[1], v[2], ^(unsigned a, unsigned b){});
}
EOF
clang -o "$work/extract" "$work/extract.c"

mkdir -p "$work/mnt" "$work/ext"
hdiutil attach -readonly -nobrowse -mountpoint "$work/mnt" "$D/ipsw/SystemOS.dmg" >/dev/null
"$work/extract" "$work/mnt/System/Library/dyld/dyld_shared_cache_arm64e" "$work/ext"
sec="$work/ext/System/Library/Frameworks/Security.framework/Versions/A/Security"
[[ -f "$sec" ]] || { echo "Security not extracted" >&2; exit 1; }
hdiutil detach "$work/mnt" >/dev/null

rm -rf "$D/dsc-system-signoff"
cp -c -R "$D/dsc-system-lowered" "$D/dsc-system-signoff"
python3 -I "$tools/patch-macos27-codesign-off.py" "$D/dsc-system-signoff" "$sec" --orig "$D/dsc-system-lowered"
echo "done: $D/dsc-system-signoff"
