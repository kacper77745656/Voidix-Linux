#!/usr/bin/env python3
"""vdns while the network comes and goes: waking up, a new address, no address at all.

Usage (root): python3 -I tests/net/dns-network-tests.py VDNS [wake|none]
Works in a network of its own (a new network namespace, a tap device as the Wi-Fi card); the computer's network and its own vdns
are not touched. `wake` and `none` run only that half; without a word both run at the same time (about 20 s).
"""
import fcntl, os, random, socket, struct, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
VDNS = sys.argv[1]
if len(sys.argv) < 3:
    both = [subprocess.Popen([sys.executable, '-I', __file__, VDNS, half]) for half in ('wake', 'none')]
    sys.exit(max(p.wait() for p in both))

os.unshare(os.CLONE_NEWNET)
TMP = tempfile.mkdtemp(prefix='vdns-net-')
bad = 0


def check(name, ok, detail=''):
    global bad
    bad |= not ok
    print(('PASS  ' if ok else 'FAIL  ') + name + ('' if ok else '   ' + str(detail)), flush=True)


# ---- the network, by netlink (there is no `ip` command here)
nl = socket.socket(socket.AF_NETLINK, socket.SOCK_RAW, 0)
RTM_NEWLINK, RTM_NEWADDR, RTM_DELADDR, RTM_NEWROUTE, RTM_DELROUTE = 16, 20, 21, 24, 25


def attr(t, data):
    return struct.pack('HH', len(data) + 4, t) + data + b'\0' * (-len(data) % 4)


def request(kind, flags, body):
    nl.send(struct.pack('IHHII', len(body) + 16, kind, flags | 5, 1, 0) + body)        # REQUEST | ACK
    err = struct.unpack('i', nl.recv(8192)[16:20])[0]
    if err:
        raise OSError(-err, os.strerror(-err))


def link(index, up=None, oper=None):
    body = struct.pack('BBHiII', 0, 0, 0, index, up or 0, 1 if up is not None else 0)
    if oper is not None:
        body += attr(17, b'\x01') + attr(16, bytes([oper]))                               # LINKMODE dormant, OPERSTATE
    request(RTM_NEWLINK, 0, body)


def address(add, ip):
    a = socket.inet_aton(ip)
    request(RTM_NEWADDR if add else RTM_DELADDR, 0x600 if add else 0, struct.pack('BBBBi', 2, 32, 0, 0, 1) + attr(2, a) + attr(1, a))


def route(add):                                                                             # the way out, through the card
    request(RTM_NEWROUTE if add else RTM_DELROUTE, 0x500 if add else 0,
            struct.pack('BBBBBBBBI', 2, 0, 0, 0, 254, 16, 253, 1, 0) + attr(4, struct.pack('i', card)))


link(1, up=1)
tap = os.open('/dev/net/tun', os.O_RDWR)
fcntl.ioctl(tap, 0x400454ca, struct.pack('16sH22x', b'wlan0', 0x1002))
card = socket.if_nametoindex('wlan0')
UP, DORMANT = 6, 5
link(card, oper=DORMANT)
link(card, up=1, oper=DORMANT)
IPS = ('198.51.100.1', '198.51.100.2')


def leave():
    route(False)
    for ip in IPS: address(False, ip)
    link(card, oper=DORMANT)


def arrive(after):
    link(card, oper=UP)
    time.sleep(after)
    for ip in IPS: address(True, ip)
    route(True)


def ask(name, timeout=9):
    """(seconds, answer code, address) or (seconds, None, None)"""
    q = struct.pack('>HHHHHH', random.randrange(65536), 0x100, 1, 0, 0, 0)
    q += b''.join(bytes([len(l)]) + l.encode() for l in name.split('.')) + b'\0' + struct.pack('>HH', 1, 1)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(timeout)
    t = time.time()
    s.sendto(q, ('127.0.0.1', 53))
    try:
        m = s.recv(4096)
    except socket.timeout:
        return time.time() - t, None, None
    return time.time() - t, m[3] & 15, socket.inet_ntoa(m[-4:]) if not m[3] & 15 else None


def cpu(pid):
    f = open('/proc/%d/stat' % pid).read().rsplit(') ', 1)[1].split()
    return int(f[11]) + int(f[12])


srv = subprocess.Popen([sys.executable, '-I', HERE + '/dot-server.py', TMP, '8853'], stdout=subprocess.PIPE, text=True)
assert srv.stdout.readline().strip() == 'READY'
threading.Thread(target=lambda: [0 for _ in srv.stdout], daemon=True).start()
args = [VDNS, '--name', 'dns.test', '--ca', TMP + '/ca.pem']
for ip in IPS: args += ['--server', ip + ':8853']
vd = subprocess.Popen(args, stderr=open(TMP + '/log', 'w'))
time.sleep(0.4)
try:
    if sys.argv[2] == 'wake':
        t, code, ip = ask('offline.test')
        check('not connected: fails at once', code == 2 and t < 0.3, (t, code))
        arrive(0)                                       # within the 2 seconds after a failure
        t, code, ip = ask('first.test')
        check('an address arrives: the next question is answered at once (%.2f s)' % t, code == 0 and t < 0.5, (t, code))
        leave()
        t, code, ip = ask('gone.test')
        check('disconnected: fails at once', code == 2 and t < 0.3, (t, code))
        th = threading.Thread(target=arrive, args=(2.5,))
        th.start()
        time.sleep(0.2)
        c = cpu(vd.pid)
        t, code, ip = ask('waking.test')
        th.join()
        check('asked while the address is on its way: answered when it is there (%.2f s)' % t, code == 0 and ip == '192.0.2.6' and 2 < t < 3, (t, code))
        check('no work while waiting', cpu(vd.pid) - c < 5, cpu(vd.pid) - c)
        # The connection goes silent, the Wi-Fi reconnects: the old connection must not be used again.
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.sendto(struct.pack('>HHHHHH', 5, 0x100, 1, 0, 0, 0) + b'\5quiet\4test\0' + struct.pack('>HH', 1, 1), ('127.0.0.1', 53))
        time.sleep(0.2)
        leave()
        arrive(0.2)
        t, code, ip = ask('again.test')
        check('reconnected: a new connection is used at once (%.2f s)' % t, code == 0 and t < 0.5, (t, code))
        t, code, ip = ask('more.test')
        check('and kept', code == 0 and t < 0.2, (t, code))
    else:
        link(card, oper=UP)
        c = cpu(vd.pid)
        t, code, ip = ask('noaddress.test')
        check('connected, but nobody hands out an address: fails after its 5 seconds (%.1f s)' % t, code == 2 and 4 < t < 6, (t, code))
        check('no work while waiting', cpu(vd.pid) - c < 5, cpu(vd.pid) - c)
        time.sleep(max(0, 15.5 - t))
        t, code, ip = ask('later.test')
        check('15 seconds later: fails at once', code == 2 and t < 0.3, (t, code))
    check('vdns still runs', vd.poll() is None)
finally:
    vd.kill()
    srv.kill()
    for f in os.listdir(TMP): os.unlink(TMP + '/' + f)
    os.rmdir(TMP)
sys.exit(bad)
