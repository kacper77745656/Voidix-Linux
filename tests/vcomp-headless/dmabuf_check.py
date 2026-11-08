#!/usr/bin/env python3
# Checks vcomp's linux-dmabuf feedback on the wire (run against hh started with HH_FAKE_DMABUF=1):
#   python3 dmabuf_check.py SOCKET_PATH
# Binds zwp_linux_dmabuf_v1 at the highest offered version, asks for the default feedback and prints what came back.
import array, mmap, os, socket, struct, sys
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect(sys.argv[1])
def msg(obj, op, payload=b''):
    s.sendall(struct.pack('<II', obj, ((8 + len(payload)) << 16) | op) + payload)
def wstr(t):
    b = t.encode() + b'\0'; return struct.pack('<I', len(b)) + b + b'\0' * ((4 - len(b) % 4) % 4)
buf, fds = b'', []
def pump():
    global buf
    data, anc, _, _ = s.recvmsg(65536, socket.CMSG_SPACE(16 * 4))
    for lvl, typ, d in anc:
        if lvl == socket.SOL_SOCKET and typ == socket.SCM_RIGHTS:
            a = array.array('i'); a.frombytes(d[:len(d) - len(d) % 4]); fds.extend(a)
    buf += data
def events():
    global buf
    while len(buf) >= 8:
        obj, sz = struct.unpack('<II', buf[:8]); size, op = sz >> 16, sz & 0xffff
        if len(buf) < size: break
        yield obj, op, buf[8:size]; buf = buf[size:]
def roundtrip(cb):
    msg(1, 0, struct.pack('<I', cb)); done = False; out = []
    while not done:
        pump()
        for e in events():
            if e[0] == cb: done = True
            else: out.append(e)
    return out
msg(1, 1, struct.pack('<I', 2))                  # get_registry -> 2
globs = {}
for obj, op, p in roundtrip(3):
    if obj == 2 and op == 0:
        name, ln = struct.unpack('<II', p[:8]); iface = p[8:8 + ln - 1].decode(); ver = struct.unpack('<I', p[8 + ((ln + 3) & ~3):][:4])[0]
        globs[iface] = (name, ver)
name, ver = globs['zwp_linux_dmabuf_v1']; print('offered zwp_linux_dmabuf_v1 version', ver)
msg(2, 0, struct.pack('<I', name) + wstr('zwp_linux_dmabuf_v1') + struct.pack('<II', ver, 4))   # bind -> 4
evs = roundtrip(5)
print('format/modifier events on bind:', sum(1 for e in evs if e[0] == 4))
if ver < 4: sys.exit(0)
msg(4, 2, struct.pack('<I', 6))                  # get_default_feedback -> 6
names = {0: 'done', 1: 'format_table', 2: 'main_device', 3: 'tranche_done', 4: 'tranche_target_device', 5: 'tranche_formats', 6: 'tranche_flags'}
for obj, op, p in roundtrip(7):
    if obj != 6: print('other event', obj, op); continue
    n = names.get(op, op)
    if op == 1:
        size = struct.unpack('<I', p)[0]; fd = fds.pop(0)
        m = mmap.mmap(fd, size, mmap.MAP_PRIVATE, mmap.PROT_READ)
        ents = [struct.unpack('<IIQ', m[i:i + 16]) for i in range(0, size, 16)]
        print(n, 'size', size, 'entries', [(struct.pack('<I', f).decode(), hex(mod)) for f, _, mod in ents])
    elif op in (2, 4):
        ln = struct.unpack('<I', p[:4])[0]; dev = struct.unpack('<Q', p[4:4 + ln])[0]; print(n, 'dev %d:%d' % (os.major(dev), os.minor(dev)))
    elif op == 5:
        ln = struct.unpack('<I', p[:4])[0]; print(n, list(struct.unpack('<%dH' % (ln // 2), p[4:4 + ln])))
    elif op == 6: print(n, struct.unpack('<I', p)[0])
    else: print(n)
