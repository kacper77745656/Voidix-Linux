import av, sys
def fnv(h, b):
    for x in b:
        h ^= x; h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h
def vid():
    ctx = av.CodecContext.create('h264', 'r')
    data = open('t.h264', 'rb').read()
    out = []
    pk = ctx.parse(data) + ctx.parse(None)
    frames = []
    for p in pk: frames += ctx.decode(p)
    frames += ctx.decode(None)
    for f in frames:
        h = 1469598103934665603
        for i, pl in enumerate(f.planes):
            w = pl.width; hh = pl.height; ls = pl.line_size; mv = bytes(pl)
            for y in range(hh): h = fnv(h, mv[y*ls:y*ls+w])
        out.append('%dx%d %016x' % (f.width, f.height, h))
    return out
def aud():
    ctx = av.CodecContext.create('aac', 'r')
    data = open('t.aac', 'rb').read()
    pk = ctx.parse(data) + ctx.parse(None)
    frames = []
    for p in pk: frames += ctx.decode(p)
    frames += ctx.decode(None)
    out = []
    for f in frames:
        h = 1469598103934665603
        for pl in f.planes: h = fnv(h, bytes(pl)[:f.samples*4])
        out.append('%d %d %016x' % (len(f.layout.channels), f.samples, h))
    return out
open('h264.ref', 'w').write('\n'.join(vid()) + '\n')
open('aac.ref', 'w').write('\n'.join(aud()) + '\n')
