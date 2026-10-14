#!/bin/sh
# Build a Voidix kernel as one EFI file (kernel + initramfs + command line).
#
# Usage: kernel/build.sh DEVICE INITRAMFS_LIST "CMDLINE" OUTPUT.EFI
#   DEVICE          folder name under devices/ (its kernel.config is used)
#   INITRAMFS_LIST  gen_init_cpio list file (paths inside it are absolute)
#   CMDLINE         kernel command line, fixed into the file
#
# Uses the Voidix cross toolchain from milestone 1.
set -eu

REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-/home/claude/build}
LINUX=linux-7.2.10
DEVICE=$1 LIST=$2 CMDLINE=$3 OUT=$4
KSRC=$WORK/kernel-src/$LINUX
KOBJ=$WORK/kernel-obj/$DEVICE
TARGET=x86_64-voidix-linux-gnu
export PATH=$WORK/sysroot/tools/bin:$PATH

# Reproducibility: fixed time, user and host in the kernel's version string.
export SOURCE_DATE_EPOCH=1760400000 LC_ALL=C TZ=UTC
export KBUILD_BUILD_TIMESTAMP="@1760400000" KBUILD_BUILD_USER=voidix KBUILD_BUILD_HOST=voidix

# Fresh, patched source tree (the extracted tarball is never edited).
rm -rf "$WORK/kernel-src"
mkdir -p "$WORK/kernel-src" "$KOBJ"
tar -C "$WORK/kernel-src" -xf "$WORK/sources/$LINUX.tar.xz"
for p in "$REPO"/kernel/patches/*.patch; do
	[ -e "$p" ] || continue
	echo "== patch $(basename "$p")"
	patch -d "$KSRC" -p1 --quiet < "$p"
done

# Per-build settings: command line and built-in initramfs.
cat > "$KOBJ/build.frag" <<EOF
CONFIG_CMDLINE="$CMDLINE"
CONFIG_CMDLINE_OVERRIDE=y
CONFIG_INITRAMFS_SOURCE="$LIST"
CONFIG_INITRAMFS_COMPRESSION_ZSTD=y
EOF
cat "$REPO/kernel/base.config" "$REPO/devices/$DEVICE/kernel.config" "$KOBJ/build.frag" > "$KOBJ/all.frag"

M="make -C $KSRC O=$KOBJ ARCH=x86_64 CROSS_COMPILE=$TARGET-"
$M -s KCONFIG_ALLCONFIG="$KOBJ/all.frag" allnoconfig
python3 "$REPO/kernel/check-config.py" "$KOBJ/.config" \
	"$REPO/kernel/base.config" "$REPO/devices/$DEVICE/kernel.config" "$KOBJ/build.frag"

# Lunar Lake tuning for the kernel's own (non-vector) code.
$M -j"$(nproc)" KCFLAGS="-march=lunarlake -mtune=lunarlake" bzImage
cp "$KOBJ/arch/x86/boot/bzImage" "$OUT"
echo "== built $OUT ($(stat -c %s "$OUT") bytes)"
