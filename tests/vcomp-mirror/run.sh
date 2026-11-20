#!/bin/sh
# (2026-11-20) The external screen's KMS part on a real 7.3 kernel (see mirrortest.c): a test boot file with VKMS and the test
# program as /init, booted in QEMU; its results come out on the serial port. Takes about 15 minutes the first time (the test
# kernel is built in its own folder, kernel-obj/galaxybook5pro-vkms), then about a minute.
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-/home/claude/build}
OUT=${OUT:-/tmp/claude-0/mirror-test}
mkdir -p "$OUT"
gcc -static -O1 -Wall -Wextra -Wno-missing-field-initializers -I"$REPO/desktop/vcomp" -o "$OUT/init" "$REPO/tests/vcomp-mirror/mirrortest.c" "$REPO/desktop/vcomp/kms.c"
cat > "$OUT/initramfs.list" <<L
dir /dev 0755 0 0
nod /dev/console 0600 0 0 c 5 1
dir /proc 0755 0 0
dir /sys 0755 0 0
file /init $OUT/init 0755 0 0
L
KERNEL_VARIANT=vkms KERNEL_EXTRA_FRAGMENT=tests/vcomp-mirror/vkms.config \
	"$REPO/kernel/build.sh" galaxybook5pro "$OUT/initramfs.list" "console=ttyS0 vkms.create_default_dev=0" "$OUT/BOOTX64.EFI" > "$OUT/kernel-build.log" 2>&1 ||
	{ tail -20 "$OUT/kernel-build.log"; exit 1; }
grep -E "^[0-9]+ requested" "$OUT/kernel-build.log"
rm -f "$OUT/esp.img"; truncate -s 64M "$OUT/esp.img"; mformat -i "$OUT/esp.img" -F ::; mmd -i "$OUT/esp.img" ::/EFI ::/EFI/BOOT
mcopy -i "$OUT/esp.img" "$OUT/BOOTX64.EFI" ::/EFI/BOOT/BOOTX64.EFI
cp /usr/share/OVMF/OVMF_VARS_4M.fd "$OUT/vars.fd"
timeout 300 qemu-system-x86_64 -machine q35 -cpu max -smp 2 -m 1024 \
	-drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd -drive if=pflash,format=raw,file="$OUT/vars.fd" \
	-drive if=none,id=esp,format=raw,file="$OUT/esp.img" -device qemu-xhci,id=xhci -device usb-storage,bus=xhci.0,drive=esp,bootindex=1 \
	-display none -serial file:"$OUT/serial.txt" -no-reboot > "$OUT/qemu.log" 2>&1 || true
grep -a -E "^(ok  |FAIL|note|RESULT|mirror test)" "$OUT/serial.txt" || { echo "no results; the end of the serial output:"; tail -20 "$OUT/serial.txt"; exit 1; }
grep -aq "RESULT pass=[0-9]* fail=0" "$OUT/serial.txt"
