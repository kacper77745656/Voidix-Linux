#!/bin/sh
# (2026-11-27) Build the laptop's boot file on Voidix (kernel + vunlock + firmware, one EFI file), the way the m20 and m24 boot
# files were made by hand: the repo's kernel/, image/ and devices/ are copied into /var/tmp/kb/repo, its kernel/build.sh gets
# the two Voidix edits (tools from /var/tmp/kb/tools, the system's own gcc: CROSS_COMPILE empty), and image/make-boot-file.sh
# runs with WORK=/var/tmp/kb (kernel source, firmware and the build folder are there; the kernel builds incrementally).
#   usage: sh tools/voidix/boot-file.sh OUT.EFI
# maintainer SSD install: LUKS UUID 00000000-0000-4000-8000-000000000001, boot partition 1234-ABCD, "nvme.max_host_mem_size_mb=0"
# (UUID=, ESP=, EXTRA= override them). vunlock: /var/tmp/kb/vunlock (VUNLOCK= overrides; built with Voidix's own gcc).
# Prints the size and sha256; the kernel log is next to OUT (make-boot-file.sh says where).
set -eu
OUT=${1:?usage: sh tools/voidix/boot-file.sh OUT.EFI}
case $OUT in /*) ;; *) OUT=$(pwd)/$OUT;; esac
R=$(cd "$(dirname "$0")/../.." && pwd)
KB=${KB:-/var/tmp/kb}
: "${UUID:?set UUID for the target}"
: "${ESP:?set ESP for the target}"
EXTRA=${EXTRA-nvme.max_host_mem_size_mb=0}
VUNLOCK=${VUNLOCK:-$KB/vunlock}
[ -d "$KB/kernel-src" ] && [ -d "$KB/tools/bin" ] && [ -f "$VUNLOCK" ] || { echo "needs $KB with kernel-src, tools and vunlock (see BLUEPRINT: kit m20/m24)"; exit 1; }
mkdir -p "$KB/repo"
for d in kernel image devices; do rm -rf "${KB:?}/repo/$d"; cp -a "$R/$d" "$KB/repo/$d"; done
B=$KB/repo/kernel/build.sh
sed -i "s|^export PATH=\$WORK/sysroot/tools/bin:\$PATH\$|export PATH=$KB/tools/bin:\$PATH CPATH=$KB/tools/include LIBRARY_PATH=$KB/tools/lib LD_LIBRARY_PATH=$KB/tools/lib PKG_CONFIG_PATH=$KB/tools/lib/pkgconfig|" "$B"
sed -i 's|CROSS_COMPILE=\$TARGET-"|CROSS_COMPILE="|' "$B"
grep -q "^export PATH=$KB/tools/bin" "$B" && grep -q 'CROSS_COMPILE="$' "$B" || { echo "the two edits to kernel/build.sh did not apply (it changed?)"; exit 1; }
mkdir -p "$(dirname "$OUT")"
WORK=$KB sh "$KB/repo/image/make-boot-file.sh" galaxybook5pro "$UUID" "$VUNLOCK" "$OUT" "$ESP" "$EXTRA"
echo "boot file: $OUT ($(stat -c %s "$OUT") bytes) sha256 $(sha256sum "$OUT" | cut -c1-64)"
