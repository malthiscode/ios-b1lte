#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
repo="$(cd "$(dirname "$0")/.." && pwd)"
tmp="$(mktemp -d /private/tmp/b2l-native-cache.XXXXXX)"
trap 'rm -rf "$tmp"' EXIT
cc="${CC:-clang}"
flags=(-std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$repo/kernel/cache")
"$cc" "${flags[@]}" "$repo/tests/native_cache_test.c" "$repo/kernel/cache/b2l_cache_core.c" "$repo/kernel/cache/CacheSha.c" -o "$tmp/core"
"$tmp/core"
if [[ $# == 1 ]]; then
 "$cc" "${flags[@]}" "$repo/tests/native_cache_hfs_test.c" "$repo/kernel/cache/b2l_cache_core.c" "$repo/kernel/cache/CacheHfs.c" "$repo/kernel/cache/CacheSha.c" -o "$tmp/hfs"
 "$tmp/hfs" "$1"
fi

"$cc" "${flags[@]}" -I"$repo/xnu/bsd/kern" "$repo/tests/native_cache_exclusion_test.c" "$repo/kernel/cache/b2l_cache_core.c" "$repo/kernel/cache/CacheSha.c" -o "$tmp/exclusion"
"$tmp/exclusion"

"$cc" "${flags[@]}" "$repo/tests/native_cache_store_test.c" "$repo/kernel/cache/b2l_cache_core.c" "$repo/kernel/cache/CacheSha.c" -o "$tmp/store"
"$tmp/store"
"$cc" "${flags[@]}" "$repo/tests/native_cache_undo_test.c" "$repo/kernel/cache/b2l_cache_core.c" "$repo/kernel/cache/CacheSha.c" -o "$tmp/undo"
"$tmp/undo"
"$cc" "${flags[@]}" "$repo/tests/native_cache_reclaim_test.c" "$repo/kernel/cache/b2l_cache_core.c" "$repo/kernel/cache/CacheSha.c" -o "$tmp/reclaim"
"$tmp/reclaim"
# Expanded local SYSTEM image and saved v1 file are optional private fixtures.
if [[ $# == 2 ]]; then
 "$cc" "${flags[@]}" "$repo/tests/native_cache_layout_test.c" "$repo/kernel/cache/b2l_cache_core.c" "$repo/kernel/cache/CacheHfs.c" "$repo/kernel/cache/CacheSha.c" -o "$tmp/layout"
 "$tmp/layout" "$1" "$2"
fi
