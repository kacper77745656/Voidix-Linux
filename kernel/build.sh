#!/bin/sh
# Build a Voidix kernel as one EFI file (kernel + initramfs + command line).
#
# Usage: kernel/build.sh DEVICE INITRAMFS_LIST "EXTRA_CMDLINE" OUTPUT.EFI
#   DEVICE          folder name under devices/ (kernel.config, cmdline,
#                   firmware.list are used)
#   INITRAMFS_LIST  gen_init_cpio list file (paths inside it are absolute)
#   EXTRA_CMDLINE   added after kernel/cmdline and devices/DEVICE/cmdline
# Optional environment:
#   KERNEL_EXTRA_FRAGMENT  more config fragments (paths inside the repo, space-separated)
#   KERNEL_VARIANT         name for a separate build folder (e.g. wifitest),
#                          so test kernels don't disturb the normal build
# Building on the machine itself (the installer, install/build-kernel.sh; the same variables are how tools/voidix/boot-file.sh
# builds on the laptop), all optional:
#   DEVICES        folder holding the device folders (default: devices/ in the repo)
#   TOOLS          a folder with bin/, include/ and lib/ put in front of the search paths (default: the cross toolchain's tools/bin)
#   CROSS          the compiler prefix (default: x86_64-voidix-linux-gnu-; empty = the system's own gcc)
#   KERNEL_MARCH   the kernel's own code flags (default: -march=lunarlake -mtune=lunarlake; the installer says -march=native)
# Needs kernel/fetch-firmware.sh DEVICE to have run (for the microcode).
#
# Uses the Voidix cross toolchain from milestone 1.
set -eu

REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-/home/claude/build}
LINUX=linux-7.3.5
DEVICE=$1 LIST=$2 EXTRA=$3 OUT=$4
DEVICES=${DEVICES:-$REPO/devices}
FW=$WORK/firmware/$DEVICE
KSRC=$WORK/kernel-src/$LINUX
KOBJ=$WORK/kernel-obj/$DEVICE${KERNEL_VARIANT:+-$KERNEL_VARIANT}
TARGET=x86_64-voidix-linux-gnu
if [ -n "${TOOLS:-}" ]; then
	export PATH=$TOOLS/bin:$PATH CPATH=$TOOLS/include LIBRARY_PATH=$TOOLS/lib LD_LIBRARY_PATH=$TOOLS/lib
else export PATH=$WORK/sysroot/tools/bin:$PATH; fi

# Reproducibility: fixed time, user and host in the kernel's version string.
export SOURCE_DATE_EPOCH=1760400000 LC_ALL=C TZ=UTC
export KBUILD_BUILD_TIMESTAMP="@1760400000" KBUILD_BUILD_USER=voidix KBUILD_BUILD_HOST=voidix

# Patched source tree, re-made only when the tarball or patches change
# (so small changes rebuild incrementally instead of from scratch).
# (The version is part of the stamp: a new kernel with the same patches must be unpacked and patched afresh. Until 7.3.5
# (2026-11-20) the stamp read a .tar.xz.sig file that never existed, so only the patches counted.)
STAMP=$( (echo "$LINUX"; cat "$REPO"/kernel/patches/*.patch) 2>/dev/null | sha256sum | cut -c1-16)
if [ "$(cat "$WORK/kernel-src/.stamp" 2>/dev/null)" != "$STAMP" ]; then
	rm -rf "$WORK/kernel-src" "$WORK"/kernel-obj/"$DEVICE"*
	mkdir -p "$WORK/kernel-src"
	tar -C "$WORK/kernel-src" -xf "$WORK/sources/$LINUX.tar.xz"
	for p in "$REPO"/kernel/patches/*.patch; do
		[ -e "$p" ] || continue
		echo "== patch $(basename "$p")"
		patch -d "$KSRC" -p1 --quiet < "$p"
	done
	echo "$STAMP" > "$WORK/kernel-src/.stamp"
fi
mkdir -p "$KOBJ"

# Command line: base + device + caller's extra options.
CMDLINE=$(cat "$REPO/kernel/cmdline" "$DEVICES/$DEVICE/cmdline" | grep -v '^#' | tr '\n' ' ')
CMDLINE=$(echo "$CMDLINE $EXTRA" | tr -s ' ' | sed 's/^ //;s/ $//')
# CPU microcode is built into the kernel itself (early loading).
UCODE=$(grep '^ucode ' "$DEVICES/$DEVICE/firmware.list" | cut -d' ' -f2 | tr '\n' ' ' | sed 's/ $//')

# Per-build settings: command line and built-in initramfs.
cat > "$KOBJ/build.frag" <<EOF
CONFIG_CMDLINE="$CMDLINE"
CONFIG_CMDLINE_OVERRIDE=y
CONFIG_INITRAMFS_SOURCE="$LIST"
CONFIG_INITRAMFS_COMPRESSION_ZSTD=y
CONFIG_EXTRA_FIRMWARE="$UCODE"
EOF
# The kernel has EXTRA_FIRMWARE_DIR only when EXTRA_FIRMWARE names a file: with no microcode (a profile whose
# firmware.list has no ucode line, such as the installer's test) it would be dropped and check-config.py would stop.
[ -z "$UCODE" ] || echo "CONFIG_EXTRA_FIRMWARE_DIR=\"$FW\"" >> "$KOBJ/build.frag"
echo "== command line: $CMDLINE"
EXTRA_FRAG=
for f in ${KERNEL_EXTRA_FRAGMENT:-}; do EXTRA_FRAG="$EXTRA_FRAG $REPO/$f"; done
cat "$REPO/kernel/base.config" "$DEVICES/$DEVICE/kernel.config" $EXTRA_FRAG "$KOBJ/build.frag" > "$KOBJ/all.frag"

M="make -C $KSRC O=$KOBJ ARCH=x86_64 CROSS_COMPILE=${CROSS-$TARGET-}"
$M -s KCONFIG_ALLCONFIG="$KOBJ/all.frag" allnoconfig
python3 "$REPO/kernel/check-config.py" "$KOBJ/.config" \
	"$REPO/kernel/base.config" "$DEVICES/$DEVICE/kernel.config" $EXTRA_FRAG "$KOBJ/build.frag"

# Lunar Lake tuning for the kernel's own (non-vector) code.
$M -j"$(nproc)" KCFLAGS="${KERNEL_MARCH:--march=lunarlake -mtune=lunarlake}" bzImage
cp "$KOBJ/arch/x86/boot/bzImage" "$OUT"
echo "== built $OUT ($(stat -c %s "$OUT") bytes)"
