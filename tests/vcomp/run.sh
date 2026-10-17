#!/bin/sh
# vcomp bench (milestone 7, step 3): boots the QEMU test kernel with an
# emulated standard VGA card and a USB keyboard and mouse, starts vcomp in
# its test mode, and lets bench.py check the picture and the input.
# Usage: [VCOMP=binary] tests/vcomp/run.sh OUTDIR [WIDTHxHEIGHT [SCALE]]   (default 1440x900, scale 1)
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-/home/claude/build}
OUT=$1 SIZE=${2:-1440x900} SCALE=${3:-1}
QEMU=${QEMU:-$WORK/qemu/qemu-11.1.2/build/qemu-system-x86_64}
KERNEL=${KERNEL:-$WORK/soundtest/soundtest-display.efi}
GEN=$(ls "$WORK"/kernel-obj/*/usr/gen_init_cpio | head -1)
DR=$WORK/dev-root
UB=$WORK/wifitest/ubuntu-root
MON=/tmp/claude-0/vcomp-$$.sock
mkdir -p "$OUT" /tmp/claude-0
rm -f "$OUT/serial.log" "$OUT"/*.png "$OUT"/*.ppm "$MON"

# VCOMP=path tests a finished binary (for example the one from the package);
# otherwise vcomp is built in the dev root with the Voidix flags.
if [ -z "${VCOMP:-}" ]; then
	"$WORK/bin/dr" 'cd /src/desktop && make -s CC=gcc CFLAGS="-O2 -march=lunarlake -pipe -fstack-protector-strong -D_FORTIFY_SOURCE=3 -fcf-protection=full" LDFLAGS="-Wl,-z,relro,-z,now"'
	VCOMP=$REPO/desktop/vcomp/vcomp
fi

echo "$SCALE" > "$OUT/scale"
LIST=$OUT/initramfs.list
{
	for d in /bin /dev /proc /sys /tmp /run /usr /usr/bin /usr/lib /usr/share /usr/share/libinput; do echo "dir $d 0755 0 0"; done
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "slink /lib usr/lib 0777 0 0"
	echo "slink /lib64 usr/lib 0777 0 0"
	echo "file /init $REPO/tests/vcomp/init.sh 0755 0 0"
	echo "file /scale $OUT/scale 0644 0 0"
	echo "file /bin/busybox $UB/usr/bin/busybox 0755 0 0"
	echo "file /usr/bin/vcomp $VCOMP 0755 0 0"
	for l in ld-linux-x86-64.so.2 libc.so.6 libm.so.6 libinput.so.10 libevdev.so.2 libmtdev.so.1 libudev.so.1; do
		echo "file /usr/lib/$l $(readlink -f "$DR/usr/lib/$l") 0755 0 0"
	done
	for q in "$DR"/usr/share/libinput/*.quirks; do echo "file /usr/share/libinput/$(basename "$q") $q 0644 0 0"; done
} > "$LIST"
"$GEN" "$LIST" > "$OUT/initramfs.cpio"

python3 -I "$REPO/tests/vcomp/bench.py" "$OUT/serial.log" "$MON" "$OUT" "$SIZE" "$SCALE" > "$OUT/results.txt" &
DRV=$!
timeout 400 "$QEMU" -machine q35 -cpu max -smp 2 -m 1024 -display none -vga none \
	-device "VGA,edid=on,xres=${SIZE%x*},yres=${SIZE#*x},vgamem_mb=64" \
	-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0 \
	-monitor "unix:$MON,server,nowait" -no-reboot \
	-kernel "$KERNEL" -initrd "$OUT/initramfs.cpio" -append "console=ttyS0" \
	-serial "file:$OUT/serial.log" || true
wait $DRV || true
cat "$OUT/results.txt"
grep -q '^RESULT SUMMARY pass=[0-9]* fail=0' "$OUT/results.txt"
