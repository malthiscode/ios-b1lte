#!/bin/bash
# wifi-test.sh [SOAK_SECONDS]: the network of a phone on USB, tried through iOS's own stack by net_test (its service in
# rc.jobs): a name resolved, a page over HTTPS, 10 MB down, 2 MB up, then a page every 2 s for so long (180). Needs a
# network already joined. B2L_USB: the console tool; TEST_HOST: a server with /__down?bytes=N and /__up (Cloudflare's).
set -euo pipefail
usb=${B2L_USB:-$(dirname "$0")/../../beyond2lte-ios-refactor/tools/host/b2l-usb.py}
host=${TEST_HOST:-speed.cloudflare.com} soak=${1:-180}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
echo "resolve $host fetch https://$host/__down?bytes=1000 fetch https://$host/__down?bytes=10000000" \
	"put https://$host/__up 2000000 soak $soak https://$host/__down?bytes=1000" > "$work/cmd"
python3 "$usb" push "$work/cmd" /private/var/root/net_test.cmd 600
python3 "$usb" log $((soak + 90)) > "$work/log" || true
grep -aE 'net_test:|so far .* dropped' "$work/log" || { echo "nothing from net_test: is its service in the image?" >&2; exit 1; }
