#!/bin/bash
# add-native-cache2.sh ROOT_HEADER BYTES MOUNT -- create the second native-cache store b2l-cache-2.bin (b2l_native_cache=2,
# iOS 27) in a mounted SYSTEM volume, bound to the root whose first 4096 bytes are ROOT_HEADER, grown to BYTES
# (8192 + a multiple of 24576). Meant as system-add-fast.sh's ADD_CMD:
#   ADD_CMD="bash tools/host/add-native-cache2.sh out/ipsw/ios27-userdata.hfs.img.header 469753856" \
#     bash tools/host/system-add-fast.sh native-cache2
# Never replaces an existing store: iOS 26's b2l-cache.bin is not touched.
set -euo pipefail
header=$1 bytes=$2 mnt=$3
repo=$(cd "$(dirname "$0")/../.." && pwd)
python="$HOME/Developer/tools/mamba/envs/s10/bin/python3"
(( (bytes - 8192) % 24576 == 0 && bytes > 134217728 )) || { echo "BYTES must be 8192 + n*24576, over 128 MiB" >&2; exit 1; }
[[ ! -e "$mnt/b2l-cache-2.bin" ]] || { echo "$mnt/b2l-cache-2.bin exists" >&2; exit 1; }
work=$(mktemp -d)
"$python" -I "$repo/scripts/init-native-cache.py" --root-header "$header" --output "$mnt/b2l-cache-2.bin"
"$python" -I "$repo/scripts/grow-native-cache.py" --cache "$mnt/b2l-cache-2.bin" \
  --backup "$work/cache-128m.backup" --bytes "$bytes" --receipt "$work/cache-grow.json"
cat "$work/cache-grow.json"; rm -rf "$work"
ls -l "$mnt/b2l-cache.bin" "$mnt/b2l-cache-2.bin"
