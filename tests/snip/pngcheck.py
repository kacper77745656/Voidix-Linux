#!/usr/bin/env python3 -I
"""Checks for the Snipping tests. Usage:
     pngcheck.py info FILE.png                       prints "WxH colortype"
     pngcheck.py same A.png B.png                    exit 0 if the two files are byte-identical
     pngcheck.py crop FILE.png GRAB.ppm X Y W H      exit 0 if the picture is exactly that rectangle of the grabbed screen
     pngcheck.py whole FILE.png GRAB.ppm             exit 0 if the picture is the whole grabbed screen
   (PNG: 8 bit, colour type 2 or 6, not interlaced - what vsnip writes.)"""
import sys, zlib, struct

def read_png(path):
    d = open(path, 'rb').read()
    assert d[:8] == b'\x89PNG\r\n\x1a\n', 'no PNG signature'
    pos = 8; idat = b''; ihdr = None
    while pos < len(d):
        n, = struct.unpack('>I', d[pos:pos+4]); t = d[pos+4:pos+8]; body = d[pos+8:pos+8+n]
        if t == b'IHDR': ihdr = struct.unpack('>IIBBBBB', body)
        elif t == b'IDAT': idat += body
        pos += 12 + n
    w, h, depth, ct, _, _, il = ihdr
    assert depth == 8 and ct in (2, 6) and il == 0, 'unsupported PNG %r' % (ihdr,)
    bpp = 3 if ct == 2 else 4
    raw = zlib.decompress(idat)
    stride = w * bpp
    rows = []; prev = bytearray(stride); p = 0
    for y in range(h):
        f = raw[p]; line = bytearray(raw[p+1:p+1+stride]); p += 1 + stride
        if f == 1:
            for i in range(bpp, stride): line[i] = (line[i] + line[i-bpp]) & 255
        elif f == 2:
            for i in range(stride): line[i] = (line[i] + prev[i]) & 255
        elif f == 3:
            for i in range(stride): line[i] = (line[i] + (((line[i-bpp] if i >= bpp else 0) + prev[i]) >> 1)) & 255
        elif f == 4:
            for i in range(stride):
                a = line[i-bpp] if i >= bpp else 0; b = prev[i]; c = prev[i-bpp] if i >= bpp else 0
                pa = abs(b - c); pb = abs(a - c); pc = abs(a + b - 2*c)
                pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 255
        rows.append(bytes(line)); prev = line
    return w, h, ct, bpp, rows

def read_ppm(path):
    d = open(path, 'rb').read()
    parts = []; pos = 0
    while len(parts) < 4:
        while d[pos:pos+1].isspace(): pos += 1
        s = pos
        while not d[pos:pos+1].isspace(): pos += 1
        parts.append(d[s:pos])
    pos += 1
    assert parts[0] == b'P6'
    w, h = int(parts[1]), int(parts[2])
    return w, h, d[pos:pos + w*h*3]

def main(a):
    if a[0] == 'info':
        w, h, ct, _, _ = read_png(a[1]); print(w, h, ct); return 0
    if a[0] == 'same':
        return 0 if open(a[1], 'rb').read() == open(a[2], 'rb').read() else 1
    w, h, ct, bpp, rows = read_png(a[1])
    gw, gh, gp = read_ppm(a[2])
    if a[0] == 'whole': x = y = 0; cw, ch = gw, gh
    else: x, y, cw, ch = map(int, a[3:7])
    if (w, h) != (cw, ch): print('size %dx%d, wanted %dx%d' % (w, h, cw, ch)); return 1
    bad = 0
    for j in range(h):
        want = gp[((y+j)*gw + x)*3 : ((y+j)*gw + x + cw)*3]
        got = rows[j] if bpp == 3 else b''.join(rows[j][i:i+3] for i in range(0, w*4, 4))
        if got != want:
            bad += 1
            if bad == 1: print('first difference in row', j)
    if bad: print('%d rows differ' % bad); return 1
    return 0

sys.exit(main(sys.argv[1:]))
