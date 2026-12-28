#!/bin/sh
# Does a quick shutdown count as a good start? A small virtual PC with the real vinit, vpower and vlog and a Voidix kernel; its disk is read
# afterwards. Cases, side by side: a click on Restart and on Shut down 2 seconds after the desktop's start (good: tries = 0), the power button
# then (does not count: tries stays 1), a start that lasts more than 10 seconds (good). About a minute without KVM.
#   usage: QEMU=PROGRAM KERNEL=bzImage GEN=FOLDER sh tests/vinit/stop-vm.sh WORK [CORE]
# GEN: a system version (bin, lib, etc) for vlog and the C library. CORE: a built core/ folder; without it, it is built in WORK.
# OLD=FOLDER with an older vinit and vpower: the click on Restart also with those; it must not count (the test can see the difference).
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd); W=${1:?usage: see the top of this file}/stop-vm; CORE=${2:-}
rm -rf "$W"; mkdir -p "$W"; [ -z "$CORE" ] || CORE=$(cd "$CORE" && pwd); cd "$W"
[ -n "$CORE" ] || { cp -r "$R/core" core; find core -name '*.o' -delete; make -s -j4 -C core DEPS=/usr vinit/vinit power/vpower; CORE=$W/core; }
cc -static -O1 -Wall -Wextra -o vterm "$R/tests/vinit/stop-vm.c"
python3 -I - <<'P'
# A cpio archive with /init: what the kernel unpacks over its own first program.
def entry(name, data, mode, n=[1]):
    n[0] += 1; b = name.encode() + b'\0'
    h = b'070701' + b''.join(b'%08x' % v for v in (n[0], mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(b), 0))
    pad = lambda x: x + bytes(-len(x) % 4)
    return pad(h + b) + pad(data)
open('initrd', 'wb').write(entry('init', open('vterm', 'rb').read(), 0o100755) + entry('TRAILER!!!', b'', 0))
P

disk() {        # NAME WHAT VINIT VPOWER
	r=$1.root; g=$r/var/lib/vx/generations/1
	mkdir -p $g/bin $g/lib/voidix/services $r/var/log $r/var/lib/voidix $r/etc $r/usr $r/dev $r/proc $r/sys $r/run $r/tmp $r/home
	ln -s usr/bin $r/bin; ln -s usr/lib $r/lib; ln -s usr/lib $r/lib64
	cp "$GEN/bin/vlog" "$3" "$4" vterm $g/bin/; cp -L "$GEN"/lib/ld-linux-x86-64.so.2 "$GEN"/lib/libc.so.6 "$GEN"/lib/libm.so.6 $g/lib/
	cp "$R/core/services/vlog" "$R/core/services/vpower" $g/lib/voidix/services/
	sed "s|^run = .*|run = /usr/bin/vterm $2|" "$R/core/services/vterm" > $g/lib/voidix/services/vterm
	printf 'root:x:0:0::/:/bin/sh\n' > $r/etc/passwd; printf 'root:x:0:\n' > $r/etc/group
	grep '^vlog:' "$GEN/../../../../../etc/passwd" >> $r/etc/passwd; grep '^vlog:' "$GEN/../../../../../etc/group" >> $r/etc/group
	printf 'current = 1\nprevious = 0\ntries = 1\n' > $r/var/lib/vx/boot
	truncate -s 64M $1.img; mkfs.ext4 -q -F -E root_owner=0:0 -d $r $1.img
}
run() {         # NAME
	"$QEMU" -machine q35 -accel tcg -cpu max -smp 1 -m 512 -display none -vga std -no-reboot -monitor unix:$1.mon,server,nowait -debugcon file:$1.dbg \
		-kernel "$KERNEL" -initrd initrd -device qemu-xhci -drive if=none,id=d,format=raw,file=$1.img -device usb-storage,drive=d -nic none > $1.qemu 2>&1 &
	q=$!; n=0; pressed=
	while kill -0 $q 2>/dev/null; do
		n=$((n + 1)); [ $n -lt 360 ] || { echo "$1: stopped after 3 minutes" >> $1.qemu; kill $q; }
		if [ -z "$pressed" ] && grep -q press-now $1.dbg 2>/dev/null; then
			pressed=1; python3 -I -c 'import socket,sys,time; s=socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); s.sendall(b"system_powerdown\n"); time.sleep(.5)' $1.mon
		fi
		sleep 0.5
	done
	wait $q 2>/dev/null || :
}
N="$CORE/vinit/vinit $CORE/power/vpower"
disk restart restart $N; disk off off $N; disk button button $N; disk stay stay $N; all="restart off button stay"
[ -z "${OLD:-}" ] || { disk old restart "$OLD/vinit" "$OLD/vpower"; all="$all old"; }
for c in $all; do run $c & done; wait

bad=0
for c in $all; do
	case $c in button|old) want=1;; *) want=0;; esac
	tries=$(debugfs -R 'cat /var/lib/vx/boot' $c.img 2>/dev/null | sed -n 's/^tries = //p')
	debugfs -R 'cat /var/log/voidix/current.log' $c.img > $c.log 2>/dev/null
	case $c in button) line='power button: powering off$';; off) line='desktop shell: powering off (by a click';; stay) line='desktop shell: powering off';;
		restart) line='desktop shell: restarting (by a click';; old) line='desktop shell: restarting';; esac
	if [ "$tries" = $want ] && grep -a -q "vpower\[[0-9]*\]: $line" $c.log; then echo "ok   $c: tries = $tries"; else echo "FAIL $c: tries = $tries, not $want"; bad=1; fi
	echo "     $(cat $c.dbg)"; grep -a -h 'vpower\[[0-9]*\]: \(desktop shell\|power button\)' $c.log | sed 's/^/     /' || :
done
exit $bad
