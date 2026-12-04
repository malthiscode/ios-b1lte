#!/usr/bin/env python3
# B1L-0237: the images B2L WRITEBACK sent to the log (scripts/extract-b2lmod.py -> l-img-<W>x<H>-f<fmt>-r<bpr>-n<k>.air)
# as PNG files, composited over a grey checkerboard so that what is transparent shows. Usage:
#   python3 scripts/b2limg-to-png.py DIR        (writes DIR/<name>.png next to each l-img-*.air)
# Formats: 10 R8Unorm (grey), 80 BGRA8Unorm, 90 RGB10A2Unorm (red in bits 0-9, alpha in 30-31; B1L-0232).
import os, re, struct, sys, zlib


def png(path, w, h, rows):
    raw = b''.join(b'\0' + bytes(r) for r in rows)
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                           chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def texel(data, off, fmt):
    if fmt == 10:
        v = data[off]
        return v, v, v, 255
    if fmt == 80:
        b, g, r, a = data[off:off + 4]
        return r, g, b, a
    if fmt == 90:
        x = struct.unpack_from('<I', data, off)[0]
        return (x & 1023) >> 2, (x >> 10 & 1023) >> 2, (x >> 20 & 1023) >> 2, (x >> 30) * 85
    raise ValueError('format %d' % fmt)


def main(d):
    bpp = {10: 1, 80: 4, 90: 4}
    for n in sorted(os.listdir(d)):
        m = re.match(r'l-img-(?:[^-]+-)?(\d+)x(\d+)-f(\d+)-r(\d+)-n(\d+)\.air$', n)
        if not m:
            continue
        w, h, fmt, bpr, _ = map(int, m.groups())
        data = open(os.path.join(d, n), 'rb').read()
        if fmt not in bpp or len(data) < bpr * (h - 1) + w * bpp[fmt]:
            print(n, 'skipped')
            continue
        s = 3
        rows, nonzero = [], 0
        for y in range(h):
            row = []
            for x in range(w):
                r, g, b, a = texel(data, y * bpr + x * bpp[fmt], fmt)
                nonzero += a != 0 and (r or g or b or fmt == 10) and 1 or 0
                bg = 200 if (x // 8 + y // 8) % 2 else 120
                px = [(c * a + bg * (255 - a)) // 255 for c in (r, g, b)] if fmt != 10 else [r, g, b]
                row += px * s
            rows += [row] * s
        out = os.path.join(d, n[:-4] + '.png')
        png(out, w * s, h * s, rows)
        print('%s: %dx%d format %d, %d%% of texels drawn' % (out, w, h, fmt, 100 * nonzero // (w * h)))


main(sys.argv[1])
