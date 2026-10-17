#!/bin/sh
# Run the Wi-Fi test bench in QEMU: test kernel (kernel/wifi-test.config,
# two simulated radios) + an initramfs with our vwifi and wifi programs,
# BusyBox, and Ubuntu's hostapd as the reference access point (test only;
# none of the Ubuntu files ship in Voidix).
#
# Usage: tests/wifi/bench/run.sh OUTDIR
# Needs: the test kernel (see kernel/wifi-test.config) and the unpacked
# Ubuntu packages in $WORK/wifitest/ubuntu-root (hostapd, iw, busybox-static,
# libnl, libssl, libc6).
set -eu
REPO=$(cd "$(dirname "$0")/../../.." && pwd)
WORK=${WORK:-/home/claude/build}
OUT=$1
QEMU=${QEMU:-$WORK/qemu/qemu-11.1.2/build/qemu-system-x86_64}
KERNEL=$WORK/wifitest/kernel/wifitest.efi
# any kernel build tree has the same helper
GEN=$(ls "$WORK"/kernel-obj/*/usr/gen_init_cpio | head -1)
DR=$WORK/dev-root
UB=$WORK/wifitest/ubuntu-root
FW=$WORK/firmware/galaxybook5pro
mkdir -p "$OUT"

# Our programs, built in the Voidix dev root.
"$WORK/bin/dr" 'cd /src/core && make -s wifi/vwifi tools/wifi net/vdhcp && cc -O2 -static -o /tmp/runas /src/tests/wifi/bench/runas.c && cc -O2 -static -o /tmp/ctl /src/tests/wifi/bench/ctl.c'

LIST=$OUT/initramfs.list
UL=usr/lib/x86_64-linux-gnu
{
	for d in /bin /dev /proc /sys /tmp /run /var /var/lib /var/lib/voidix /etc /usr /usr/bin /usr/lib \
		 /usr/lib/firmware /ubuntu /ubuntu/usr /ubuntu/usr/sbin /ubuntu/usr/lib /ubuntu/$UL; do
		echo "dir $d 0755 0 0"
	done
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "slink /lib usr/lib 0777 0 0"
	echo "slink /lib64 usr/lib 0777 0 0"
	echo "file /init $REPO/tests/wifi/bench/init.sh 0755 0 0"
	echo "file /bin/busybox $UB/usr/bin/busybox 0755 0 0"
	echo "file /usr/lib/ld-linux-x86-64.so.2 $DR/usr/lib/ld-linux-x86-64.so.2 0755 0 0"
	echo "file /usr/lib/libc.so.6 $DR/usr/lib/libc.so.6 0755 0 0"
	echo "file /usr/bin/vwifi $REPO/core/wifi/vwifi 0755 0 0"
	echo "file /usr/bin/wifi $REPO/core/tools/wifi 0755 0 0"
	echo "file /usr/bin/vdhcp $REPO/core/net/vdhcp 0755 0 0"
	echo "file /usr/bin/runas $DR/tmp/runas 0755 0 0"
	echo "file /usr/bin/ctl $DR/tmp/ctl 0755 0 0"
	echo "file /usr/lib/firmware/regulatory.db $FW/regulatory.db 0644 0 0"
	echo "file /usr/lib/firmware/regulatory.db.p7s $FW/regulatory.db.p7s 0644 0 0"
	for b in hostapd hostapd_cli iw; do echo "file /ubuntu/usr/sbin/$b $UB/usr/sbin/$b 0755 0 0"; done
	for l in ld-linux-x86-64.so.2 libc.so.6 libm.so.6 libnl-3.so.200 libnl-genl-3.so.200 libnl-route-3.so.200 \
		 libssl.so.3 libcrypto.so.3; do
		echo "file /ubuntu/$UL/$l $(readlink -f "$UB/$UL/$l") 0755 0 0"
	done
} > "$LIST"
"$GEN" "$LIST" > "$OUT/initramfs.cpio"

# Run until the bench powers the machine off (or 20 minutes pass).
rm -f "$OUT/serial.log"
timeout 1200 "$QEMU" -machine q35 -cpu max -smp 2 -m 1024 -display none -monitor none -no-reboot \
	-kernel "$KERNEL" -initrd "$OUT/initramfs.cpio" -serial "file:$OUT/serial.log" || true
grep '^RESULT' "$OUT/serial.log" > "$OUT/results.txt" || true
cat "$OUT/results.txt"
grep -q '^RESULT SUMMARY pass=[0-9]* fail=0' "$OUT/results.txt"
