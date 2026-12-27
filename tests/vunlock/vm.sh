#!/bin/sh
# The start screen (core/vunlock) on a virtual PC: a Voidix kernel, an encrypted NVMe disk with the size of memory that real disks ask for
# (1 GiB), a wrong and then the right password on a virtual keyboard, and a stand-in for vinit (tests/qemu/fakeinit.c) that keeps the
# kernel's log on the disk and powers off. Nothing outside WORK is touched. Without KVM it takes about a minute.
#   usage: QEMU=PROGRAM OVMF=FOLDER KERNEL=bzImage ARGON2=USR-FOLDER sh tests/vunlock/vm.sh WORK
# KERNEL: any kernel for one PC (voidix.disk= in its settings, read from KCONFIG, default: the .config of its build folder). The test disk
# gets that id. VUNLOCK: a program to test instead of building the one here.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
W=${1:?usage: see the top of this file}
KCONFIG=${KCONFIG:-$(dirname "$KERNEL")/../../../.config}
ID=$(sed -n 's/^CONFIG_CMDLINE=.*voidix\.disk=\([0-9a-f-]*\).*/\1/p' "$KCONFIG")
[ ${#ID} = 36 ] || { echo "no voidix.disk= in the kernel's settings"; exit 1; }
rm -rf "$W/vm"; mkdir -p "$W/vm/root" "$W/vm/core"; cd "$W/vm"
say() { echo "$(date +%T) $*"; }

say "programs"
cp -r "$R/core/." core/; find core -name '*.o' -delete
make -s -C core DEPS=/usr CFLAGS="-O2 -march=x86-64-v3 -I$ARGON2/include" LDFLAGS="-L$ARGON2/lib" vunlock/vunlock vluks/vluks luks-tool
[ -z "${VUNLOCK:-}" ] || cp "$VUNLOCK" core/vunlock/vunlock
cc -static -O1 -o vinit "$R/tests/qemu/fakeinit.c"

say "the encrypted disk"
mkdir -p root/var/lib/vx/generations/1/bin root/usr root/etc root/dev root/proc root/sys root/run root/tmp root/var/log
cp vinit root/var/lib/vx/generations/1/bin/vinit
printf 'current = 1\nprevious = 0\ntries = 0\n' > root/var/lib/vx/boot
truncate -s 64M plain.img; mkfs.ext4 -q -F -b 4096 -E lazy_itable_init=1,lazy_journal_init=1,nodiscard,root_owner=0:0 -d root plain.img
truncate -s 80M disk.img
printf 'right one\n' | VLUKS_MEMORY=1048576 VLUKS_PASSES=1 core/vluks/vluks format disk.img > /dev/null
python3 -I - "$ID" <<'P'
import hashlib, sys
f = open('disk.img', 'r+b')
for at in 0, 16384:                      # both copies of the header: the id, and the checksum over the whole copy
    f.seek(at); h = bytearray(f.read(16384))
    h[168:208] = sys.argv[1].encode().ljust(40, b'\0'); h[448:512] = bytes(64)
    h[448:480] = hashlib.sha256(h).digest(); f.seek(at); f.write(h)
P
echo "0 $((64 * 256))" > blocks
printf 'right one' | core/luks-tool encrypt disk.img plain.img blocks > /dev/null

say "the first program"
python3 -I - core/vunlock/vunlock <<'P'
# A cpio archive with /init: what the kernel unpacks over its own first program.
import sys
def entry(name, data, mode, n=[1]):
    n[0] += 1; b = name.encode() + b'\0'
    h = b'070701' + b''.join(b'%08x' % v for v in (n[0], mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(b), 0))
    pad = lambda x: x + bytes(-len(x) % 4)
    return pad(h + b) + pad(data)
open('initrd', 'wb').write(entry('init', open(sys.argv[1], 'rb').read(), 0o100755) + entry('TRAILER!!!', b'', 0))
P
cp "$OVMF/OVMF_VARS.4m.fd" vars.fd
say "starting it"
"$QEMU" -machine q35 -accel tcg,thread=multi -cpu max -smp 4 -m 2500 -display none -vga std -monitor unix:mon,server,nowait -no-reboot \
	-drive if=pflash,format=raw,readonly=on,file="$OVMF/OVMF_CODE.4m.fd" -drive if=pflash,format=raw,file=vars.fd \
	-kernel "$KERNEL" -initrd initrd -drive if=none,id=d,format=raw,file=disk.img -device nvme,serial=test,drive=d > qemu.log 2>&1 &
Q=$!; trap 'kill $Q 2>/dev/null || :' EXIT
python3 -I - $Q <<'P' || { cat qemu.log; exit 1; }
import os, socket, sys, time
pid = int(sys.argv[1]); s = socket.socket(socket.AF_UNIX)
for _ in range(200):
    try: s.connect('mon'); break
    except OSError: time.sleep(0.1)
def cmd(c):
    s.sendall(c.encode() + b'\n'); time.sleep(0.15); s.settimeout(0.3)
    try: return s.recv(65536)
    except OSError: return b''
def alive():
    try: return os.waitid(os.P_PID, pid, os.WEXITED | os.WNOHANG | os.WNOWAIT) is None
    except ChildProcessError: return os.path.exists('/proc/%d' % pid) and open('/proc/%d/stat' % pid).read().split()[2] != 'Z'
def picture(name): cmd('screendump %s.ppm' % name); return open(name + '.ppm', 'rb').read() if os.path.exists(name + '.ppm') else b''
def typed(t):
    for c in t: cmd('sendkey ' + {' ': 'spc'}.get(c, c))
t = time.time(); last = b''; same = 0
while same < 2 and time.time() - t < 240:          # the password screen is there when the picture stands still and is not one colour
    time.sleep(2); p = picture('start'); same = same + 1 if p == last and len(set(p[100:])) > 3 else 0; last = p
print('  password screen after about %.0f s' % (time.time() - t - 4))
time.sleep(3); last = picture('start')                 # (it can still get its last line after that)
typed('wrong'); cmd('sendkey ret'); t = time.time(); time.sleep(3)
while time.time() - t < 200:                       # busy, then the dots shake and are gone: the picture is the first one again
    if picture('wrong') == last: break
    time.sleep(1)
print('  wrong password refused after %.0f s' % (time.time() - t))
typed('right one'); picture('typed'); cmd('sendkey ret'); t = time.time()
while alive() and time.time() - t < 300: time.sleep(0.5)
print('  %s' % ('powered off by the next program after %.0f s' % (time.time() - t) if not alive() else 'STILL RUNNING'))
sys.exit(alive())
P
trap - EXIT
printf 'right one' | core/luks-tool decrypt disk.img after.img > /dev/null
debugfs -R 'cat /var/kmsg.txt' after.img 2>/dev/null > kernel.log
sed -n 's/^[^;]*;\(vunlock: .*\)/  \1/p' kernel.log
[ "$(debugfs -R 'cat /var/marker' after.img 2>/dev/null | tail -1)" = "vinit reached" ] && grep -q 'wrong password' kernel.log && grep -q 'unlocked with keyslot 0' kernel.log && ! grep -qi 'segfault\|general protection\|out of memory' kernel.log &&
	echo "PASS  wrong password refused, right one opens the disk, the next program starts" || { echo "FAIL"; exit 1; }
