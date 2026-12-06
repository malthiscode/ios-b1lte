#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Say whether two kernel Mach-O files are the same apart from what every build changes: the LC_UUID bytes and the
build date in the "Darwin Kernel Version" string. Used to prove that a cleanup changed no generated code.

  python3 tools/kernel-same.py OLD NEW      exit 0: same; 1: they differ (the first differing offsets are printed)
  python3 tools/kernel-same.py --self-test
"""
import re, struct, sys

LC_UUID = 0x1b
DATE = re.compile(rb'(Darwin Kernel Version [0-9.]+: )[A-Z][a-z]{2} [A-Z][a-z]{2} [ 0-9]\d \d\d:\d\d:\d\d [A-Z]{2,5} \d{4}')


def normalised(data):
    b = bytearray(data)
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from('<IiiIIII I', b, 0)
    if magic != 0xfeedfacf:
        raise SystemExit('not a 64-bit Mach-O file')
    off = 32
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<II', b, off)
        if cmd == LC_UUID:
            b[off + 8:off + 24] = bytes(16)
        off += size
    return DATE.sub(lambda m: m.group(1) + b'#' * (len(m.group(0)) - len(m.group(1))), bytes(b))


def self_test():
    hdr = struct.pack('<IiiIIII I', 0xfeedfacf, 0, 0, 0, 1, 24, 0, 0)
    a = hdr + struct.pack('<II', LC_UUID, 24) + b'A' * 16 + b'Darwin Kernel Version 25.5.0: Fri Dec  4 21:08:21 CET 2026;x'
    b = hdr + struct.pack('<II', LC_UUID, 24) + b'B' * 16 + b'Darwin Kernel Version 25.5.0: Sat Dec  5 09:00:00 CET 2026;x'
    assert normalised(a) == normalised(b)
    assert normalised(a) != normalised(a[:-1] + b'y')
    print('self-test OK')


def main():
    if sys.argv[1:] == ['--self-test']:
        return self_test()
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    old, new = (normalised(open(p, 'rb').read()) for p in sys.argv[1:])
    if old == new:
        print('same (apart from LC_UUID and the build date)')
        return 0
    diff = [i for i in range(min(len(old), len(new))) if old[i] != new[i]][:8]
    print(f'differ: sizes {len(old)} / {len(new)}, first differing offsets {[hex(i) for i in diff]}')
    return 1


if __name__ == '__main__':
    sys.exit(main())
