"""Checks the Screen Recorder's WAV against what the speakers got (run-mon.sh): wavcheck.py REC.wav SPEAKERS.raw LEAD_MIN LEAD_MAX TOTAL_MIN TOTAL_MAX"""
import struct
import sys

d = open(sys.argv[1], 'rb').read()
spk = open(sys.argv[2], 'rb').read()
lead_min, lead_max, total_min, total_max = map(float, sys.argv[3:7])
assert d[:4] == b'RIFF' and d[8:12] == b'WAVE' and d[12:16] == b'JUNK' and d[48:52] == b'fmt ' and d[72:76] == b'data', 'header'
fmt = struct.unpack_from('<HHIIHH', d, 56)
assert fmt == (1, 2, 48000, 192000, 4, 16), fmt
n = struct.unpack_from('<I', d, 76)[0]
assert struct.unpack_from('<I', d, 4)[0] == len(d) - 8 and n == len(d) - 80, 'sizes'
pcm = d[80:]
first = next(i for i in range(0, len(spk), 4) if spk[i:i + 4] != b'\0\0\0\0')
last = max(i for i in range(0, len(spk), 4) if spk[i:i + 4] != b'\0\0\0\0') + 4
body = spk[first:last]
start = pcm.find(body[:64])
while start >= 0 and start % 4:
    start = pcm.find(body[:64], start + 1)
assert start >= 0, 'the sound is not in the file'
assert pcm[start:start + len(body)] == body, 'not bit for bit'
assert all(b == 0 for b in pcm[:start]), 'noise before the sound'
lead, total = start / 4 / 48000, len(pcm) / 4 / 48000
assert lead_min <= lead <= lead_max, 'silence first: %.3f s' % lead
assert total_min <= total <= total_max, 'length %.3f s' % total
print('a valid 16-bit stereo 48000 WAV: %.2f s of silence (nothing played), then the speakers\' sound bit for bit, %.2f s in all' % (lead, total))
