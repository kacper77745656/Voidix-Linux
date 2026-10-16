#!/bin/sh
# Known-answer and cross-checks for core/wifi/wpa_crypto.c against
# published vectors (IEEE 802.11 Annex J, RFC 3394, RFC 4493) and against
# independent Python implementations (hashlib/hmac/cryptography).
# Usage: tests/wifi/crypto-tests.sh   (after: make -C core wc-tool in the dev root)
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WC=$REPO/core/wc-tool
pass=0 fail=0
expect() { # name expected command...
	name=$1 want=$2; shift 2
	got=$("$@" 2>&1)
	if [ "$got" = "$want" ]; then pass=$((pass + 1)); echo "PASS  $name"
	else fail=$((fail + 1)); echo "FAIL  $name"; echo "      want $want"; echo "      got  $got"; fi
}

# --- Published vectors ---------------------------------------------------
expect "PSK: Annex J.4 vector 1 (password / IEEE)" \
	f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e \
	$WC psk password 49454545
expect "PSK: Annex J.4 vector 2 (ThisIsAPassword / ThisIsASSID)" \
	0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af \
	$WC psk ThisIsAPassword 5468697349734153534944
expect "PSK: Annex J.4 vector 3 (32 x a / 32 x Z)" \
	becb93866bb8c3832cb777c2f559807c8c59afcb6eae734885001300a981cc62 \
	$WC psk aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a5a
expect "PSK: 7 characters is refused" ERROR $WC psk 1234567 41
expect "PSK: 64 characters that are not hex is refused" ERROR \
	$WC psk zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz 41
expect "Key wrap: RFC 3394 4.1 (128-bit data, 128-bit KEK)" \
	1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5 \
	$WC wrap 000102030405060708090a0b0c0d0e0f 00112233445566778899aabbccddeeff
expect "Key unwrap: RFC 3394 4.1" 00112233445566778899aabbccddeeff \
	$WC unwrap 000102030405060708090a0b0c0d0e0f 1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5
expect "Key unwrap: one flipped bit is rejected" ERROR \
	$WC unwrap 000102030405060708090a0b0c0d0e0f 1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe4
expect "CMAC: RFC 4493 example 1 (empty)" bb1d6929e95937287fa37d129b756746 \
	$WC cmac 2b7e151628aed2a6abf7158809cf4f3c ""
expect "CMAC: RFC 4493 example 2 (16 bytes)" 070a16b46b4d4144f79bdd9dd04a287c \
	$WC cmac 2b7e151628aed2a6abf7158809cf4f3c 6bc1bee22e409f96e93d7e117393172a
expect "MIC: version 1 (TKIP era) is refused" ERROR $WC mic 1 2 00000000000000000000000000000000 00

# --- Random cross-checks against Python ---------------------------------
python3 -I - "$WC" <<'PY'
import hashlib, hmac, os, random, subprocess, sys
from cryptography.hazmat.primitives import cmac, keywrap
from cryptography.hazmat.primitives.ciphers import algorithms
wc = sys.argv[1]
def run(*a): return subprocess.run([wc, *a], capture_output=True, text=True).stdout.strip()
def prf(k, label, data, n):
    out, i = b'', 0
    while len(out) < n:
        out += hmac.new(k, label + b'\0' + data + bytes([i]), 'sha1').digest(); i += 1
    return out[:n]
def kdf(k, label, data, n):
    out, i = b'', 1
    while len(out) < n:
        out += hmac.new(k, i.to_bytes(2, 'little') + label + data + (n * 8).to_bytes(2, 'little'), 'sha256').digest(); i += 1
    return out[:n]
def cm(k, d):
    c = cmac.CMAC(algorithms.AES(k)); c.update(d); return c.finalize()
res = {}
def check(name, ok):
    res.setdefault(name, []).append(ok)
rnd = random.Random(1)
for t in range(40):
    pw = ''.join(rnd.choice('abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 !#$%&()*+,-./:;<=>?@[]^_{|}~') for _ in range(rnd.randint(8, 63)))
    ssid = os.urandom(rnd.randint(1, 32))
    if t < 10:
        check('PSK matches PBKDF2-HMAC-SHA1(4096)', run('psk', pw, ssid.hex()) == hashlib.pbkdf2_hmac('sha1', pw.encode(), ssid, 4096, 32).hex())
    k, d = os.urandom(rnd.choice([16, 32, 48])), os.urandom(rnd.randint(0, 100))
    n = rnd.choice([16, 32, 48, 64, 80])
    check('PRF-SHA1 matches reference', run('prf', k.hex(), 'Pairwise key expansion', d.hex(), str(n)) == prf(k, b'Pairwise key expansion', d, n).hex())
    check('KDF-SHA256 matches reference', run('kdf', k.hex(), 'Pairwise key expansion', d.hex(), str(n)) == kdf(k, b'Pairwise key expansion', d, n).hex())
    pmk, aa, spa, an, sn = os.urandom(32), os.urandom(6), os.urandom(6), os.urandom(32), os.urandom(32)
    data = min(aa, spa) + max(aa, spa) + min(an, sn) + max(an, sn)
    for akm, f in ((2, prf), (6, kdf), (8, kdf)):
        p = f(pmk, b'Pairwise key expansion', data, 48)
        check('PTK (AKM %d) matches reference' % akm,
              run('ptk', str(akm), pmk.hex(), aa.hex(), spa.hex(), an.hex(), sn.hex()) == ' '.join((p[:16].hex(), p[16:32].hex(), p[32:48].hex())))
        h = hmac.new(pmk, b'PMK Name' + aa + spa, 'sha1' if akm == 2 else 'sha256').digest()[:16]
        check('PMKID (AKM %d) matches reference' % akm, run('pmkid', str(akm), pmk.hex(), aa.hex(), spa.hex()) == h.hex())
    kck, frame = os.urandom(16), os.urandom(rnd.randint(95, 300))
    check('MIC v2 = HMAC-SHA1-128', run('mic', '2', '2', kck.hex(), frame.hex()) == hmac.new(kck, frame, 'sha1').digest()[:16].hex())
    check('MIC v3 = AES-CMAC', run('mic', '3', '6', kck.hex(), frame.hex()) == cm(kck, frame).hex())
    check('MIC v0 for SAE = AES-CMAC', run('mic', '0', '8', kck.hex(), frame.hex()) == cm(kck, frame).hex())
    check('MIC: version/AKM mismatch refused', run('mic', '2', '8', kck.hex(), frame.hex()) == 'ERROR')
    kek, kd = os.urandom(16), os.urandom(8 * rnd.randint(2, 40))
    w = keywrap.aes_key_wrap(kek, kd)
    check('Key wrap matches cryptography', run('wrap', kek.hex(), kd.hex()) == w.hex())
    check('Key unwrap matches cryptography', run('unwrap', kek.hex(), w.hex()) == kd.hex())
    bad = bytearray(w); bad[rnd.randrange(len(bad))] ^= 1 << rnd.randrange(8)
    check('Key unwrap rejects a tampered blob', run('unwrap', kek.hex(), bytes(bad).hex()) == 'ERROR')
for name, oks in res.items():
    print(('PASS' if all(oks) else 'FAIL') + '  %s (%d/%d random cases)' % (name, sum(oks), len(oks)))
PY
