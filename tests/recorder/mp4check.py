#!/usr/bin/env python3
"""Checks a Screen Recorder MP4 file (rec_mp4.c) box by box, without third-party code.

usage: mp4check.py FILE.mp4 [ANNEXB.h264 [OUT.flac]]

- the boxes nest and fill the file exactly; ftyp, mdat (64-bit size), moov
- the video track: avc1 + avcC (High profile, its SPS and PPS), BT.709 colr, sample sizes and offsets inside mdat, every
  sample made of length-prefixed NAL units that fill it, the sync samples are the IDR pictures, the times add up
- with ANNEXB: the samples are the encoder's pictures (the same NAL units, the parameter sets moved into avcC)
- the sound track (if any): fLaC + dfLa STREAMINFO, every sample a FLAC frame (sync code), lengths add up to the
  STREAMINFO total; with OUT.flac it is written out as a plain FLAC file (for a decoder to check)
Prints one summary line and exits 1 on the first problem."""
import struct
import sys


def fail(msg):
    print("FAIL:", msg)
    sys.exit(1)


def boxes(data, start, end):
    at = start
    while at < end:
        if at + 8 > end:
            fail(f"box header cut at {at}")
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        head = 8
        if size == 1:
            size = struct.unpack(">Q", data[at + 8:at + 16])[0]
            head = 16
        elif size == 0:
            size = end - at
        if size < head or at + size > end:
            fail(f"box {kind!r} at {at} has size {size} past its parent")
        yield kind.decode("latin-1"), at + head, at + size
        at += size
    if at != end:
        fail("boxes do not fill their parent")


def child(data, start, end, kind, skip=0):
    for k, a, z in boxes(data, start + skip, end):
        if k == kind:
            return a, z
    fail(f"no {kind} box")


def path(data, start, end, *kinds):
    for k in kinds:
        start, end = child(data, start, end, k)
    return start, end


def full(data, a):
    return data[a], int.from_bytes(data[a + 1:a + 4], "big"), a + 4


def u32(d, a):
    return struct.unpack(">I", d[a:a + 4])[0]


def u64(d, a):
    return struct.unpack(">Q", d[a:a + 8])[0]


def tables(d, stbl):
    a, z = stbl
    sa, _ = child(d, a, z, "stsz")
    _, _, p = full(d, sa)
    if u32(d, p) != 0:
        fail("stsz with one size for all")
    n = u32(d, p + 4)
    sizes = [u32(d, p + 8 + 4 * i) for i in range(n)]
    ca, _ = child(d, a, z, "co64")
    _, _, p = full(d, ca)
    if u32(d, p) != n:
        fail("co64 and stsz disagree")
    offs = [u64(d, p + 4 + 8 * i) for i in range(n)]
    ta, _ = child(d, a, z, "stsc")
    _, _, p = full(d, ta)
    if u32(d, p) != 1 or struct.unpack(">III", d[p + 4:p + 16]) != (1, 1, 1):
        fail("stsc is not one sample per chunk")
    ta, _ = child(d, a, z, "stts")
    _, _, p = full(d, ta)
    lens = []
    for i in range(u32(d, p)):
        c, l = struct.unpack(">II", d[p + 4 + 8 * i:p + 12 + 8 * i])
        lens += [l] * c
    if len(lens) != n:
        fail(f"stts has {len(lens)} samples, stsz {n}")
    return sizes, offs, lens


def mdhd(d, mdia):
    a, _ = child(d, mdia[0], mdia[1], "mdhd")
    v, _, p = full(d, a)
    if v != 1:
        fail("mdhd version")
    return u32(d, p + 16), u64(d, p + 20)


def nals_annexb(s):
    out, i = [], 0
    while True:
        j = s.find(b"\x00\x00\x01", i)
        if j < 0:
            break
        k = s.find(b"\x00\x00\x01", j + 3)
        e = len(s) if k < 0 else k
        while e > j + 3 and s[e - 1] == 0:
            e -= 1
        out.append(s[j + 3:e])
        if k < 0:
            break
        i = k
    return out


def main():
    if len(sys.argv) < 2:
        fail("usage: mp4check.py FILE.mp4 [ANNEXB.h264 [OUT.flac]]")
    d = open(sys.argv[1], "rb").read()
    top = list(boxes(d, 0, len(d)))
    if [k for k, _, _ in top] != ["ftyp", "mdat", "moov"]:
        fail(f"top boxes {[k for k, _, _ in top]}")
    if d[top[0][1]:top[0][1] + 4] != b"isom":
        fail("brand")
    if u32(d, top[1][1] - 16) != 1:
        fail("mdat is not 64-bit")
    mdat = (top[1][1], top[1][2])
    moov = (top[2][1], top[2][2])
    a, _ = child(d, *moov, "mvhd")
    v, _, p = full(d, a)
    movie_scale, movie_len = u32(d, p + 16), u64(d, p + 20)
    traks = [(x, y) for k, x, y in boxes(d, *moov) if k == "trak"]
    info = {}
    for t in traks:
        mdia = child(d, *t, "mdia")
        ha, _ = child(d, *mdia, "hdlr")
        handler = d[ha + 8:ha + 12].decode()
        scale, length = mdhd(d, mdia)
        stbl = path(d, *mdia, "minf", "stbl")
        sa, sz = child(d, *stbl, "stsd")
        _, _, p = full(d, sa)
        if u32(d, p) != 1:
            fail("stsd entries")
        entry = list(boxes(d, p + 4, sz))[0]
        sizes, offs, lens = tables(d, stbl)
        for o, s in zip(offs, sizes):
            if o < mdat[0] or o + s > mdat[1]:
                fail("a sample outside mdat")
        if sum(lens) != length:
            fail(f"{handler}: sample times {sum(lens)} != mdhd {length}")
        info[handler] = dict(scale=scale, length=length, entry=entry, sizes=sizes, offs=offs, lens=lens, stbl=stbl)

    v = info.get("vide") or fail("no video track")
    k, ea, ez = v["entry"]
    if k != "avc1":
        fail(f"video entry {k}")
    w, h = struct.unpack(">HH", d[ea + 24:ea + 28])
    cc, cz = child(d, ea, ez, "avcC", skip=78)
    if d[cc] != 1 or d[cc + 1] != 100 or d[cc + 4] != 0xff or d[cc + 5] != 0xe1:
        fail("avcC header")
    n = struct.unpack(">H", d[cc + 6:cc + 8])[0]
    sps = d[cc + 8:cc + 8 + n]
    p = cc + 8 + n
    if d[p] != 1:
        fail("avcC PPS count")
    m = struct.unpack(">H", d[p + 1:p + 3])[0]
    pps = d[p + 3:p + 3 + m]
    p += 3 + m
    if d[p:p + 4] != bytes([0xfd, 0xf8, 0xf8, 0]) or p + 4 != cz:
        fail("avcC High profile tail")
    if sps[0] != 0x67 or pps[0] != 0x68 or d[cc + 1:cc + 4] != sps[1:4]:
        fail("avcC parameter sets")
    ca, cz2 = child(d, ea, ez, "colr", skip=78)
    if d[ca:ca + 11] != b"nclx\x00\x01\x00\x01\x00\x01\x00":
        fail("colr")
    ssa, _ = child(d, *v["stbl"], "stss")
    _, _, p = full(d, ssa)
    sync = {u32(d, p + 4 + 4 * i) - 1 for i in range(u32(d, p))}
    pictures = []
    for i, (o, s) in enumerate(zip(v["offs"], v["sizes"])):
        at, nal = o, []
        while at < o + s:
            ln = u32(d, at)
            nal.append(d[at + 4:at + 4 + ln])
            at += 4 + ln
        if at != o + s:
            fail(f"picture {i}: NAL lengths do not fill it")
        types = [x[0] & 0x1f for x in nal]
        if (5 in types) != (i in sync):
            fail(f"picture {i}: sync sample and IDR disagree")
        if any(t in (7, 8, 9) for t in types):
            fail(f"picture {i} holds parameter sets")
        pictures.append(nal)
    if 0 not in sync:
        fail("the first picture is not a sync sample")
    if len(sys.argv) > 2:
        want = [x for x in nals_annexb(open(sys.argv[2], "rb").read())]
        got = []
        for nal in pictures:
            got += nal
        params = [x for x in want if x[0] & 0x1f in (7, 8)]
        want = [x for x in want if x[0] & 0x1f not in (7, 8, 9)]
        if got != want:
            fail("the samples are not the encoder's pictures")
        if params[0] != sps or params[1] != pps:
            fail("avcC holds other parameter sets than the stream")
    line = f"{w}x{h}, {len(pictures)} pictures, {len(sync)} sync, {v['length'] / v['scale']:.3f} s video"

    a = info.get("soun")
    if a:
        k, ea, ez = a["entry"]
        if k != "fLaC":
            fail(f"sound entry {k}")
        ch, bits = struct.unpack(">HH", d[ea + 16:ea + 20])
        rate = u32(d, ea + 24) >> 16
        da, dz = child(d, ea, ez, "dfLa", skip=28)
        if d[da:da + 8] != bytes([0, 0, 0, 0, 0x80, 0, 0, 34]) or dz != da + 42:
            fail("dfLa")
        si = d[da + 8:da + 42]
        si_rate = int.from_bytes(si[10:13], "big") >> 4
        si_ch = ((si[12] >> 1) & 7) + 1
        si_bits = (((si[12] & 1) << 4) | (si[13] >> 4)) + 1
        si_total = ((si[13] & 15) << 32) | u32(si, 14)
        if (ch, bits, rate, a["scale"]) != (2, 16, 48000, 48000) or (si_rate, si_ch, si_bits) != (48000, 2, 16):
            fail("sound format")
        if si_total != a["length"]:
            fail(f"STREAMINFO {si_total} frames, track {a['length']}")
        for o in a["offs"]:
            if d[o] != 0xff or d[o + 1] & 0xfe != 0xf8:
                fail("a sound sample without a FLAC sync code")
        if len(sys.argv) > 3:
            with open(sys.argv[3], "wb") as f:
                f.write(b"fLaC" + bytes([0x80, 0, 0, 34]) + si)
                for o, s in zip(a["offs"], a["sizes"]):
                    f.write(d[o:o + s])
        line += f"; FLAC {len(a['offs'])} frames, {a['length'] / 48000:.3f} s sound"
        if abs(a["length"] / 48000 - v["length"] / v["scale"]) > 0.03:
            fail("sound and video lengths differ")
    if abs(movie_len / movie_scale - v["length"] / v["scale"]) > 0.01:
        fail("movie length")
    print("PASS:", line)


main()
