#!/bin/sh
# Run the sound bench in QEMU (see init.sh) on the sound test kernel, with
# alsa-lib and alsa-utils installed from their built packages.
# Usage: tests/sound/bench/run.sh OUTDIR PKGDIR
set -eu
REPO=$(cd "$(dirname "$0")/../../.." && pwd)
WORK=${WORK:-/home/claude/build}
OUT=$1 PKGS=$2
QEMU=${QEMU:-$WORK/qemu/qemu-11.1.2/build/qemu-system-x86_64}
KERNEL=$WORK/soundtest/soundtest.efi
GEN=$WORK/kernel-obj/galaxybook5pro-soundtest/usr/gen_init_cpio
DR=$WORK/dev-root
UB=$WORK/wifitest/ubuntu-root
ROOT=$OUT/root
mkdir -p "$OUT"
rm -rf "$ROOT" && mkdir -p "$ROOT"
"$REPO/vx/vx" --root "$ROOT" install --nodeps "$PKGS"/alsa-lib-*.vx "$PKGS"/alsa-utils-*.vx \
	"$WORK"/repo/final/ncurses-libs-6.6-1.vx > "$OUT/install.log"
"$WORK/bin/dr" 'cd /src/core && make -s sound/vsound'

LIST=$OUT/initramfs.list
{
	for d in /bin /dev /proc /sys /tmp /run /etc /usr /usr/bin /usr/lib; do echo "dir $d 0755 0 0"; done
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "slink /lib usr/lib 0777 0 0"
	echo "slink /lib64 usr/lib 0777 0 0"
	echo "file /init $REPO/tests/sound/bench/init.sh 0755 0 0"
	echo "file /bin/busybox $UB/usr/bin/busybox 0755 0 0"
	for l in ld-linux-x86-64.so.2 libc.so.6 libm.so.6; do echo "file /usr/lib/$l $DR/usr/lib/$l 0755 0 0"; done
	echo "file /usr/bin/vsound $REPO/core/sound/vsound 0755 0 0"
	(cd "$ROOT" && find usr -mindepth 1 | sort) | while read -r f; do
		[ "$f" = usr/bin ] || [ "$f" = usr/lib ] && continue
		if [ -L "$ROOT/$f" ]; then echo "slink /$f $(readlink "$ROOT/$f") 0777 0 0"
		elif [ -d "$ROOT/$f" ]; then echo "dir /$f 0755 0 0"
		else echo "file /$f $ROOT/$f 0755 0 0"; fi
	done
} > "$LIST"
"$GEN" "$LIST" > "$OUT/initramfs.cpio"

rm -f "$OUT/serial.log"
timeout 600 "$QEMU" -machine q35 -cpu max -smp 2 -m 1024 -display none -monitor none -no-reboot \
	-audiodev none,id=snd0 -device ich9-intel-hda -device hda-duplex,audiodev=snd0 \
	-kernel "$KERNEL" -initrd "$OUT/initramfs.cpio" -append "console=ttyS0" \
	-serial "file:$OUT/serial.log" || true
grep -a '^RESULT' "$OUT/serial.log" | tr -d '\r' > "$OUT/results.txt" || true
cat "$OUT/results.txt"
grep -q '^RESULT SUMMARY pass=[0-9]* fail=0' "$OUT/results.txt"
