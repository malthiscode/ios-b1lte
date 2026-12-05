#!/usr/bin/env bash
set -euo pipefail
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${BUILD_DIR:-$repo_root/out/tests}"
mkdir -p "$build_dir"
"$repo_root/scripts/test-macho.sh"
"${CC:-clang}" -std=c11 -Wall -Wextra -Werror -I"$repo_root/platform/s10/smp" -I"$repo_root/platform/s10/memory" -I"$repo_root/platform/s10/kernel" -fsanitize=address,undefined \
  "$repo_root/tests/device_tree_test.c" "$repo_root/boot/xnuloader/XnuLoader/DeviceTree.c" \
  -o "$build_dir/device_tree_test"
"$build_dir/device_tree_test"
"${CC:-clang}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
  "$repo_root/tests/boot_metadata_test.c" -o "$build_dir/boot_metadata_test"
"$build_dir/boot_metadata_test"
"${CC:-clang}" -std=c11 -Wall -Wextra -Werror -I"$repo_root/platform/s10/smp" -I"$repo_root/platform/s10/memory" -I"$repo_root/platform/s10/kernel" -fsanitize=address,undefined \
  "$repo_root/tests/arena_test.c" "$repo_root/boot/xnuloader/XnuLoader/Arena.c" \
  -o "$build_dir/arena_test"
"$build_dir/arena_test"
"${CC:-clang}" -std=c11 -Wall -Wextra -Werror -I"$repo_root/platform/s10/smp" -I"$repo_root/platform/s10/memory" -I"$repo_root/platform/s10/kernel" -fsanitize=address,undefined \
  "$repo_root/tests/progress_test.c" "$repo_root/boot/xnuloader/XnuLoader/Progress.c" \
  -o "$build_dir/progress_test"
"$build_dir/progress_test"
"${CC:-clang}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
  "$repo_root/tests/boot_menu_test.c" "$repo_root/boot/xnuloader/XnuLoader/BootMenu.c" -o "$build_dir/boot_menu_test"
"${CC:-clang}" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
  "$repo_root/tests/boot_menu_draw_test.c" "$repo_root/boot/xnuloader/XnuLoader/BootMenuDraw.c" -o "$build_dir/boot_menu_draw_test"
"$build_dir/boot_menu_draw_test"
"$build_dir/boot_menu_test"

"${CC:-clang}" -std=c11 -Wall -Wextra -Werror -I"$repo_root/platform/s10/smp" -I"$repo_root/platform/s10/memory" -I"$repo_root/platform/s10/kernel" -fsanitize=address,undefined \
  "$repo_root/tests/gic_target_test.c" -o "$build_dir/gic_target_test"
"$build_dir/gic_target_test"
