#!/bin/sh
# Milestone 2 test kernel: the Galaxy Book5 Pro kernel with hwreport as
# init and the laptop's firmware in the built-in initramfs.
# Output: $WORK/out/BOOTX64.EFI
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-/home/claude/build}
FW=$WORK/firmware/galaxybook5pro
T=$WORK/sysroot/tools/bin/x86_64-voidix-linux-gnu
STAGE=$WORK/hwreport
mkdir -p "$STAGE" "$WORK/out"

# The test program, built like every Voidix program (Lunar Lake, hardened).
$T-gcc -O2 -march=lunarlake -mtune=lunarlake -fstack-protector-strong \
	-D_FORTIFY_SOURCE=3 -fcf-protection=full -static-pie \
	-ffile-prefix-map="$REPO"=/voidix \
	-o "$STAGE/init" "$REPO/tests/hwreport/hwreport.c"
$T-strip "$STAGE/init"

# Initramfs contents (gen_init_cpio list format).
L=$STAGE/initramfs.list
{
	echo "dir /dev 0755 0 0"
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "dir /proc 0755 0 0"
	echo "dir /sys 0755 0 0"
	echo "dir /mnt 0755 0 0"
	echo "dir /usr 0755 0 0"
	echo "dir /usr/lib 0755 0 0"
	echo "slink /lib usr/lib 0777 0 0"
	echo "file /init $STAGE/init 0755 0 0"
	echo "dir /usr/lib/firmware 0755 0 0"
	(cd "$FW" && find . -mindepth 1 ! -path './intel-ucode*' | sort) | while read -r f; do
		f=${f#./}
		if [ -L "$FW/$f" ]; then echo "slink /usr/lib/firmware/$f $(readlink "$FW/$f") 0777 0 0"
		elif [ -d "$FW/$f" ]; then echo "dir /usr/lib/firmware/$f 0755 0 0"
		else echo "file /usr/lib/firmware/$f $FW/$f 0644 0 0"; fi
	done
} > "$L"

# driver_async_probe=xe: experiment, lets other drivers start while the
# GPU driver initializes (it held up boot by about 6 s in the first test).
"$REPO/kernel/build.sh" galaxybook5pro "$L" "console=tty0 loglevel=4 driver_async_probe=xe" "$WORK/out/BOOTX64.EFI"
