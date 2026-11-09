# Looks at what a recording test app got: prints "FRAMES FIRST CONTIGUOUS" for a raw 16-bit stereo file recorded from the
# counting pattern of mic.raw (left = frame number modulo 32000, right = minus left). CONTIGUOUS is 1 when every frame
# continues the one before it (no gap, no repeat, left and right agree).
import struct, sys
d = open(sys.argv[1], 'rb').read()
n = len(d) // 4
v = struct.unpack('<%dh' % (2 * n), d[:n * 4])
L, R = v[0::2], v[1::2]
ok = all(R[i] == -L[i] for i in range(n)) and all(L[i] == (L[i - 1] + 1) % 32000 for i in range(1, n))
print(n, L[0] if n else -1, 1 if ok and n else 0)
