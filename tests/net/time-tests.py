#!/usr/bin/env python3
"""Tests for vtime against chrony (Ubuntu's, test only) as the NTS server.
chrony's NTS key exchange points the client to 127.0.0.2, where a small
proxy passes NTP packets on to chrony (and can corrupt them).

Usage: python3 -I tests/net/time-tests.py VTIME CHRONYD
"""
import os, random, socket, subprocess, sys, tempfile, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
VTIME, CHRONYD = sys.argv[1], sys.argv[2]
T = tempfile.mkdtemp(prefix='vtime-tests-')
subprocess.run([sys.executable, '-I', os.path.join(HERE, 'dot-server.py'), T, '0', '--certs-only'], check=True)
os.chmod(T + '/nts.test.key', 0o600)
open(T + '/chrony.conf', 'w').write('''port 11123
bindaddress 127.0.0.1
ntsport 4460
ntsntpserver 127.0.0.2
ntsserverkey {t}/nts.test.key
ntsservercert {t}/nts.test.pem
ntsdumpdir {t}
pidfile {t}/chronyd.pid
driftfile {t}/drift
local stratum 1
allow all
cmdport 0
user root
'''.format(t=T))
chrony = subprocess.Popen([CHRONYD, '-x', '-d', '-f', T + '/chrony.conf'], stdout=open(T + '/chronyd.log', 'w'), stderr=subprocess.STDOUT)
time.sleep(1.5)

mode = {'corrupt': False, 'drop': False, 'seen': 0}


def proxy():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(('127.0.0.2', 11123))
    up = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    up.settimeout(2)
    while True:
        data, client = s.recvfrom(4096)
        mode['seen'] += 1
        up.sendto(data, ('127.0.0.1', 11123))
        try:
            reply = up.recv(4096)
        except socket.timeout:
            continue
        if mode['drop']:
            continue
        if mode['corrupt']:
            b = bytearray(reply)
            i = random.choice([33, 41, 45, 60, len(b) - 3])    # timestamps, identifier, authenticator
            b[i] ^= 0x10
            reply = bytes(b)
        s.sendto(reply, client)


threading.Thread(target=proxy, daemon=True).start()
results = []


def check(name, ok, detail=''):
    results.append(bool(ok))
    print(('PASS  ' if ok else 'FAIL  ') + name + ('' if ok or not detail else '\n      ' + detail), flush=True)


def vtime(*server, ca=None):
    args = [VTIME, '--once', '--dry-run', '--ca', ca or T + '/ca.pem']
    for s in server:
        args += ['--server', s]
    r = subprocess.run(args, capture_output=True, text=True, timeout=60)
    return r.returncode, r.stderr


rc, log = vtime('nts.test=127.0.0.1:4460')
check('NTS key exchange and authenticated time with chrony', rc == 0 and 'offset' in log and 'would correct' in log, log)
check("server's redirect to its time service (127.0.0.2) followed", mode['seen'] >= 3, str(mode['seen']))
rc, log = vtime('wrong.test=127.0.0.1:4460')
check('certificate for another name: refused', rc != 0 and 'certificate' in log, log)
other = tempfile.mkdtemp(prefix='vtime-ca-')
subprocess.run([sys.executable, '-I', os.path.join(HERE, 'dot-server.py'), other, '0', '--certs-only'], check=True)
rc, log = vtime('nts.test=127.0.0.1:4460', ca=other + '/ca.pem')
check('certificate from an untrusted authority: refused', rc != 0 and 'certificate' in log, log)
mode['corrupt'] = True
rc, log = vtime('nts.test=127.0.0.1:4460')
check('altered time answers: rejected, clock left alone', rc != 0 and 'would correct' not in log, log)
mode['corrupt'] = False
mode['drop'] = True
rc, log = vtime('nts.test=127.0.0.1:4460')
check('no answers: gives up without touching the clock', rc != 0 and 'would correct' not in log, log)
mode['drop'] = False
rc, log = vtime('nts.test=127.0.0.1:4460', 'nts.test=127.0.0.1:4460')
check('two servers that agree: clock corrected from both', rc == 0 and log.count('offset') == 2, log)
rc, log = vtime('nts.test=127.0.0.1:4461', 'nts.test=127.0.0.1:4460')
check('one of two servers down: the other is used', rc == 0 and 'would correct' in log, log)
chrony.kill()
chrony.wait()
print('%d/%d passed' % (sum(results), len(results)))
sys.exit(0 if all(results) else 1)
