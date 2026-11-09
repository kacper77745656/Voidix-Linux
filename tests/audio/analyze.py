#!/usr/bin/env python3
# Reads the raw sound vaudio wrote (16-bit stereo, 48000/s) and prints its runs: (value, frames) for left and right alike.
# usage: analyze.py FILE   -> one line per run of equal samples, as "VALUE FRAMES"
import struct, sys
d = open(sys.argv[1], 'rb').read()
n = len(d) // 4
vals = struct.unpack('<%dh' % (n * 2), d[:n * 4])
runs = []
for i in range(n):
    l, r = vals[2 * i], vals[2 * i + 1]
    v = l if l == r else ('L%d/R%d' % (l, r))
    if runs and runs[-1][0] == v:
        runs[-1][1] += 1
    else:
        runs.append([v, 1])
for v, c in runs:
    print(v, c)
