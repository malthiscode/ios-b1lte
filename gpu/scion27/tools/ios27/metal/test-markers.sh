#!/bin/sh
# SPDX-License-Identifier: BSD-3-Clause
# Host test (macOS) of gen-native-dispatch.py's markers: one holds for the libmali_metal.dylib that wrote it, no other.
cd "$(dirname "$0")/../../.." || exit 1
W=$(mktemp -d) || exit 1
H=tools/ios27/metal2/bridge
mkdir -p $W/bridge $W/one $W/two $W/var/mtl2-native-refused && cp $H/NativeMetalObjects.h $W/bridge/ || exit 1
python3 tools/ios27/metal/gen-native-dispatch.py $H/NativeMetalObjects.h $W || exit 1
echo '*' > $W/var/mtl2-native
cat > $W/test.c <<'C'
#include "NativeMetalDispatch.c"
static char said[4096];
void sm2_logs(const char *s) { strlcat(said, s, sizeof(said)); }
static int fails;
static void open_says(const char *loader, const char *want, const char *what)
{
   said[0] = 0;
   nmd_build[0] = 0;
   nmd_device_open(loader, NULL);
   const int ok = strstr(said, want) != NULL;
   fails += !ok;
   printf("%s: %s%s%s\n", ok ? "ok" : "FAIL", what, ok ? "" : ": ", ok ? "" : said);
}
int main(int argc, char **argv)
{
   char path[512];
   nmd_marker_path(path, sizeof(path));
   nmd_read_build(argv[1]);
   nmd_mark("compute_pipeline_new", "a refusal"); /* by the first library */
   open_says(argv[1], "refused on an earlier launch", "the same build: metal2vulkan");
   open_says(argv[2], "is not this build's (build ", "another build: tried again");
   FILE *f = fopen(path, "w");
   fputs("nmb_device_open: the launch of ... did not end cleanly\n", f);
   fclose(f);
   open_says(argv[1], "it names none", "a marker from before the builds were in it: tried again");
   nmd_arm(10);
   nmd_read_build(argv[2]);
   open_says(argv[2], "10 command buffers", "the marker of a launch not proven, same build: metal2vulkan");
   return fails != 0;
}
C
# the bridge's calls: only device_open is reached, and gives no device
sed -n 's/^   {"\(nmb_[a-z0-9_]*\)".*/void *\1(void); void *\1(void) { return 0; }/p' $W/NativeMetalDispatch.c > $W/nmb.c
for n in one two; do
	echo "int $n;" > $W/$n.c
	xcrun clang -dynamiclib -o $W/$n/libmali_metal.dylib $W/$n.c || exit 1
done
xcrun clang -std=c11 -D_DARWIN_C_SOURCE -g -Wall -Werror -fsanitize=address,undefined "-DNMD_VAR=\"$W/var\"" -I$W -o $W/test $W/test.c $W/nmb.c || exit 1
$W/test $W/one/libmali_metal.dylib $W/two/libmali_metal.dylib
