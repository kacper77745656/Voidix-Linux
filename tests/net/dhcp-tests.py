#!/usr/bin/env python3
# (2026-11-22) vdhcp against a small DHCP server over a veth pair in a network namespace of its own (run as root; needs
# pyroute2: pip install pyroute2). The laptop's link is "wlan0", the router's end "srv0" (10.9.0.1).
#   1  vdhcp gets 10.9.0.50/24 and the default route
#   2  with the link down (as vwifi does before every search, and for as long as no saved network is in range) vdhcp uses
#      no processor time (before 2026-11-22 it ran a whole core: the packet socket's "network is down" error was never read)
#   3  the link up again: the address comes back
#   4  down and up five times quickly, then idle: still no processor time, and the address comes back
# Usage: unshare -n python3 -I tests/net/dhcp-tests.py VDHCP-BINARY
import os, socket, struct, subprocess, sys, threading, time
from pyroute2 import IPRoute

VD = sys.argv[1]
ip = IPRoute()
ip.link('add', ifname='wlan0', kind='veth', peer='srv0')
W, S = ip.link_lookup(ifname='wlan0')[0], ip.link_lookup(ifname='srv0')[0]
ip.addr('add', index=S, address='10.9.0.1', mask=24)
for i in (W, S): ip.link('set', index=i, state='up')
lo = ip.link_lookup(ifname='lo')[0]
ip.link('set', index=lo, state='up')

# ---- the router: answers DISCOVER with OFFER and REQUEST with ACK, 10.9.0.50 for everyone
stop = False
def server():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.setsockopt(socket.SOL_SOCKET, 25, b'srv0\0')          # SO_BINDTODEVICE
    s.bind(('0.0.0.0', 67))
    s.settimeout(0.2)
    while not stop:
        try:
            d, _ = s.recvfrom(1500)
        except socket.timeout:
            continue
        if len(d) < 240 or d[0] != 1 or d[236:240] != b'\x63\x82\x53\x63':
            continue
        opts, i, mtype = d[240:], 0, 0
        while i < len(opts) and opts[i] != 255:
            if opts[i] == 0: i += 1; continue
            if opts[i] == 53: mtype = opts[i + 2]
            i += 2 + opts[i + 1]
        reply = {1: 2, 3: 5}.get(mtype)
        if not reply:
            continue
        r = bytearray(240)
        r[0], r[1], r[2] = 2, 1, 6
        r[4:8] = d[4:8]                                        # xid
        r[10:12] = d[10:12]                                    # flags
        r[16:20] = socket.inet_aton('10.9.0.50')               # yiaddr
        r[20:24] = socket.inet_aton('10.9.0.1')
        r[28:44] = d[28:44]                                    # chaddr
        r[236:240] = b'\x63\x82\x53\x63'
        r += bytes([53, 1, reply, 54, 4]) + socket.inet_aton('10.9.0.1')
        r += bytes([51, 4]) + struct.pack('>I', 3600) + bytes([1, 4]) + socket.inet_aton('255.255.255.0')
        r += bytes([3, 4]) + socket.inet_aton('10.9.0.1') + bytes([255])
        s.sendto(bytes(r), ('255.255.255.255', 68))
threading.Thread(target=server, daemon=True).start()

log = open('/tmp/claude-0/dhcp-tests.vdhcp.log', 'w')
p = subprocess.Popen([VD, 'wlan0'], stdout=log, stderr=log)
passed = failed = 0
def ok(cond, what):
    global passed, failed
    print(('ok   ' if cond else 'FAIL ') + what)
    if cond: passed += 1
    else: failed += 1
def has_addr():
    return any(a.get_attr('IFA_ADDRESS') == '10.9.0.50' for a in ip.get_addr(index=W))
def wait_addr(secs):
    t = time.time() + secs
    while time.time() < t:
        if has_addr(): return True
        time.sleep(0.1)
    return False
def ticks():
    with open('/proc/%d/stat' % p.pid) as f:
        v = f.read().rsplit(')', 1)[1].split()
    return int(v[11]) + int(v[12])                             # utime + stime (100 = one core for a second)
def cpu_over(secs):
    a = ticks(); time.sleep(secs); return ticks() - a

ok(wait_addr(10), "vdhcp gets 10.9.0.50 from the router")
ok(any(r.get_attr('RTA_GATEWAY') == '10.9.0.1' for r in ip.get_routes(family=socket.AF_INET)), "and the default route through it")
ip.link('set', index=W, state='down')
time.sleep(0.5)
c = cpu_over(4)
ok(c <= 5, "link down: vdhcp uses no processor time (%d ticks in 4 s; a whole core is 400)" % c)
ok(not has_addr(), "link down: the address is gone")
ip.link('set', index=W, state='up')
ok(wait_addr(10), "link up again: the address comes back")
for _ in range(5):
    ip.link('set', index=W, state='down'); time.sleep(0.1); ip.link('set', index=W, state='up'); time.sleep(0.1)
ip.link('set', index=W, state='down')
time.sleep(0.5)
c = cpu_over(3)
ok(c <= 5, "after five quick downs and ups, down again: no processor time (%d ticks in 3 s)" % c)
ip.link('set', index=W, state='up')
ok(wait_addr(10), "and up: the address comes back")
stop = True
p.terminate(); p.wait()
print("%d passed, %d failed (vdhcp's log: /tmp/claude-0/dhcp-tests.vdhcp.log)" % (passed, failed))
sys.exit(1 if failed else 0)
