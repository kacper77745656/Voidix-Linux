#!/usr/bin/env python3
"""Checks for the SAE code (core/wifi/sae.c): the password element from
both methods compared with an independent Python implementation of IEEE
802.11-2020 12.4.4.2.2 (hunting and pecking) and 12.4.4.2.3 (hash to
element, simplified SWU), plus the two-party self-test.

Usage: python3 -I tests/wifi/sae-tests.py [SAE_TOOL]
"""
import hashlib, hmac, os, random, subprocess, sys

TOOL = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '../../core/sae-tool')
p = 0xffffffff00000001000000000000000000000000ffffffffffffffffffffffff
a = p - 3
b = 0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b
n = 0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551
z = p - 10


def kdf(key, label, ctx, bits):
    out, i = b'', 1
    while len(out) * 8 < bits:
        out += hmac.new(key, i.to_bytes(2, 'little') + label + ctx + bits.to_bytes(2, 'little'), 'sha256').digest()
        i += 1
    return out[:bits // 8]


def rhs(x):
    return (x * x * x + a * x + b) % p


def is_qr(v):
    return pow(v, (p - 1) // 2, p) == 1


def sqrt(v):
    return pow(v, (p + 1) // 4, p)


def inv(v):
    return pow(v, p - 2, p)


def add(P, Q):
    if P is None: return Q
    if Q is None: return P
    (x1, y1), (x2, y2) = P, Q
    if x1 == x2 and (y1 + y2) % p == 0: return None
    if P == Q: l = (3 * x1 * x1 + a) * inv(2 * y1) % p
    else: l = (y2 - y1) * inv(x2 - x1) % p
    x3 = (l * l - x1 - x2) % p
    return (x3, (l * (x1 - x3) - y1) % p)


def mul(k, P):
    R = None
    while k:
        if k & 1: R = add(R, P)
        P = add(P, P)
        k >>= 1
    return R


def macs(m1, m2):
    return max(m1, m2) + min(m1, m2)


def pwe_hnp(own, peer, pw):
    key = macs(own, peer)
    for counter in range(1, 41):
        seed = hmac.new(key, pw + bytes([counter]), 'sha256').digest()
        x = int.from_bytes(kdf(seed, b'SAE Hunting and Pecking', p.to_bytes(32, 'big'), 256), 'big')
        if x < p and is_qr(rhs(x)):
            y = sqrt(rhs(x))
            if (seed[-1] & 1) != (y & 1): y = p - y
            return (x, y)
    raise RuntimeError('no PWE')


def sswu(u):
    m = (z * z * pow(u, 4, p) + z * u * u) % p
    t = inv(m) if m else 0
    x1 = b * inv(z * a) % p if m == 0 else (-b * inv(a)) * (1 + t) % p
    gx1 = rhs(x1)
    x2 = z * u * u * x1 % p
    x, v = (x1, gx1) if is_qr(gx1) else (x2, rhs(x2))
    y = sqrt(v)
    if (u & 1) != (y & 1): y = p - y
    assert y * y % p == v
    return (x, y)


def hkdf_expand(prk, info, length):
    out, t, i = b'', b'', 1
    while len(out) < length:
        t = hmac.new(prk, t + info + bytes([i]), 'sha256').digest()
        out += t
        i += 1
    return out[:length]


def pwe_h2e(own, peer, pw, ssid):
    prk = hmac.new(ssid, pw, 'sha256').digest()
    P = [sswu(int.from_bytes(hkdf_expand(prk, info, 48), 'big') % p)
         for info in (b'SAE Hash to Element u1 P1', b'SAE Hash to Element u2 P2')]
    pt = add(P[0], P[1])
    val = int.from_bytes(hmac.new(b'\0' * 32, macs(own, peer), 'sha256').digest(), 'big') % (n - 1) + 1
    return mul(val, pt)


results = []
random.seed(5)
for method in (0, 1):
    ok = 0
    for i in range(12):
        own, peer = os.urandom(6), os.urandom(6)
        pw = ''.join(random.choice('abcdefghijklmnopqrstuvwxyz0123456789 ') for _ in range(random.randint(8, 30))).strip() or 'password'
        ssid = os.urandom(random.randint(1, 32))
        out = subprocess.run([TOOL, 'pwe', str(method), own.hex(), peer.hex(), pw, ssid.hex()], capture_output=True, text=True).stdout.strip()
        want = pwe_h2e(own, peer, pw.encode(), ssid) if method else pwe_hnp(own, peer, pw.encode())
        ok += out == '%064x%064x' % want
    name = 'hash-to-element' if method else 'hunting and pecking'
    results.append(ok == 12)
    print(('PASS' if ok == 12 else 'FAIL') + '  password element (%s) matches the Python reference: %d/12' % (name, ok))
r = subprocess.run([TOOL, 'selftest', '25'], capture_output=True, text=True)
print(r.stdout, end='')
results.append(r.returncode == 0)
sys.exit(0 if all(results) else 1)
