#!/usr/bin/env python3
"""Put one file into an empty FAT32 image that mkfs.fat just made (test images only; a real stick is mounted instead).
usage: fatput.py IMAGE FILE PATH/IN/IMAGE     (path parts in 8.3 capitals, e.g. EFI/BOOT/BOOTX64.EFI)"""
import struct, sys

img, src, path = sys.argv[1:4]
data = open(src, "rb").read()
with open(img, "r+b") as f:
    b = f.read(512)
    bps, spc, rsv, nfat = struct.unpack_from("<HBHB", b, 11)
    fatsz, root = struct.unpack_from("<I", b, 36)[0], struct.unpack_from("<I", b, 44)[0]
    clus = bps * spc
    first = (rsv + nfat * fatsz) * bps
    fat, nxt = {}, 3 if root == 2 else 2

    def alloc(n):
        global nxt
        c = list(range(nxt, nxt + n))
        nxt += n
        for a, z in zip(c, c[1:] + [0x0FFFFFFF]):
            fat[a] = z
        return c

    def put(c, blob):
        f.seek(first + (c[0] - 2) * clus)
        f.write(blob.ljust(len(c) * clus, b"\0"))

    def entry(name, attr, c, size):
        base, _, ext = name.partition(".")
        assert name == name.upper() and len(base) <= 8 and len(ext) <= 3, name
        return struct.pack("<8s3sBBBHHHHHHHI", base.ljust(8).encode(), ext.ljust(3).encode(), attr, 0, 0, 0, 0x5D99, 0x5D99, c >> 16,
                           0, 0x5D99, c & 0xFFFF, size)

    parts = path.split("/")
    dirs = [[root]] + [alloc(1) for _ in parts[:-1]]
    fc = alloc((len(data) + clus - 1) // clus)
    put(fc, data)
    for i, name in enumerate(parts):
        here, last = dirs[i], i == len(parts) - 1
        child = fc if last else dirs[i + 1]
        blob = b""
        if i:
            up = 0 if i == 1 else dirs[i - 1][0]
            for nm, c in ((b".", here[0]), (b"..", up)):
                blob += struct.pack("<11sBBBHHHHHHHI", nm.ljust(11), 0x10, 0, 0, 0, 0x5D99, 0x5D99, c >> 16, 0, 0x5D99, c & 0xFFFF, 0)
            f.seek(first + (here[0] - 2) * clus)
        else:
            f.seek(first + (root - 2) * clus)
            old = f.read(clus)
            used = next(k for k in range(0, clus, 32) if old[k] == 0)      # after the volume label
            f.seek(first + (root - 2) * clus + used)
        f.write(blob + entry(name, 0x20 if last else 0x10, child[0], len(data) if last else 0))
    for n in range(nfat):
        for c, v in fat.items():
            f.seek((rsv + n * fatsz) * bps + c * 4)
            f.write(struct.pack("<I", v))
