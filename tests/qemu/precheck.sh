#!/bin/sh
# QEMU pre-check: boot an EFI file the way the laptop does (UEFI firmware,
# from a USB stick's default path), take screenshots, collect what the
# test program saved on the stick.
#
# Usage: tests/qemu/precheck.sh BOOTX64.EFI OUTDIR [SECONDS]
set -eu
EFI=$1 OUT=$2 WAIT=${3:-90}
QEMU=${QEMU:-/home/claude/build/qemu/qemu-11.1.2/build/qemu-system-x86_64}
mkdir -p "$OUT"

# A 64 MB FAT32 "USB stick" holding the EFI file at the default path.
IMG=$OUT/usb.img
rm -f "$IMG"
truncate -s 64M "$IMG"
mkfs.vfat -F 32 -n VOIDIX "$IMG" >/dev/null
mmd -i "$IMG" ::/EFI ::/EFI/BOOT
mcopy -i "$IMG" "$EFI" ::/EFI/BOOT/BOOTX64.EFI
cp /usr/share/OVMF/OVMF_VARS_4M.fd "$OUT/vars.fd"
truncate -s 256M "$OUT/nvme.img"

MON=$OUT/monitor.sock
rm -f "$MON"
"$QEMU" -machine q35 -cpu max -smp 4 -m 2048 \
	-drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
	-drive if=pflash,format=raw,file="$OUT/vars.fd" \
	-device qemu-xhci,id=xhci \
	-drive if=none,id=stick,format=raw,file="$IMG" \
	-device usb-storage,bus=xhci.0,drive=stick,bootindex=1 \
	-drive if=none,id=nv,format=raw,file="$OUT/nvme.img" \
	-device nvme,serial=voidixtest,drive=nv \
	-device usb-kbd,bus=xhci.0 \
	-display none -monitor unix:"$MON",server,nowait \
	-no-reboot &
QPID=$!

mon() { printf '%s\n' "$1" | timeout 5 socat - UNIX-CONNECT:"$MON" >/dev/null 2>&1 || true; }
sleep 3
t=0
while [ $t -lt "$WAIT" ] && kill -0 $QPID 2>/dev/null; do
	sleep 15; t=$((t + 15))
	mon "screendump $OUT/screen-$t.ppm"
done
# Press Enter (the test program then powers off).
mon "sendkey ret"
sleep 10
kill $QPID 2>/dev/null || true
wait $QPID 2>/dev/null || true

for f in "$OUT"/screen-*.ppm; do
	[ -e "$f" ] && python3 -c "from PIL import Image; import sys; Image.open(sys.argv[1]).save(sys.argv[2])" "$f" "${f%.ppm}.png" && rm -f "$f"
done
mcopy -n -i "$IMG" ::/voidix-report/report.txt "$OUT/report.txt" 2>/dev/null && echo "== report saved by the test program: $OUT/report.txt" || echo "== no report on the stick"
mcopy -n -i "$IMG" ::/voidix-report/kernel-log.txt "$OUT/kernel-log.txt" 2>/dev/null || true
