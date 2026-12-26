#!/usr/bin/env python3
"""Tests for vdns against a local DNS-over-TLS test server (dot-server.py).
Needs root: runs in a network namespace of its own, so the computer's vdns is not touched.

Usage: python3 -I tests/net/dns-tests.py [VDNS [answers|failures|garbage]]
Without the last word the three parts run at the same time (they do not depend on each other).
"""
import fcntl, os, random, socket, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
VDNS = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '../../core/net/vdns')
PART = sys.argv[2] if len(sys.argv) > 2 else None
if not PART:
    parts = [subprocess.Popen([sys.executable, '-I', __file__, VDNS, part]) for part in ('answers', 'failures', 'garbage')]
    codes = [p.wait() for p in parts]
    print('all three parts passed' if not any(codes) else 'FAILED')
    sys.exit(1 if any(codes) else 0)
os.unshare(os.CLONE_NEWNET)
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
    fcntl.ioctl(s, 0x8914, struct.pack('16sH22x', b'lo', 1))       # SIOCSIFFLAGS: lo up
TMP = tempfile.mkdtemp(prefix='vdns-tests-')
results = []


def finish():
    import shutil
    shutil.rmtree(TMP, ignore_errors=True)
    print('%s: %d/%d passed' % (PART, sum(results), len(results)))
    sys.exit(0 if all(results) else 1)


def check(name, ok, detail=''):
    results.append(bool(ok))
    print(('PASS  ' if ok else 'FAIL  ') + name + ('' if ok or not detail else '\n      ' + str(detail)), flush=True)


class Server:
    def __init__(self, port, *flags):
        self.lines = []
        self.p = subprocess.Popen([sys.executable, '-I', os.path.join(HERE, 'dot-server.py'), TMP, str(port), *flags],
                                  stdout=subprocess.PIPE, text=True)
        assert self.p.stdout.readline().strip() == 'READY'
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for l in self.p.stdout:
            self.lines.append(l.strip())

    def stop(self):
        self.p.kill()
        self.p.wait()


def start_vdns(port):
    p = subprocess.Popen([VDNS, '--server', '127.0.0.1:%d' % port, '--name', 'dns.test', '--ca', TMP + '/ca.pem'],
                         stderr=open(TMP + '/vdns-%d.log' % port, 'w'))
    time.sleep(0.5)
    return p


def query(name, qtype=1, edns=None, tcp=False, qid=None, timeout=8):
    qid = random.randrange(65536) if qid is None else qid
    q = struct.pack('>HHHHHH', qid, 0x0100, 1, 0, 0, 1 if edns else 0)
    q += b''.join(bytes([len(l)]) + l.encode() for l in name.split('.')) + b'\0' + struct.pack('>HH', qtype, 1)
    if edns:
        opts = edns.get('opts', b'')
        q += b'\0' + struct.pack('>HHIH', 41, edns.get('size', 1232), 0x8000 if edns.get('do') else 0, len(opts)) + opts
    if tcp:
        s = socket.create_connection(('127.0.0.1', 53), timeout=timeout)
        s.sendall(struct.pack('>H', len(q)) + q)
        buf = b''
        while len(buf) < 2 or len(buf) < 2 + struct.unpack('>H', buf[:2])[0]:
            d = s.recv(65536)
            if not d: break
            buf += d
        s.close()
        r = buf[2:]
    else:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.settimeout(timeout)
        s.sendto(q, ('127.0.0.1', 53))
        try:
            r = s.recv(65536)
        except socket.timeout:
            r = b''
        s.close()
    return parse(r) if r else None


def skip(m, o):
    while True:
        n = m[o]
        if n == 0: return o + 1
        if n & 0xc0: return o + 2
        o += 1 + n


def parse(m):
    qid, flags, qd, an, ns, ar = struct.unpack('>HHHHHH', m[:12])
    o = 12
    for _ in range(qd): o = skip(m, o) + 4
    rrs = []
    for sec, cnt in enumerate((an, ns, ar)):
        for _ in range(cnt):
            o = skip(m, o)
            t, c, ttl, ln = struct.unpack('>HHIH', m[o:o + 10])
            rrs.append((sec, t, ttl, m[o + 10:o + 10 + ln]))
            o += 10 + ln
    return {'id': qid, 'rcode': flags & 15, 'tc': bool(flags & 0x200), 'rrs': rrs, 'len': len(m)}


def a_records(r):
    return [socket.inet_ntoa(d) for s, t, ttl, d in r['rrs'] if t == 1] if r else []


if PART == 'garbage':
    # Corrupted answers from the server must not crash vdns.
    fz = Server(8855, '--fuzz')
    vd = start_vdns(8855)
    for i in range(300):
        query('fuzz%d.test' % i, timeout=1)
    check('300 corrupted answers from the server: vdns still running', vd.poll() is None)
    vd.kill(); vd.wait()
    fz.stop()

    finish()

srv = Server(8853)
vd = start_vdns(8853)
if PART == 'answers':
    r = query('hello.test')
    check('A record over UDP is answered (192.0.2.5)', a_records(r) == ['192.0.2.5'], r)
    check('client without EDNS gets no OPT record back', r and not any(t == 41 for s, t, ttl, d in r['rrs']), r)
    q = [l for l in srv.lines if l.startswith('Q hello.test ')]
    check('question reached the server padded to a 128-byte block', q and 'padded=1' in q[-1], q)
    r = query('edns.test', edns={'size': 4096, 'opts': struct.pack('>HH', 8, 8) + bytes([0, 1, 24, 0, 203, 0, 113, 0])})
    check('client with EDNS gets an OPT record back', r and any(t == 41 for s, t, ttl, d in r['rrs']), r)
    q = [l for l in srv.lines if l.startswith('Q edns.test ')]
    check("client's EDNS client-subnet option is not passed on", q and 'ecs=0' in q[-1] and 'opts=12' in q[-1], q)
    r = query('six.test', qtype=28)
    check('AAAA record answered', r and any(t == 28 for s, t, ttl, d in r['rrs']), r)
    r = query('nx.test')
    check('NXDOMAIN passed through', r and r['rcode'] == 3, r)
    n0 = len([l for l in srv.lines if l.startswith('Q hello.test ')])
    r = query('hello.test')
    n1 = len([l for l in srv.lines if l.startswith('Q hello.test ')])
    check('repeat question answered from the cache (server not asked)', a_records(r) == ['192.0.2.5'] and n1 == n0, (n0, n1))
    r = query('HeLLo.TeSt')
    check('cache ignores letter case', a_records(r) and len([l for l in srv.lines if l.startswith('Q hello.test ') or l.startswith('Q HeLLo')]) == n1)
    query('ttl3.test')
    time.sleep(1.6)
    r = query('ttl3.test')
    ttls = [ttl for s, t, ttl, d in r['rrs'] if t == 1] if r else []
    check('cached answer counts its TTL down', ttls and ttls[0] < 3, ttls)
    time.sleep(2.5)
    before = len([l for l in srv.lines if l.startswith('Q ttl3.test ')])
    query('ttl3.test')
    check('expired cache entry is asked again', len([l for l in srv.lines if l.startswith('Q ttl3.test ')]) == before + 1)
    r = query('big.test', qtype=16)
    check('large answer over UDP without EDNS: truncated (TC) so the client retries over TCP', r and r['tc'], r)
    r = query('big.test', qtype=16, tcp=True)
    check('large answer over TCP: complete', r and not r['tc'] and len([1 for x in r['rrs'] if x[1] == 16]) == 6, r)

    # Many questions at once (the server answers them out of order).
    out = {}
    def ask(i):
        out[i] = query('p%s.test' % ('x' * (i % 40)), qtype=1)
    threads = [threading.Thread(target=ask, args=(i,)) for i in range(30)]
    for t in threads: t.start()
    for t in threads: t.join()
    check('30 simultaneous questions, all answered correctly', all(a_records(out[i]) == ['192.0.2.%d' % (1 + i % 40)] for i in range(30)))
    t0 = time.time()
    r = query('slow.test')
    check('slow answer (2 s) still delivered', a_records(r) == ['192.0.2.4'] and time.time() - t0 >= 1.9)

    # A connection that dies without a word (Wi-Fi reconnected with a new address): vdns notices and uses a new one.
    t0 = time.time()
    r = query('quiet.test', timeout=8)
    dt = time.time() - t0
    check('dead connection: vdns makes a new one and the question is answered (within 5 s)', a_records(r) == ['192.0.2.5'] and dt < 5.5, (r, dt))
    r = query('afterquiet.test')
    check('after that, questions are answered at once', a_records(r) == ['192.0.2.10'], r)

    # Bad input from programs must not hurt.
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    for i in range(3000):
        s.sendto(os.urandom(random.randint(0, 600)), ('127.0.0.1', 53))
    s.close()
    time.sleep(0.5)
    r = query('after.test')
    check('3000 random packets later vdns still answers', a_records(r) == ['192.0.2.5'] and vd.poll() is None, r)
    vd.kill(); vd.wait()
    srv.stop()
    finish()

# Server goes away: lookups fail quickly instead of hanging.
srv.stop()
time.sleep(0.5)
t0 = time.time()
r = query('down.test')
check('server unreachable: SERVFAIL, not a hang', r and r['rcode'] == 2 and time.time() - t0 < 6, (r, time.time() - t0))
srv = Server(8853)
time.sleep(2.5)
r = query('back.test')
check('server back: answers again', a_records(r) == ['192.0.2.4'], r)
vd.kill(); vd.wait()

# A certificate for a different name must be refused.
bad = Server(8854, '--wrong-name')
vd = start_vdns(8854)
r = query('wrongcert.test')
check('certificate for another name: refused (SERVFAIL), question never answered', r and r['rcode'] == 2 and
      not any(l.startswith('Q wrongcert') for l in bad.lines), r)
check('the refusal is logged', 'certificate' in open(TMP + '/vdns-8854.log').read())
check('failures are logged once, not for every lookup', open(TMP + '/vdns-8853.log').read().count('will keep trying') <= 2,
      open(TMP + '/vdns-8853.log').read())
vd.kill(); vd.wait()
bad.stop()
srv.stop()
finish()
