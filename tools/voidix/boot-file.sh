#!/bin/sh
# Build the reference EFI image with the native compiler and the prepared kernel tree in KB.
#   usage: sh tools/voidix/boot-file.sh OUT.EFI
# UUID and ESP must match the target volumes. EXTRA overrides the NVMe options.
# VUNLOCK defaults to the running system's (an old copy in KB took the m55 unlock screen away again in m73).
# Prints the size and sha256; the kernel log is next to OUT (make-boot-file.sh says where).
set -eu
OUT=${1:?usage: sh tools/voidix/boot-file.sh OUT.EFI}
case $OUT in /*) ;; *) OUT=$(pwd)/$OUT;; esac
R=$(cd "$(dirname "$0")/../.." && pwd)
KB=${KB:-/var/tmp/kb}
: "${UUID:?set the target LUKS UUID}"
: "${ESP:?set the target FAT volume ID}"
EXTRA=${EXTRA-nvme.max_host_mem_size_mb=0}
VUNLOCK=${VUNLOCK:-/usr/lib/voidix/vunlock}
[ -d "$KB/kernel-src" ] && [ -d "$KB/tools/bin" ] && [ -f "$VUNLOCK" ] || { echo "needs $KB with kernel-src and tools, and $VUNLOCK"; exit 1; }
mkdir -p "$KB/repo"
for d in kernel image devices; do rm -rf "${KB:?}/repo/$d"; cp -a "$R/$d" "$KB/repo/$d"; done
mkdir -p "$(dirname "$OUT")"
# kernel/build.sh: tools from $KB/tools, the system's own gcc (CROSS empty); the variables are described at its top
TOOLS=$KB/tools CROSS= WORK=$KB sh "$KB/repo/image/make-boot-file.sh" galaxybook5pro "$UUID" "$VUNLOCK" "$OUT" "$ESP" "$EXTRA"
echo "boot file: $OUT ($(stat -c %s "$OUT") bytes) sha256 $(sha256sum "$OUT" | cut -c1-64)"
