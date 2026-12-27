#!/bin/sh
# The table of all drivers of a kernel, for an update: a computer whose parts were changed finds out with it which drivers and which
# firmware the new ones need (core/update/parts.py). It belongs to the kernel kit of the same update (kit/make-kernel-kit.sh).
#   usage: sh kit/make-drivers.sh OUT.zst
# MODULES: the drivers of the stick's kernel (lib/modules/VERSION, every driver is a module there). LINUX_SRC: the unpacked sources of the
# same Linux. The firmware comes from the packages in install/firmware-packages. About 10 seconds.
set -eu
R=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:?usage: sh kit/make-drivers.sh OUT.zst}
version=$(sed -n 's/^LINUX=linux-//p' "$R/kernel/build.sh")
MODULES=${MODULES:-$(echo "${LIVEWORK:-/var/tmp/live}"/stick/live/var/lib/vx/generations/1/lib/modules/"$version"*)}
LINUX_SRC=${LINUX_SRC:-/var/tmp/kb/kernel-src/linux-$version}
[ -d "$MODULES" ] || { echo "no drivers of Linux $version: MODULES=FOLDER"; exit 1; }
[ "$(make -s -C "$LINUX_SRC" kernelversion)" = "$version" ] || { echo "$LINUX_SRC is not Linux $version: LINUX_SRC=FOLDER"; exit 1; }
T=$(mktemp "${TMPDIR:-/var/tmp}/drivers.XXXXXX"); trap 'rm -f "$T"' EXIT
python3 "$R/install/driver-table.py" "$MODULES" "$LINUX_SRC" "$R/install/firmware-packages" > "$T"
[ "$(head -1 "$T")" = "kernel	$version" ] || { echo "the table is for another kernel: $(head -1 "$T")"; exit 1; }
for m in amdgpu nouveau i915 xe snd_hda_intel nvme; do grep -q "^module	$m	" "$T" || { echo "$m is missing in the table"; exit 1; }; done
[ "$(grep -c '^package	' "$T")" -ge 8 ] || { echo "firmware packages are missing in the table"; exit 1; }
zstd -q -19 -f "$T" -o "$OUT"
chmod 644 "$OUT"
echo "$OUT: $(($(stat -c %s "$OUT") / 1000)) KB, Linux $version, $(grep -c '^module	' "$T") drivers"
