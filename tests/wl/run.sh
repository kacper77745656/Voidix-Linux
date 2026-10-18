#!/bin/sh
# Wayland server and window-management bench (milestone 7, steps 4 and 5): boots the QEMU test kernel with
# an emulated standard VGA card and a USB keyboard and mouse, starts vcomp
# with the test client wltest in the image, and lets bench.py start clients,
# move the mouse, press keys and check screenshots and what the clients saw.
# Usage: [VCOMP=binary] [VSHELL=binary] [FONTS=dir] [BENCH=script] [ANIMMS=n] tests/wl/run.sh OUTDIR [WIDTHxHEIGHT [SCALE]]   (default 1440x900, scale 1)
# BENCH is the script in tests/wl that does the testing (default bench.py); ANIMMS is the length of vcomp's animations
# in milliseconds (default 0: everything instant, which the position and picture checks of bench.py rely on).
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-/home/claude/build}
OUT=$1 SIZE=${2:-1440x900} SCALE=${3:-1}
QEMU=${QEMU:-$WORK/qemu/qemu-11.1.2/build/qemu-system-x86_64}
KERNEL=${KERNEL:-$WORK/soundtest/soundtest-display.efi}
GEN=$(ls "$WORK"/kernel-obj/*/usr/gen_init_cpio | head -1)
DR=$WORK/dev-root
# The title-bar font: the files from the inter-font package, unpacked here on first use.
FONTS=${FONTS:-$WORK/inter-root/usr/share/fonts/inter}
if [ ! -f "$FONTS/Inter-SemiBold.ttf" ]; then
	mkdir -p "$WORK/inter-root"
	"$REPO/vx/vx" --root "$WORK/inter-root" install --nodeps "$WORK"/repo/final/inter-font-*.vx
fi
UB=$WORK/wifitest/ubuntu-root
MON=/tmp/claude-0/wl-$$.sock
CTL=/tmp/claude-0/wlctl-$$.sock
QMP=/tmp/claude-0/wlqmp-$$.sock
mkdir -p "$OUT" /tmp/claude-0
rm -f "$OUT/serial.log" "$OUT"/*.png "$OUT"/*.ppm "$MON" "$CTL" "$QMP"

FLAGS='-O2 -march=lunarlake -pipe -fstack-protector-strong -D_FORTIFY_SOURCE=3 -fcf-protection=full'
# VCOMP=path tests a finished binary (for example the one from the package);
# otherwise vcomp is built in the dev root with the Voidix flags. The test client is always built here.
if [ -z "${VCOMP:-}" ]; then
	"$WORK/bin/dr" "cd /src/desktop && make -s CC=gcc CFLAGS='$FLAGS' LDFLAGS='-Wl,-z,relro,-z,now'"
	VCOMP=$REPO/desktop/vcomp/vcomp
fi
"$WORK/bin/dr" "cd /src/tests/wl && mkdir -p build && gcc $FLAGS -Wall -Wextra -Wno-unused-result -std=gnu11 -o build/fakesrv fakesrv.c" || exit 1
"$WORK/bin/dr" "mkdir -p /src/tests/wl/build && cd /src/tests/wl/build && wayland-scanner client-header /src/desktop/protocol/xdg-shell.xml xdg-shell-client-protocol.h && wayland-scanner private-code /src/desktop/protocol/xdg-shell.xml xdg-shell-protocol.c && wayland-scanner client-header /src/desktop/protocol/xdg-decoration-unstable-v1.xml xdg-decoration-unstable-v1-client-protocol.h && wayland-scanner private-code /src/desktop/protocol/xdg-decoration-unstable-v1.xml xdg-decoration-protocol.c && gcc $FLAGS -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-result -std=gnu11 -I. -o wltest /src/tests/wl/wltest.c xdg-shell-protocol.c xdg-decoration-protocol.c -lwayland-client -Wl,-z,relro,-z,now && wayland-scanner client-header /src/desktop/protocol/voidix-shell-v1.xml voidix-shell-v1-client-protocol.h && wayland-scanner private-code /src/desktop/protocol/voidix-shell-v1.xml voidix-shell-protocol.c && gcc $FLAGS -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-result -std=gnu11 -I. -o shelltest /src/tests/wl/shelltest.c voidix-shell-protocol.c -lwayland-client -Wl,-z,relro,-z,now"

echo "$SCALE" > "$OUT/scale"
echo "${ANIMMS:-0}" > "$OUT/animms"
LIST=$OUT/initramfs.list
{
	for d in /bin /dev /proc /sys /tmp /run /usr /usr/bin /usr/lib /usr/share /usr/share/libinput /usr/share/fonts /usr/share/fonts/inter /usr/share/apps /usr/share/icons /var /var/lib; do echo "dir $d 0755 0 0"; done
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "slink /lib usr/lib 0777 0 0"
	echo "slink /lib64 usr/lib 0777 0 0"
	echo "file /init $REPO/tests/wl/init.sh 0755 0 0"
	echo "file /scale $OUT/scale 0644 0 0"
	echo "file /animms $OUT/animms 0644 0 0"
	echo "file /bin/busybox $UB/usr/bin/busybox 0755 0 0"
	echo "file /usr/bin/vcomp $VCOMP 0755 0 0"
	echo "file /usr/bin/wltest $REPO/tests/wl/build/wltest 0755 0 0"
	echo "file /usr/bin/shelltest $REPO/tests/wl/build/shelltest 0755 0 0"
	echo "file /usr/bin/fakesrv $REPO/tests/wl/build/fakesrv 0755 0 0"
	[ -x "${VSHELL:-$REPO/desktop/vshell/vshell}" ] && echo "file /usr/bin/vshell ${VSHELL:-$REPO/desktop/vshell/vshell} 0755 0 0"
	for f in "$REPO"/tests/wl/vshell-data/apps/*.app; do echo "file /usr/share/apps/$(basename "$f") $f 0644 0 0"; done
	for f in "$REPO"/tests/wl/vshell-data/icons/*.png; do echo "file /usr/share/icons/$(basename "$f") $f 0644 0 0"; done
	for l in ld-linux-x86-64.so.2 libc.so.6 libm.so.6 libinput.so.10 libevdev.so.2 libmtdev.so.1 libudev.so.1 libffi.so.8 libwayland-server.so.0 libwayland-client.so.0 libfreetype.so.6 libharfbuzz.so.0 libz.so.1 libbz2.so.1.0; do
		echo "file /usr/lib/$l $(readlink -f "$DR/usr/lib/$l") 0755 0 0"
	done
	for f in Inter-Regular.ttf Inter-SemiBold.ttf; do echo "file /usr/share/fonts/inter/$f $FONTS/$f 0644 0 0"; done
	for q in "$DR"/usr/share/libinput/*.quirks; do echo "file /usr/share/libinput/$(basename "$q") $q 0644 0 0"; done
} > "$LIST"
"$GEN" "$LIST" > "$OUT/initramfs.cpio"

python3 -I "$REPO/tests/wl/${BENCH:-bench.py}" "$OUT/serial.log" "$MON" "$CTL" "$OUT" "$SIZE" "$SCALE" "$QMP" > "$OUT/results.txt" &
DRV=$!
timeout 2400 "$QEMU" -machine q35 -cpu max -smp 2 -m 1024 -display none -vga none \
	-device "VGA,edid=on,xres=${SIZE%x*},yres=${SIZE#*x},vgamem_mb=64" \
	-device qemu-xhci,id=xhci -device usb-kbd,bus=xhci.0 -device usb-mouse,bus=xhci.0 \
	-monitor "unix:$MON,server,nowait" -qmp "unix:$QMP,server,nowait" -no-reboot \
	-chardev "socket,id=ctl,path=$CTL,server=on,wait=off" \
	-kernel "$KERNEL" -initrd "$OUT/initramfs.cpio" -append "console=ttyS0" \
	-serial "file:$OUT/serial.log" -serial chardev:ctl || true
wait $DRV || true
cat "$OUT/results.txt"
grep -q '^RESULT SUMMARY pass=[0-9]* fail=0' "$OUT/results.txt"
