#!/bin/sh
# Display bench (milestone 7, step 2): boots the QEMU test kernel with an
# emulated standard VGA card (real display driver, any resolution), a USB
# keyboard and a USB mouse. A test program draws a known pattern with raw
# DRM calls (no libdrm); bench.py takes a screenshot and compares it, then
# sends mouse movements and keys and checks what the guest received.
# Usage: tests/display/run.sh OUTDIR [WIDTHxHEIGHT]    (default 1440x900)
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-/home/claude/build}
OUT=$1 SIZE=${2:-1440x900}
QEMU=${QEMU:-$WORK/qemu/qemu-11.1.2/build/qemu-system-x86_64}
KERNEL=${KERNEL:-$WORK/soundtest/soundtest-display.efi}
GEN=$(ls "$WORK"/kernel-obj/*/usr/gen_init_cpio | head -1)
DR=$WORK/dev-root
UB=$WORK/wifitest/ubuntu-root
MON=/tmp/claude-0/disp-$$.sock
mkdir -p "$OUT" /tmp/claude-0
rm -f "$OUT/serial.log" "$OUT"/screen.* "$OUT/diff.png" "$MON"

# The test program is built in the dev root with the Voidix flags.
"$WORK/bin/dr" 'cd /src/tests/display && gcc -O2 -march=lunarlake -fstack-protector-strong -D_FORTIFY_SOURCE=3 -fcf-protection=full -Wl,-z,relro,-z,now -Wall -Wextra -std=gnu11 -o /tmp/drm-test drm-test.c'

echo "$SIZE" > "$OUT/size"
LIST=$OUT/initramfs.list
{
	for d in /bin /dev /proc /sys /tmp /usr /usr/bin /usr/lib; do echo "dir $d 0755 0 0"; done
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "slink /lib usr/lib 0777 0 0"
	echo "slink /lib64 usr/lib 0777 0 0"
	echo "file /init $REPO/tests/display/init.sh 0755 0 0"
	echo "file /size $OUT/size 0644 0 0"
	echo "file /bin/busybox $UB/usr/bin/busybox 0755 0 0"
	for l in ld-linux-x86-64.so.2 libc.so.6; do echo "file /usr/lib/$l $DR/usr/lib/$l 0755 0 0"; done
	echo "file /usr/bin/drm-test $DR/tmp/drm-test 0755 0 0"
} > "$LIST"
"$GEN" "$LIST" > "$OUT/initramfs.cpio"

python3 -I "$REPO/tests/display/bench.py" "$OUT/serial.log" "$MON" "$OUT" "$SIZE" > "$OUT/results.txt" &
DRV=$!
# vgamem_mb: the card's video memory, enough for a 2880 x 1800 screen.
timeout 400 "$QEMU" -machine q35 -cpu max -smp 2 -m 1024 -display none -vga none \
	-device "VGA,edid=on,xres=${SIZE%x*},yres=${SIZE#*x},vgamem_mb=64" \
	-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0 \
	-monitor "unix:$MON,server,nowait" -no-reboot \
	-kernel "$KERNEL" -initrd "$OUT/initramfs.cpio" -append "console=ttyS0" \
	-serial "file:$OUT/serial.log" || true
wait $DRV || true
cat "$OUT/results.txt"
grep -q '^RESULT SUMMARY pass=[0-9]* fail=0' "$OUT/results.txt"
