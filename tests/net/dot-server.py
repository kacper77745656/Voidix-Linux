#!/usr/bin/env python3
"""A small DNS-over-TLS server for testing vdns (test only).

Usage: python3 -I tests/net/dot-server.py DIR PORT [--wrong-name] [--fuzz] [--certs-only]
  DIR      holds (or gets) ca.pem, server.pem, server.key for "dns.test"
           (with --wrong-name, the certificate is for "other.test")
  PORT     TCP port on 127.0.0.1 (and every address, for QEMU)
Answers:   NAME.test A -> 192.0.2.(len(NAME)), AAAA -> 2001:db8::1,
           nx.test -> NXDOMAIN, big.test TXT -> ~1500 bytes, ttl3.test A
           with TTL 3, slow.test answered after 2 s. Answers to a batch of
           pipelined questions go back in reverse order. quiet.test: the first
           connection that is asked it goes silent for good (a dead
           connection that still looks open); later connections answer it.
           --fuzz: answers are randomly corrupted.
Logs one line per question to stdout:
  Q name type length padded=0|1 ecs=0|1 opts=CODES
"""
import datetime, os, random, select, socket, ssl, struct, subprocess, sys, threading, time
try:
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.x509.oid import NameOID
except ImportError:                             # on Voidix: the openssl command makes the certificates
    x509 = None

DIR, PORT = sys.argv[1], int(sys.argv[2])
WRONG = '--wrong-name' in sys.argv
FUZZ = '--fuzz' in sys.argv
os.makedirs(DIR, exist_ok=True)


def openssl_certs():
    def run(*a):
        subprocess.run(('openssl',) + a, check=True, cwd=DIR, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ec_key = ('-newkey', 'ec', '-pkeyopt', 'ec_paramgen_curve:P-256', '-nodes')
    conf = DIR + '/req.cnf'
    open(conf, 'w').write('[req]\ndistinguished_name=dn\n[dn]\n[ca]\nbasicConstraints=critical,CA:TRUE\n'
                          'keyUsage=critical,digitalSignature,keyCertSign,cRLSign\n')
    run('req', '-x509', '-config', conf, '-extensions', 'ca', '-subj', '/CN=Voidix test CA', '-days', '3650', *ec_key,
        '-keyout', 'ca.key', '-out', 'ca.pem')
    for name in ('dns.test', 'other.test', 'nts.test'):
        open(DIR + '/ext.cnf', 'w').write('subjectAltName=DNS:%s\nextendedKeyUsage=serverAuth\n' % name)
        run('req', '-new', '-config', conf, '-subj', '/CN=' + name, *ec_key, '-keyout', name + '.key', '-out', 'x.csr')
        run('x509', '-req', '-in', 'x.csr', '-CA', 'ca.pem', '-CAkey', 'ca.key', '-CAcreateserial', '-days', '365',
            '-extfile', 'ext.cnf', '-out', name + '.pem')


def make_certs():
    if x509 is None:
        return openssl_certs()
    now = datetime.datetime.now(datetime.timezone.utc)
    ca_key = ec.generate_private_key(ec.SECP256R1())
    ca_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'Voidix test CA')])
    ca = (x509.CertificateBuilder().subject_name(ca_name).issuer_name(ca_name).public_key(ca_key.public_key())
          .serial_number(x509.random_serial_number()).not_valid_before(now - datetime.timedelta(days=1))
          .not_valid_after(now + datetime.timedelta(days=3650))
          .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
          .add_extension(x509.KeyUsage(digital_signature=True, key_cert_sign=True, crl_sign=True, content_commitment=False,
                                       key_encipherment=False, data_encipherment=False, key_agreement=False,
                                       encipher_only=False, decipher_only=False), critical=True)
          .sign(ca_key, hashes.SHA256()))
    open(DIR + '/ca.pem', 'wb').write(ca.public_bytes(serialization.Encoding.PEM))
    for name in ('dns.test', 'other.test', 'nts.test'):
        key = ec.generate_private_key(ec.SECP256R1())
        cert = (x509.CertificateBuilder().subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, name)]))
                .issuer_name(ca_name).public_key(key.public_key()).serial_number(x509.random_serial_number())
                .not_valid_before(now - datetime.timedelta(days=1)).not_valid_after(now + datetime.timedelta(days=365))
                .add_extension(x509.SubjectAlternativeName([x509.DNSName(name)]), critical=False)
                .add_extension(x509.ExtendedKeyUsage([x509.oid.ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
                .sign(ca_key, hashes.SHA256()))
        open('%s/%s.pem' % (DIR, name), 'wb').write(cert.public_bytes(serialization.Encoding.PEM))
        open('%s/%s.key' % (DIR, name), 'wb').write(key.private_bytes(serialization.Encoding.PEM,
                                                    serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))


if not os.path.exists(DIR + '/ca.pem'):
    make_certs()
if '--certs-only' in sys.argv:
    sys.exit(0)
name = 'other.test' if WRONG else 'dns.test'
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain('%s/%s.pem' % (DIR, name), '%s/%s.key' % (DIR, name))


def parse_name(m, off):
    labels = []
    while True:
        n = m[off]
        if n == 0:
            return '.'.join(labels), off + 1
        if n & 0xc0:
            return '.'.join(labels), off + 2
        labels.append(m[off + 1:off + 1 + n].decode('ascii', 'replace'))
        off += 1 + n


def answer(q):
    qid, flags = struct.unpack('>HH', q[:4])
    name, off = parse_name(q, 12)
    qtype, qclass = struct.unpack('>HH', q[off:off + 4])
    question = q[12:off + 4]
    rest = q[off + 4:]
    # Look at the OPT record we were sent.
    padded = ecs = 0
    codes = []
    has_opt = False
    if struct.unpack('>H', q[10:12])[0] == 1 and len(rest) >= 11 and rest[0] == 0 and struct.unpack('>H', rest[1:3])[0] == 41:
        has_opt = True
        rdlen = struct.unpack('>H', rest[9:11])[0]
        o = 11
        while o + 4 <= 11 + rdlen:
            code, ln = struct.unpack('>HH', rest[o:o + 4])
            codes.append(code)
            if code == 12: padded = 1
            if code == 8: ecs = 1
            o += 4 + ln
    print('Q %s %d %d padded=%d ecs=%d opts=%s' % (name, qtype, len(q), int(padded and len(q) % 128 == 0), ecs,
                                                   ','.join(map(str, codes)) or '-'), flush=True)
    lname = name.lower()
    rcode, rrs, ttl = 0, [], 300
    if lname == 'nx.test':
        rcode = 3
    elif lname == 'ttl3.test' and qtype == 1:
        rrs, ttl = [(1, bytes([192, 0, 2, 3]))], 3
    elif lname == 'big.test' and qtype == 16:
        rrs = [(16, bytes([250]) + b'x' * 250) for _ in range(6)]
    elif lname.endswith('.test') and qtype == 1:
        rrs = [(1, bytes([192, 0, 2, len(lname.split('.')[0])]))]
    elif lname.endswith('.test') and qtype == 28:
        rrs = [(28, bytes.fromhex('20010db8000000000000000000000001'))]
    body = b''.join(b'\xc0\x0c' + struct.pack('>HHIH', t, 1, ttl, len(d)) + d for t, d in rrs)
    if rcode == 3:   # SOA in authority for negative caching
        soa = b'\x00' * 2 + struct.pack('>IIIII', 1, 3600, 600, 86400, 60)
        body = b'\xc0\x0c' + struct.pack('>HHIH', 6, 1, 60, len(soa)) + soa
        counts = (0, 1)
    else:
        counts = (len(rrs), 0)
    opt = b'\x00' + struct.pack('>HHIH', 41, 1232, 0, 0) if has_opt else b''
    hdr = struct.pack('>HHHHHH', qid, 0x8180 | (flags & 0x0100) | rcode, 1, counts[0], counts[1], 1 if has_opt else 0)
    m = hdr + question + body + opt
    if FUZZ:
        m = bytearray(m)
        for _ in range(random.randint(1, 6)):
            m[random.randrange(len(m))] = random.randrange(256)
        if random.random() < 0.3:
            m = m[:random.randrange(1, len(m))]
        m = bytes(m)
    return m, lname == 'slow.test'


quiet_done = False


def client(conn):
    global quiet_done
    buf = b''
    quiet = False
    conn.settimeout(120)
    try:
        while True:
            data = conn.recv(65536)
            if not data:
                return
            buf += data
            batch = []
            while len(buf) >= 2 and len(buf) >= 2 + struct.unpack('>H', buf[:2])[0]:
                n = struct.unpack('>H', buf[:2])[0]
                batch.append(buf[2:2 + n])
                buf = buf[2 + n:]
            if quiet:
                continue
            if not quiet_done and any(b'\x05quiet\x04test' in q for q in batch):
                quiet_done = quiet = True
                continue
            answers = [answer(q) for q in batch]
            for m, slow in reversed(answers):     # out of order on purpose
                if slow:
                    threading.Timer(2, lambda m=m: conn.sendall(struct.pack('>H', len(m)) + m)).start()
                else:
                    conn.sendall(struct.pack('>H', len(m)) + m)
    except (OSError, ssl.SSLError):
        pass


srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(('0.0.0.0', PORT))
srv.listen(16)
print('READY', flush=True)
while True:
    c, _ = srv.accept()
    try:
        s = ctx.wrap_socket(c, server_side=True)
    except (OSError, ssl.SSLError):
        c.close()
        continue
    threading.Thread(target=client, args=(s,), daemon=True).start()
