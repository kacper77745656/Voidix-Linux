#!/bin/sh
# Build the Voidix boot file: one EFI program with the kernel, vunlock as
# /init, the device's firmware, and a command line naming the disk.
# Usage: image/make-boot-file.sh DEVICE LUKS_UUID VUNLOCK OUT.EFI [ESP_VOLUME_ID [EXTRA_KERNEL_OPTIONS]]
# ESP_VOLUME_ID (e.g. 7D1D-0A13): the FAT volume id of the system's boot partition, put on the command line as
# voidix.esp= so the kit scripts can find it (kit/boot-part.sh); without it they use the stick's /dev/sda1.
# EXTRA_KERNEL_OPTIONS: added to the command line as they are. the SSD install (2026-11-14) uses
# "nvme.max_host_mem_size_mb=0": the laptop's Windows SSD (Samsung, no memory of its own) borrowed 64 MiB of RAM from Voidix
# (its "host memory buffer") although Voidix never uses that drive; the Micron SSD Voidix runs on borrows none, so nothing
# else changes. On a machine whose Voidix SSD does borrow memory this option would make that SSD slower: leave it out there.
# VUNLOCK must come from Voidix's own GCC (the voidix-core package, or core/ built in a root with the gcc package),
# never from the first-stage cross compiler (toolchain/bootstrap.sh): its libgcc has no unwinder for static-pie, so
# vunlock crashes when Argon2's threads end (the m10a boot file, 2026-11-13). Test every boot file by unlocking a disk:
# tests/qemu/make-unlock-disk.sh and tests/qemu/unlock-test.py.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-/home/claude/build}
DEVICE=$1 UUID=$2 VUNLOCK=$3 OUT=$4 ESP=${5:-} EXTRA=${6:-}
STAGE=$(dirname "$OUT")/initramfs
rm -rf "${STAGE:?}"
mkdir -p "$STAGE"
cp "$VUNLOCK" "$STAGE/init"
FW=$WORK/firmware/$DEVICE
LIST=$STAGE/initramfs.list
{
	echo "dir /dev 0755 0 0"
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "dir /proc 0755 0 0"
	echo "dir /sys 0755 0 0"
	echo "dir /sysroot 0755 0 0"
	echo "dir /usr 0755 0 0"
	echo "dir /usr/lib 0755 0 0"
	echo "slink /lib usr/lib 0777 0 0"
	echo "file /init $STAGE/init 0755 0 0"
	echo "dir /usr/lib/firmware 0755 0 0"
	(cd "$FW" && find . -mindepth 1 ! -path './intel-ucode*' ! -path './amd-ucode*' | sort) | while read -r f; do
		f=${f#./}
		if [ -L "$FW/$f" ]; then echo "slink /usr/lib/firmware/$f $(readlink "$FW/$f") 0777 0 0"
		elif [ -d "$FW/$f" ]; then echo "dir /usr/lib/firmware/$f 0755 0 0"
		else echo "file /usr/lib/firmware/$f $FW/$f 0644 0 0"; fi
	done
} > "$LIST"
# driver_async_probe=xe (ASYNC= changes it, empty for none; the installer sets none): other drivers start while the GPU driver loads its
# firmware. (The kernel still waits for all of them before running /init.)
LOG=$(dirname "$OUT")/kernel-build.log
"$REPO/kernel/build.sh" "$DEVICE" "$LIST" "voidix.disk=$UUID${ESP:+ voidix.esp=$ESP} ${ASYNC-driver_async_probe=xe}${EXTRA:+ $EXTRA}" "$OUT" > "$LOG" 2>&1 ||
	{ tail -20 "$LOG"; exit 1; }
grep -E "^[0-9]+ requested|^== built" "$LOG"
