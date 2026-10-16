#!/usr/bin/env python3
"""AES-SIV-CMAC-256 (core/net/aes_siv.c) against Python's cryptography (OpenSSL).
Usage: python3 -I tests/net/siv-tests.py [SIV_TOOL]"""
import os, random, subprocess, sys
from cryptography.hazmat.primitives.ciphers.aead import AESSIV
TOOL = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '../../core/siv-tool')
h = lambda b: b.hex() or '-'
def run(*a): return subprocess.run([TOOL, *a], capture_output=True, text=True).stdout.strip()
random.seed(3)
ok = {'seal': 0, 'open': 0, 'tamper': 0}
N = 60
for i in range(N):
    key, ad, nonce = os.urandom(32), os.urandom(random.choice([0, 1, 48, 100, 300])), os.urandom(16)
    pt = os.urandom(random.choice([0, 0, 0, 1, 15, 16, 17, 40, 200]))
    want = AESSIV(key).encrypt(pt, [ad, nonce])
    ok['seal'] += run('seal', key.hex(), h(ad), nonce.hex(), h(pt)) == want.hex()
    ok['open'] += run('open', key.hex(), h(ad), nonce.hex(), want.hex()) == h(pt)
    bad = bytearray(want); bad[random.randrange(len(bad))] ^= 1 << random.randrange(8)
    ok['tamper'] += run('open', key.hex(), h(ad), nonce.hex(), bytes(bad).hex()) == 'ERROR'
names = {'seal': 'seal matches OpenSSL', 'open': 'open gives the plaintext back', 'tamper': 'tampered input refused'}
for k, v in ok.items():
    print(('PASS' if v == N else 'FAIL') + '  AES-SIV %s (%d/%d, incl. empty plaintext as NTS uses)' % (names[k], v, N))
sys.exit(0 if all(v == N for v in ok.values()) else 1)
