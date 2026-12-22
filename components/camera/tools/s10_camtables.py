#!/usr/bin/env python3
"""Make fw/camera-s5k2l4.s10: the register tables of the Galaxy S10's rear wide sensor, for the kernel's
drivers/board/s10_camera.c (its format: s10_camera_calc.h, cam_tables()).

The tables are Samsung's (GPL-2.0, the phone's camera driver, fimc-is2) and hold the sensor's RAM patch ("TnP", written
through 0x6F12): firmware, so the repository has neither them nor what this makes. They are taken from LineageOS's
android_kernel_samsung_exynos9820 at a pinned commit, the file checked by its SHA-256: setfile A (the device tree's
"default", USE_FLIP_WIDE_SENSOR not being defined for beyond1lte), Reset_TnP, Global and mode 5, 2016x1512 at 30
(fimc-is-device-module-2l4.c: 4 lanes, 1352 Mb/s).

usage: s10_camtables.py OUT [HEADER]    HEADER: fimc-is-cis-2l4-setA.h, already downloaded
"""
import hashlib, pathlib, re, struct, sys, urllib.request

URL = ('https://raw.githubusercontent.com/LineageOS/android_kernel_samsung_exynos9820/'
       '5d7843bef4015ba4bc1d4d65e368cb9b31c62f2d/drivers/media/platform/exynos/fimc-is2/sensor/module_framework/cis/'
       'fimc-is-cis-2l4-setA.h')
SHA256 = '858bcedcff68dcd4671a09234a959a36a82ded6b5903ca6f07fa448c95362c7b'
TABLES = ('Reset_TnP', 'Global', '2016x1512_30fps')
MODES = {'I2C_MODE_BURST_ADDR': 0xF0000001, 'I2C_MODE_BURST_DATA': 0xF0000002, 'I2C_MODE_DELAY': 0xF0000003}


def table(text, name):
    found = re.search(r'const\s+u32\s+sensor_2l4_setfile_A_' + name + r'\s*\[\s*\]\s*=\s*\{(.*?)\};', text, re.S)
    if not found:
        sys.exit(f'{name}: not found')
    body = re.sub(r'/\*.*?\*/|//[^\n]*', ' ', found.group(1), flags=re.S)
    words = [MODES[t] if t in MODES else int(t, 0) for t in (t.strip() for t in body.split(',')) if t]
    if not words or len(words) % 3:
        sys.exit(f'{name}: {len(words)} words, not triplets')
    return words


if len(sys.argv) not in (2, 3):
    sys.exit(__doc__)
data = pathlib.Path(sys.argv[2]).read_bytes() if len(sys.argv) == 3 else urllib.request.urlopen(URL, timeout=60).read()
if hashlib.sha256(data).hexdigest() != SHA256:
    sys.exit('fimc-is-cis-2l4-setA.h: not the file this was written for (SHA-256)')
tables = [table(data.decode(), name) for name in TABLES]
words = [len(t) // 3 for t in tables] + sum(tables, [])
pathlib.Path(sys.argv[1]).write_bytes(b'S10CAM01' + struct.pack(f'<{len(words)}I', *words))
print(f'{sys.argv[1]}: {", ".join(f"{n} {len(t) // 3}" for n, t in zip(TABLES, tables))} entries')
