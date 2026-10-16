#!/bin/sh
# Run the network services bench in QEMU (see init.sh). Starts the test
# servers on the workspace first: tests/net/dot-server.py and chrony (Ubuntu's,
# test only, unpacked in $WORK/nettest/chrony-root).
# Usage: tests/net/bench/run.sh OUTDIR
set -eu
REPO=$(cd "$(dirname "$0")/../../.." && pwd)
WORK=${WORK:-/home/claude/build}
OUT=$1
QEMU=${QEMU:-$WORK/qemu/qemu-11.1.2/build/qemu-system-x86_64}
KERNEL=$WORK/wifitest/kernel/wifitest.efi
GEN=$WORK/kernel-obj/galaxybook5pro-wifitest/usr/gen_init_cpio
DR=$WORK/dev-root
UB=$WORK/wifitest/ubuntu-root
mkdir -p "$OUT"
rm -rf "$OUT/certs"
python3 -I "$REPO/tests/net/dot-server.py" "$OUT/certs" 0 --certs-only
chmod 600 "$OUT/certs/nts.test.key"

"$WORK/bin/dr" 'cd /src/core && make -s net/vdhcp net/vdns net/vtime && cc -O2 -static -o /tmp/runas /src/tests/wifi/bench/runas.c && cc -O2 -o /tmp/resolve /src/tests/net/bench/resolve.c'

LIST=$OUT/initramfs.list
{
	for d in /bin /dev /proc /sys /tmp /run /etc /usr /usr/bin /usr/lib /usr/share /usr/share/zoneinfo /usr/share/zoneinfo/Europe; do
		echo "dir $d 0755 0 0"
	done
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "slink /lib usr/lib 0777 0 0"
	echo "slink /lib64 usr/lib 0777 0 0"
	echo "file /init $REPO/tests/net/bench/init.sh 0755 0 0"
	echo "file /bin/busybox $UB/usr/bin/busybox 0755 0 0"
	echo "file /usr/lib/ld-linux-x86-64.so.2 $DR/usr/lib/ld-linux-x86-64.so.2 0755 0 0"
	echo "file /usr/lib/libc.so.6 $DR/usr/lib/libc.so.6 0755 0 0"
	echo "file /usr/lib/libm.so.6 $DR/usr/lib/libm.so.6 0755 0 0"
	for p in vdhcp vdns vtime; do echo "file /usr/bin/$p $REPO/core/net/$p 0755 0 0"; done
	echo "file /usr/bin/runas $DR/tmp/runas 0755 0 0"
	echo "file /usr/bin/resolve $DR/tmp/resolve 0755 0 0"
	echo "file /etc/test-ca.pem $OUT/certs/ca.pem 0644 0 0"
	echo "file /usr/share/zoneinfo/Europe/London $DR/usr/share/zoneinfo/Europe/London 0644 0 0"
} > "$LIST"
"$GEN" "$LIST" > "$OUT/initramfs.cpio"

# Test servers on the workspace (QEMU's 10.0.2.2 reaches them on 127.0.0.1).
python3 -I "$REPO/tests/net/dot-server.py" "$OUT/certs" 8853 > "$OUT/dot-server.log" 2>&1 &
DOT=$!
cat > "$OUT/chrony.conf" <<CONF
port 11123
bindaddress 127.0.0.1
ntsport 4460
ntsserverkey $OUT/certs/nts.test.key
ntsservercert $OUT/certs/nts.test.pem
ntsdumpdir $OUT
pidfile $OUT/chronyd.pid
driftfile $OUT/drift
local stratum 1
allow all
cmdport 0
user root
CONF
"$WORK/nettest/chrony-root/usr/sbin/chronyd" -x -d -f "$OUT/chrony.conf" > "$OUT/chronyd.log" 2>&1 &
CHR=$!
sleep 2

rm -f "$OUT/serial.log"
timeout 900 "$QEMU" -machine q35 -cpu max -smp 2 -m 1024 -display none -monitor none -no-reboot \
	-netdev user,id=n0 -device virtio-net-pci,netdev=n0 \
	-kernel "$KERNEL" -initrd "$OUT/initramfs.cpio" -serial "file:$OUT/serial.log" || true
kill $DOT $CHR 2>/dev/null || true
grep -a '^RESULT' "$OUT/serial.log" | tr -d '\r' > "$OUT/results.txt" || true
cat "$OUT/results.txt"
grep -q '^RESULT SUMMARY pass=[0-9]* fail=0' "$OUT/results.txt"
