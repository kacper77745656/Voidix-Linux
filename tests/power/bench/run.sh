#!/bin/sh
# Run the vpower bench in QEMU on the sound test kernel, with alsa-utils from
# its package. Keys and the power button are sent through the QEMU monitor
# when the guest prints READY lines.
# Usage: tests/power/bench/run.sh OUTDIR PKGDIR
set -eu
REPO=$(cd "$(dirname "$0")/../../.." && pwd)
WORK=${WORK:-/home/claude/build}
OUT=$1 PKGS=$2
QEMU=${QEMU:-$WORK/qemu/qemu-11.1.2/build/qemu-system-x86_64}
KERNEL=$WORK/soundtest/soundtest.efi
GEN=$(ls "$WORK"/kernel-obj/*/usr/gen_init_cpio | head -1)
DR=$WORK/dev-root
UB=$WORK/wifitest/ubuntu-root
ROOT=$OUT/root
MON=/tmp/claude-0/pwr-$$.sock
mkdir -p "$OUT" /tmp/claude-0
rm -rf "$ROOT" && mkdir -p "$ROOT"
"$REPO/vx/vx" --root "$ROOT" install --nodeps "$PKGS"/alsa-lib-*.vx "$PKGS"/alsa-utils-*.vx \
	"$WORK"/repo/final/ncurses-libs-6.6-1.vx > "$OUT/install.log"
"$WORK/bin/dr" 'cd /src/core && make -s power/vpower'

LIST=$OUT/initramfs.list
{
	for d in /bin /dev /proc /sys /tmp /run /var /etc /usr /usr/bin /usr/lib; do echo "dir $d 0755 0 0"; done
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "slink /lib usr/lib 0777 0 0"
	echo "slink /lib64 usr/lib 0777 0 0"
	echo "file /init $REPO/tests/power/bench/init.sh 0755 0 0"
	echo "file /bin/busybox $UB/usr/bin/busybox 0755 0 0"
	for l in ld-linux-x86-64.so.2 libc.so.6 libm.so.6; do echo "file /usr/lib/$l $DR/usr/lib/$l 0755 0 0"; done
	echo "file /usr/bin/vpower $REPO/core/power/vpower 0755 0 0"
	(cd "$ROOT" && find usr -mindepth 1 | sort) | while read -r f; do
		[ "$f" = usr/bin ] || [ "$f" = usr/lib ] && continue
		if [ -L "$ROOT/$f" ]; then echo "slink /$f $(readlink "$ROOT/$f") 0777 0 0"
		elif [ -d "$ROOT/$f" ]; then echo "dir /$f 0755 0 0"
		else echo "file /$f $ROOT/$f 0755 0 0"; fi
	done
} > "$LIST"
"$GEN" "$LIST" > "$OUT/initramfs.cpio"

rm -f "$OUT/serial.log" "$MON"
# The driver: wait for READY lines on the serial log and act through the monitor.
python3 -I - "$OUT/serial.log" "$MON" <<'PY' &
import socket, sys, time
log, mon = sys.argv[1:3]
s = None
for _ in range(300):
    try:
        s = socket.socket(socket.AF_UNIX); s.connect(mon); break
    except OSError:
        time.sleep(0.2)
s.settimeout(2)
def cmd(c):
    s.sendall(c.encode() + b"\n")
    try: s.recv(65536)
    except Exception: pass
def seen(tag):
    try: return ("READY:" + tag) in open(log, errors="replace").read()
    except OSError: return False
def wait(tag):
    for _ in range(1200):
        if seen(tag): return True
        time.sleep(0.25)
    return False
try: s.recv(65536)
except Exception: pass
if wait("keys"):
    time.sleep(1)
    for k in ("volumeup", "volumeup", "audiomute"):
        cmd("sendkey " + k); time.sleep(0.6)
if wait("keys2"):
    time.sleep(1)
    for k in ("audiomute", "volumedown"):
        cmd("sendkey " + k); time.sleep(0.6)
if wait("power"):
    time.sleep(1)
    cmd("system_powerdown")
PY
DRV=$!
timeout 300 "$QEMU" -machine q35 -cpu max -smp 2 -m 1024 -display none -monitor "unix:$MON,server,nowait" -no-reboot \
	-audiodev none,id=snd0 -device ich9-intel-hda -device hda-duplex,audiodev=snd0 \
	-kernel "$KERNEL" -initrd "$OUT/initramfs.cpio" -append "console=ttyS0" \
	-serial "file:$OUT/serial.log" || true
kill $DRV 2>/dev/null || true
grep -a '^RESULT' "$OUT/serial.log" | tr -d '\r' > "$OUT/results.txt" || true
cat "$OUT/results.txt"
grep -q '^RESULT SUMMARY pass=[0-9]* fail=0' "$OUT/results.txt"
