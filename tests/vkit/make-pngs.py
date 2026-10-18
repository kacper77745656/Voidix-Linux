#!/usr/bin/env python3
"""Makes the PNG files vktest reads: good ones with every colour type and every row filter, and bad ones the reader must refuse.
Writes DIR/*.png and DIR/expected.txt (name w h hash, or name REFUSED). Usage: make-pngs.py DIR"""
import os, struct, sys, zlib, random

out = sys.argv[1]
os.makedirs(out, exist_ok=True)
for f in os.listdir(out):
    os.remove(os.path.join(out, f))
random.seed(7)


def chunk(t, data):
    c = struct.pack('>I', len(data)) + t + data
    return c + struct.pack('>I', zlib.crc32(t + data) & 0xffffffff)


def png(w, h, ctype, rows, depth=8, interlace=0, extra=b'', hdr_override=None, crc_bad=False, drop_iend=False, cut=None):
    hdr = struct.pack('>IIBBBBB', w, h, depth, ctype, 0, 0, interlace)
    raw = b''.join(rows)
    b = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', hdr_override or hdr) + extra + chunk(b'IDAT', zlib.compress(raw))
    if crc_bad:
        b = b[:-1] + bytes([b[-1] ^ 1])
    if not drop_iend:
        b += chunk(b'IEND', b'')
    if cut:
        b = b[:cut]
    return b


def filtered_rows(w, h, bpp, pixels, filters):
    rows = []
    prev = bytes(w * bpp)
    for y in range(h):
        cur = pixels[y * w * bpp:(y + 1) * w * bpp]
        f = filters[y % len(filters)]
        r = bytearray()
        for i in range(len(cur)):
            a = cur[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 0: p = 0
            elif f == 1: p = a
            elif f == 2: p = b
            elif f == 3: p = (a + b) // 2
            else:
                pp = a + b - c
                pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
                p = a if pa <= pb and pa <= pc else b if pb <= pc else c
            r.append((cur[i] - p) & 255)
        rows.append(bytes([f]) + bytes(r))
        prev = cur
    return rows


def expected(w, h, ctype, pixels):
    bpp = {0: 1, 2: 3, 4: 2, 6: 4}[ctype]
    hsh = 1469598103934665603
    for i in range(w * h):
        s = pixels[i * bpp:(i + 1) * bpp]
        a = 255
        if ctype == 0: r = g = b = s[0]
        elif ctype == 4: r = g = b = s[0]; a = s[1]
        else:
            r, g, b = s[0], s[1], s[2]
            if ctype == 6: a = s[3]
        v = (a << 24) | (((r * a + 127) // 255) << 16) | (((g * a + 127) // 255) << 8) | ((b * a + 127) // 255)
        hsh ^= v
        hsh = (hsh * 1099511628211) & 0xffffffffffffffff
    return hsh


exp = []
names = {0: 'grey', 2: 'rgb', 4: 'greya', 6: 'rgba'}
k = 0
for ctype in (6, 2, 0, 4):
    bpp = {0: 1, 2: 3, 4: 2, 6: 4}[ctype]
    for (w, h) in ((7, 5), (33, 21)):
        for filt in ([0], [1], [2], [3], [4], [0, 1, 2, 3, 4], [4, 3, 2, 1, 0]):
            pix = bytes(random.randrange(256) for _ in range(w * h * bpp))
            name = 'ok-%s-%dx%d-f%s.png' % (names[ctype], w, h, ''.join(map(str, filt)))
            data = png(w, h, ctype, filtered_rows(w, h, bpp, pix, filt))
            open(os.path.join(out, name), 'wb').write(data)
            exp.append('%s %d %d %016x' % (name, w, h, expected(w, h, ctype, pix)))
# extra chunks that must be skipped
pix = bytes(random.randrange(256) for _ in range(6 * 6 * 4))
data = png(6, 6, 6, filtered_rows(6, 6, 4, pix, [1]), extra=chunk(b'gAMA', struct.pack('>I', 45455)) + chunk(b'tEXt', b'Comment\0hi'))
open(os.path.join(out, 'ok-ancillary-chunks.png'), 'wb').write(data)
exp.append('ok-ancillary-chunks.png 6 6 %016x' % expected(6, 6, 6, pix))

# refused
bad = {
    'bad-palette.png': png(4, 4, 3, [b'\0' * 5] * 4, extra=chunk(b'PLTE', b'\0' * 6)),
    'bad-16bit.png': png(4, 4, 6, [b'\0' * 33] * 4, depth=16),
    'bad-interlaced.png': png(4, 4, 6, [b'\0' * 17] * 4, interlace=1),
    'bad-crc.png': png(4, 4, 6, [b'\0' * 17] * 4, crc_bad=True),
    'bad-truncated.png': png(8, 8, 6, [b'\0' * 33] * 8, cut=60),
    'bad-no-iend.png': png(4, 4, 6, [b'\0' * 17] * 4, drop_iend=True),
    'bad-too-big.png': png(3000, 3000, 6, [b'\0' * 17] * 4),
    'bad-short-data.png': png(8, 8, 6, [b'\0' * 33] * 4),
    'bad-critical-chunk.png': png(4, 4, 6, [b'\0' * 17] * 4, extra=chunk(b'XYZW', b'x')),
    'bad-bad-filter.png': png(4, 4, 6, [bytes([9]) + b'\0' * 16] * 4),
    'bad-not-a-png.png': b'GIF89a not a png at all',
    'bad-empty.png': b'',
    'bad-zero-size.png': png(0, 4, 6, [], hdr_override=struct.pack('>IIBBBBB', 0, 4, 8, 6, 0, 0, 0)),
}
for name, data in bad.items():
    open(os.path.join(out, name), 'wb').write(data)
    exp.append('%s REFUSED' % name)
open(os.path.join(out, 'expected.txt'), 'w').write('\n'.join(sorted(exp)) + '\n')
