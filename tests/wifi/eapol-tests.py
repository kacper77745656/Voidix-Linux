#!/usr/bin/env python3
"""Tests for the supplicant handshake code (core/wifi/eapol.c), driven
through core/eapol-tool by an independent test authenticator written here
from IEEE 802.11-2020 12.7 (keys with hmac/hashlib/cryptography).

Usage: python3 -I tests/wifi/eapol-tests.py [EAPOL_TOOL]
"""
import hashlib, hmac, os, random, struct, subprocess, sys
from cryptography.hazmat.primitives import cmac, keywrap
from cryptography.hazmat.primitives.ciphers import algorithms

TOOL = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), '../../core/eapol-tool')
results = []


def check(name, ok, detail=''):
    results.append(ok)
    print(('PASS  ' if ok else 'FAIL  ') + name + ('' if ok or not detail else '\n      ' + detail))


def prf(k, label, data, n):
    out, i = b'', 0
    while len(out) < n:
        out += hmac.new(k, label + b'\0' + data + bytes([i]), 'sha1').digest()
        i += 1
    return out[:n]


def kdf(k, label, data, n):
    out, i = b'', 1
    while len(out) < n:
        out += hmac.new(k, i.to_bytes(2, 'little') + label + data + (n * 8).to_bytes(2, 'little'), 'sha256').digest()
        i += 1
    return out[:n]


def rsn_ie(akm, caps=0):
    body = b'\x01\x00' + b'\x00\x0f\xac\x04' + b'\x01\x00\x00\x0f\xac\x04' + b'\x01\x00\x00\x0f\xac' + bytes([akm]) + struct.pack('<H', caps)
    return bytes([48, len(body)]) + body


class Tool:
    def __init__(self):
        self.p = subprocess.Popen([TOOL], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def cmd(self, line):
        self.p.stdin.write(line + '\n')
        self.p.stdin.flush()
        return self.p.stdout.readline().strip()

    def rx(self, frame, enc=0):
        out = self.cmd('rx %d %s' % (enc, frame.hex() or '-'))
        d = {}
        rest = out.split(' msg=', 1)
        for kv in rest[0].split():
            k, v = kv.split('=', 1)
            d[k] = v
        d['msg'] = rest[1] if len(rest) > 1 else ''
        return d

    def close(self):
        self.p.stdin.close()
        return self.p.wait()


class AP:
    """Test authenticator."""

    def __init__(self, akm, pmk, pmf=False, rsnxe=b''):
        self.akm, self.pmk, self.pmf = akm, pmk, pmf
        self.aa, self.spa = os.urandom(6), os.urandom(6)
        self.ver = {2: 2, 6: 3, 8: 0}[akm]
        caps = 0x80 | (0x40 if akm == 8 else 0) if pmf else 0
        self.rsn = rsn_ie(akm, caps)
        self.rsnxe = rsnxe
        self.counter = 1
        self.gtk, self.gidx = os.urandom(16), 1
        self.igtk, self.iidx = os.urandom(16), 4
        self.anonce = os.urandom(32)

    def own_ie(self):
        return rsn_ie(self.akm, (0x80 | (0x40 if self.akm == 8 else 0)) if self.pmf else 0)

    def init_line(self, beacon_rsn=None, probe_rsn=None):
        h = lambda b: b.hex() if b else '-'
        return 'init %d %d %s %s %s %s %s %s %s %s' % (
            self.akm, int(self.pmf), self.pmk.hex(), self.aa.hex(), self.spa.hex(), self.own_ie().hex(),
            h(self.rsn if beacon_rsn is None else beacon_rsn), h(probe_rsn), h(self.rsnxe), '-')

    def ptk(self, snonce):
        data = min(self.aa, self.spa) + max(self.aa, self.spa) + min(self.anonce, snonce) + max(self.anonce, snonce)
        f = prf if self.akm == 2 else kdf
        p = f(self.pmk, b'Pairwise key expansion', data, 48)
        return p[:16], p[16:32], p[32:48]

    def mic(self, kck, frame):
        if self.ver == 2:
            return hmac.new(kck, frame, 'sha1').digest()[:16]
        c = cmac.CMAC(algorithms.AES(kck))
        c.update(frame)
        return c.finalize()

    def frame(self, info, nonce=b'\0' * 32, rsc=b'\0' * 8, data=b'', kck=None, keylen=16, counter=None, desc=2):
        if counter is None:
            counter = self.counter
            self.counter += 1
        info |= self.ver
        body = bytes([desc]) + struct.pack('>HH', info, keylen) + counter.to_bytes(8, 'big') + nonce + b'\0' * 16 + rsc + b'\0' * 8 + b'\0' * 16 + struct.pack('>H', len(data)) + data
        f = bytes([2, 3]) + struct.pack('>H', len(body)) + body
        if kck:
            f = f[:81] + self.mic(kck, f) + f[97:]
        return f

    def wrap(self, kek, plain):
        if len(plain) < 16 or len(plain) % 8:
            plain += b'\xdd' + b'\0' * ((8 - (len(plain) + 1) % 8) % 8)
            while len(plain) < 16:
                plain += b'\0' * 8
        return keywrap.aes_key_wrap(kek, plain)

    def gtk_kde(self, gtk=None, idx=None):
        return b'\xdd\x16\x00\x0f\xac\x01' + bytes([(self.gidx if idx is None else idx) | 0x04, 0]) + (gtk or self.gtk)

    def igtk_kde(self, igtk=None, idx=None, ipn=b'\x05\0\0\0\0\0'):
        return b'\xdd\x1c\x00\x0f\xac\x09' + struct.pack('<H', self.iidx if idx is None else idx) + ipn + (igtk or self.igtk)

    def m1(self):
        return self.frame(0x0008 | 0x0080, nonce=self.anonce, keylen=16)

    def m3(self, kck, kek, rsn=None, kdes=None, nonce=None, counter=None, encr=True, rsnxe=None):
        if kdes is None:
            kdes = (self.rsn if rsn is None else rsn) + ((self.rsnxe if rsnxe is None else rsnxe)) + self.gtk_kde() + (self.igtk_kde() if self.pmf else b'')
        data = self.wrap(kek, kdes) if encr else kdes
        info = 0x0008 | 0x0040 | 0x0080 | 0x0100 | 0x0200 | (0x1000 if encr else 0)
        return self.frame(info, nonce=self.anonce if nonce is None else nonce, rsc=b'\x07\0\0\0\0\0\0\0', data=data, kck=kck, counter=counter)

    def g1(self, kck, kek, gtk=None, idx=None, igtk=None):
        kdes = self.gtk_kde(gtk, idx) + (self.igtk_kde(igtk) if self.pmf else b'')
        return self.frame(0x0080 | 0x0100 | 0x0200 | 0x1000, rsc=b'\x09\0\0\0\0\0\0\0', data=self.wrap(kek, kdes), kck=kck, keylen=0)


def parse_tx(hexstr):
    f = bytes.fromhex(hexstr)
    info = struct.unpack('>H', f[5:7])[0]
    dlen = struct.unpack('>H', f[97:99])[0]
    return f, info, f[17:49], f[99:99 + dlen]


def mic_ok(ap, kck, f):
    z = f[:81] + b'\0' * 16 + f[97:]
    return hmac.compare_digest(ap.mic(kck, z), f[81:97])


def handshake(name, akm, pmf, rsnxe=b''):
    t = Tool()
    ap = AP(akm, os.urandom(32), pmf, rsnxe)
    check(name + ': init', t.cmd(ap.init_line()) == 'ok')
    r = t.rx(ap.m1())
    f, info, snonce, data = parse_tx(r['tx'])
    kck, kek, tk = ap.ptk(snonce)
    check(name + ': message 2 has a valid MIC', mic_ok(ap, kck, f), r['msg'])
    check(name + ': message 2 key info (pairwise, MIC, version %d)' % ap.ver, info == (0x0008 | 0x0100 | ap.ver), hex(info))
    check(name + ': message 2 carries our RSN element', data == ap.own_ie())
    check(name + ': message 2 replay counter = message 1', f[9:17] == (ap.counter - 1).to_bytes(8, 'big'))
    r = t.rx(ap.m3(kck, kek))
    f, info, _, data = parse_tx(r['tx'])
    check(name + ': message 4 has a valid MIC', mic_ok(ap, kck, f), r['msg'])
    check(name + ': message 4 key info (pairwise, MIC, secure)', info == (0x0008 | 0x0100 | 0x0200 | ap.ver) and data == b'')
    check(name + ': pairwise key installed = authenticator TK', r['ptk'] == tk.hex(), r['ptk'])
    check(name + ': GTK installed with index and RSC', r['gtk'] == '%d:%s:070000000000' % (ap.gidx, ap.gtk.hex()), r['gtk'])
    if pmf:
        check(name + ': IGTK installed with index and IPN', r['igtk'] == '4:%s:050000000000' % ap.igtk.hex(), r['igtk'])
    else:
        check(name + ': no IGTK without PMF', r['igtk'] == '-')
    check(name + ': port authorised', r['auth'] == '1' and r['deauth'] == '0')
    return t, ap, kck, kek, tk


def main():
    random.seed(7)
    # 1-3: normal handshakes for each AKM.
    handshake('WPA2-PSK', 2, False)[0].close()
    handshake('WPA2-PSK with PMF', 2, True)[0].close()
    handshake('WPA2-PSK-SHA256 with PMF', 6, True)[0].close()
    t, ap, kck, kek, tk = handshake('WPA3-SAE (AKM 8, PMF)', 8, True)

    # KRACK: message 3 sent again (newer counter) -> message 4 again, no reinstall.
    r = t.rx(ap.m3(kck, kek))
    check('KRACK: repeated message 3 is answered', r['tx'] != '-' and mic_ok(ap, kck, bytes.fromhex(r['tx'])), r['msg'])
    check('KRACK: repeated message 3 does not reinstall any key', r['ptk'] == '-' and r['gtk'] == '-' and r['igtk'] == '-', str(r))
    # Replay: same counter again.
    r = t.rx(ap.m3(kck, kek, counter=ap.counter - 1))
    check('Replay: message 3 with an old counter is dropped', r['tx'] == '-' and 'replay' in r['msg'], r['msg'])
    # Group rekey.
    ap.gtk, ap.gidx, ap.igtk, ap.iidx = os.urandom(16), 2, os.urandom(16), 5
    r = t.rx(ap.g1(kck, kek), enc=1)
    f, info, _, _ = parse_tx(r['tx'])
    check('Group rekey: message 2 valid (MIC, secure, not pairwise)', mic_ok(ap, kck, f) and info == (0x0100 | 0x0200 | ap.ver), r['msg'])
    check('Group rekey: new GTK and IGTK installed', r['gtk'].startswith('2:' + ap.gtk.hex()) and r['igtk'].startswith('5:' + ap.igtk.hex()), str(r))
    r = t.rx(ap.g1(kck, kek), enc=1)
    check('KRACK: repeated group message answered without reinstalling', r['tx'] != '-' and r['gtk'] == '-' and r['igtk'] == '-', str(r))
    g = ap.g1(kck, kek)
    g = g[:81] + bytes([g[81] ^ 1]) + g[82:]
    r = t.rx(g, enc=1)
    check('Group message with a bad MIC is dropped', r['tx'] == '-' and r['gtk'] == '-', r['msg'])
    # PTK rekey: new 4-way handshake under the existing keys.
    ap.anonce = os.urandom(32)
    r = t.rx(ap.m1(), enc=1)
    f, _, snonce2, _ = parse_tx(r['tx'])
    kck2, kek2, tk2 = ap.ptk(snonce2)
    check('PTK rekey: fresh SNonce', snonce2 != b'' and mic_ok(ap, kck2, f), r['msg'])
    r = t.rx(ap.m3(kck2, kek2), enc=1)
    check('PTK rekey: new pairwise key installed', r['ptk'] == tk2.hex() and tk2 != tk, str(r))
    t.close()

    # Failure cases, each on a fresh handshake.
    def fresh(akm=2, pmf=False, rsnxe=b'', beacon_rsn=None, probe_rsn=None, pmk=None):
        t = Tool()
        ap = AP(akm, os.urandom(32), pmf, rsnxe)
        t.cmd(ap.init_line(beacon_rsn, probe_rsn))
        r = t.rx(ap.m1())
        f, _, snonce, _ = parse_tx(r['tx'])
        if pmk:
            ap.pmk = pmk
        kck, kek, tk = ap.ptk(snonce)
        return t, ap, kck, kek

    t, ap, kck, kek = fresh(pmk=os.urandom(32))
    r = t.rx(ap.m3(kck, kek))
    check('Wrong password: message 3 fails its MIC check, nothing installed',
          r['tx'] == '-' and r['ptk'] == '-' and r['auth'] == '0' and 'MIC' in r['msg'], r['msg'])
    t.close()
    t, ap, kck, kek = fresh()
    m = ap.m3(kck, kek)
    m = m[:120] + bytes([m[120] ^ 0x10]) + m[121:]
    r = t.rx(m)
    check('Tampered message 3 (one bit in key data) is dropped', r['tx'] == '-' and r['ptk'] == '-', r['msg'])
    t.close()
    t, ap, kck, kek = fresh()
    r = t.rx(ap.m3(kck, kek, rsn=rsn_ie(6, 0)))
    check('Downgrade: RSN element in message 3 differs from beacon -> leave (reason 17)',
          r['deauth'] == '17' and r['ptk'] == '-' and r['tx'] == '-', str(r))
    t.close()
    t, ap, kck, kek = fresh(beacon_rsn=rsn_ie(2, 0x0c), probe_rsn=rsn_ie(2, 0))
    r = t.rx(ap.m3(kck, kek, rsn=rsn_ie(2, 0)))
    check('RSN element matching the probe response (not the beacon) is accepted', r['auth'] == '1', str(r))
    t.close()
    t, ap, kck, kek = fresh(akm=8, pmf=True, rsnxe=b'\xf4\x01\x20')
    r = t.rx(ap.m3(kck, kek, rsnxe=b''))
    check('Downgrade: RSNX element missing from message 3 -> leave (reason 17)', r['deauth'] == '17', str(r))
    t.close()
    t, ap, kck, kek = fresh(akm=8, pmf=True, rsnxe=b'\xf4\x01\x20')
    r = t.rx(ap.m3(kck, kek))
    check('SAE with RSNX element in beacon and message 3 is accepted', r['auth'] == '1', str(r))
    t.close()
    t, ap, kck, kek = fresh()
    r = t.rx(ap.m3(kck, kek, nonce=os.urandom(32)))
    check('Message 3 with a different ANonce is dropped', r['tx'] == '-' and 'ANonce' in r['msg'], r['msg'])
    t.close()
    t, ap, kck, kek = fresh(akm=6, pmf=True)
    r = t.rx(ap.m3(kck, kek, kdes=ap.rsn + ap.gtk_kde()))
    check('PMF on but no IGTK in message 3 -> leave', r['deauth'] != '0' and r['ptk'] == '-', str(r))
    t.close()
    t, ap, kck, kek = fresh()
    r = t.rx(ap.m3(kck, kek, kdes=ap.rsn))
    check('No GTK in message 3 -> leave', r['deauth'] != '0' and r['ptk'] == '-', str(r))
    t.close()
    t, ap, kck, kek = fresh()
    r = t.rx(ap.m3(kck, kek, encr=False))
    check('Message 3 with unencrypted key data is dropped', r['tx'] == '-' and r['ptk'] == '-', r['msg'])
    t.close()
    t, ap, kck, kek = fresh()
    r = t.rx(ap.frame(0x0008 | 0x0080, nonce=ap.anonce, desc=254))
    check('Old WPA (descriptor 254) frame is dropped', r['tx'] == '-', r['msg'])
    t.close()
    t = Tool()
    ap = AP(2, os.urandom(32))
    t.cmd(ap.init_line())
    ap.ver = 1
    r = t.rx(ap.m1())
    check('Key descriptor version 1 (TKIP era) is dropped', r['tx'] == '-', r['msg'])
    t.close()
    t = Tool()
    ap = AP(2, os.urandom(32))
    t.cmd(ap.init_line())
    r = t.rx(ap.m3(os.urandom(16), os.urandom(16)))
    check('Message 3 before message 1 is dropped', r['tx'] == '-', r['msg'])
    t.close()

    # Fuzz: corrupted frames (bits changed, cut short) must never be answered,
    # install keys or crash: before the handshake (message 3) and after it
    # (group messages).
    t = Tool()
    ap = AP(8, os.urandom(32), True)
    t.cmd(ap.init_line())
    r = t.rx(ap.m1())
    f, _, snonce, _ = parse_tx(r['tx'])
    kck, kek, _ = ap.ptk(snonce)

    def corrupt(frame):
        m = bytearray(frame)
        for _ in range(random.randint(1, 4)):
            m[random.randrange(len(m))] ^= random.randint(1, 255)
        if random.random() < 0.3:
            m = m[:random.randrange(len(m))]
        return bytes(m)

    def silent(r):
        # A corruption can turn a frame into something shaped like message 1,
        # which has no MIC by design: answering it with message 2 is normal
        # (as in wpa_supplicant). Nothing may ever be installed or authorised.
        nothing = r['ptk'] == '-' and r['gtk'] == '-' and r['igtk'] == '-' and r['auth'] == '0'
        return nothing and (r['tx'] == '-' or r['msg'].startswith('4-way handshake: message 1 in'))
    m3 = ap.m3(kck, kek)
    bad = sum(not silent(t.rx(corrupt(m3))) for _ in range(1500))
    check('Fuzz: 1500 corrupted message 3 frames, none accepted', bad == 0, 'accepted %d' % bad)
    r = t.rx(ap.m1())             # the corruptions may have started a new handshake
    f, _, snonce, _ = parse_tx(r['tx'])
    kck, kek, _ = ap.ptk(snonce)
    r = t.rx(ap.m3(kck, kek))
    check('Fuzz: a real handshake still works afterwards', r['auth'] == '1', str(r))
    bad = 0
    for _ in range(1500):
        ap.gtk = os.urandom(16)
        bad += not silent(t.rx(corrupt(ap.g1(kck, kek)), enc=1))
    rc = t.close()
    check('Fuzz: 1500 corrupted group messages, none accepted, no crash', bad == 0 and rc == 0, 'accepted %d, exit %s' % (bad, rc))

    n = len(results)
    print('%d/%d passed' % (sum(results), n))
    sys.exit(0 if all(results) else 1)


main()
