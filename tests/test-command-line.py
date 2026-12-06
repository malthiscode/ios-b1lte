#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""XnuLoader's command_line buffer is as long as XNU's BOOT_LINE_LENGTH, and each command line it writes fits
(AsciiStrCpyS writes nothing at all when the string is too long). Argument: the assembled xnu tree."""
import os, pathlib, re, sys
R = pathlib.Path(__file__).resolve().parents[1]
xnu = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else os.environ.get('XNU_PATH', R / 'xnu'))
loader = R / 'boot/xnuloader/XnuLoader'
buf = int(re.search(r'char command_line\[(\d+)\]', (loader / 'BootArgs.h').read_text()).group(1))
boot_h = xnu / 'pexpert/pexpert/arm64/boot.h'
if not boot_h.exists():
    print(f'{boot_h} missing: assemble the kernel tree first'); sys.exit(77)
xnu_len = int(re.search(r'#define BOOT_LINE_LENGTH\s+(\d+)', boot_h.read_text()).group(1))
assert buf == xnu_len, f'loader command_line[{buf}] but XNU BOOT_LINE_LENGTH {xnu_len}'
src = (loader / 'XnuLoader.c').read_text()
# Worst case of the optional board display arguments (BoardDisplay.h): two 4-digit sizes.
fb = len(' b2l_fb_lw=9999 b2l_fb_lh=9999')
lines = []
for m in re.finditer(r'AsciiStrCpyS\(Args->command_line,[^;]*;', src, re.S):
    stmt = m.group(0)
    n = sum(len(s) for s in re.findall(r'"([^"]*)"', stmt)) + (fb if 'B2L_FB_LOGICAL_ARGS' in stmt else 0)
    lines.append(n)
assert len(lines) == 2, f'expected the iOS and macOS command lines, found {len(lines)}'
for n in lines:
    assert n < buf, f'a command line is {n} characters, the buffer {buf} (with its NUL)'
print(f'command lines {lines} characters, buffer {buf} = BOOT_LINE_LENGTH')
