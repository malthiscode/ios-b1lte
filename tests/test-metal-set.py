#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The Metal set is named once (gpu/kernel/b2l_metal_set.h): its set and plug-in numbers agree, no kernel source
spells the current set out, and the iOS and macOS build scripts' defaults are the same set."""
import pathlib, re, sys
R = pathlib.Path(__file__).resolve().parents[1]
h = (R / 'gpu/kernel/b2l_metal_set.h').read_text()
s = re.search(r'#define B2L_METAL_SET\s+"b2l-metal-v(\d+)"', h).group(1)
p = re.search(r'#define B2L_METAL_PLUGIN\s+"B2LMetalv(\d+)"', h).group(1)
assert s == p, f'set v{s} but plug-in v{p}: bump both'
bad = []
for top in ('gpu/kernel', 'kernel/overlay', 'drivers', 'platform'):
    for f in (R / top).rglob('*'):
        if f.suffix in ('.c', '.cpp', '.h') and f.name != 'b2l_metal_set.h':
            for n, line in enumerate(f.read_text(errors='replace').splitlines(), 1):
                code = re.sub(r'/\*.*?(\*/|$)|//.*', '', line)
                if re.search(rf'"[^"]*(b2l-metal-v{s}|B2LMetalv{s})\b', code):
                    bad.append(f'{f.relative_to(R)}:{n}')
assert not bad, 'spells the set out (use B2L_METAL_SET / B2L_METAL_PLUGIN): ' + ', '.join(bad)
m = re.search(r'V=\$\{V:-b2l-metal-v(\d+)\}', (R / 'scripts/build-metal-macos.sh').read_text())
assert m and m.group(1) == s, 'scripts/build-metal-macos.sh builds another set'
m = re.search(r'V=\$\{V:-b2l-metal-v(\d+)\}', (R / 'scripts/build-metal-scion.sh').read_text())
assert m and m.group(1) == s, 'scripts/build-metal-scion.sh builds another set'
print(f'Metal set v{s}, named once')
