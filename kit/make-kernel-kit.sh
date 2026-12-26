#!/bin/sh
# The kernel kit of an update: everything but Linux itself that a computer needs to build its own new kernel (install/update-kernel.sh).
#   usage: sh kit/make-kernel-kit.sh OUT.tar.zst
# Inside: repo/ (this repository's install, kernel, image and devices folders), tools/ (flex, bison, bc ... for any PC) and firmware/
# (the updates of all processors: a computer takes its own). TOOLS and FIRMWARE: where the last two are; the defaults are what
# install/make-stick.sh uses. Make one only when the kernel, its settings or its first program (vunlock) changed.
set -eu
R=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:?usage: sh kit/make-kernel-kit.sh OUT.tar.zst}
W=${LIVEWORK:-/var/tmp/live}
TOOLS=${TOOLS:-$W/stick/kit/tools} FIRMWARE=${FIRMWARE:-$W/firmware}
[ -x "$TOOLS/bin/flex" ] && [ -x "$TOOLS/bin/bc" ] || { echo "no tools in $TOOLS"; exit 1; }
[ -d "$FIRMWARE/amd-ucode" ] && [ -d "$FIRMWARE/intel-ucode" ] || { echo "no processor updates in $FIRMWARE"; exit 1; }
K=$(mktemp -d "$W/kernel-kit.XXXXXX"); trap 'rm -rf "${K:?}"' EXIT
chmod 755 "$K"; mkdir -p "$K/repo" "$K/firmware"
for d in install kernel image devices; do
	(cd "$R" && git ls-files -z --cached --others --exclude-standard "$d") | (cd "$R" && tar --null -T - -cf -) | tar -C "$K/repo" -xf -
done
rm -rf "$K/repo/install/recipes"
cp -a "$TOOLS" "$K/tools"
cp -a "$FIRMWARE/amd-ucode" "$FIRMWARE/intel-ucode" "$K/firmware/"
[ -s "$K/repo/install/update-kernel.sh" ] && [ -s "$K/repo/install/cool.sh" ] || { echo "the scripts are missing"; exit 1; }
tar -C "$K" --sort=name --mtime=@1760400000 --owner=0 --group=0 --numeric-owner -cf - repo tools firmware | zstd -q -19 -T4 -f -o "$OUT"
echo "$OUT: $(($(stat -c %s "$OUT") / 1000000)) MB, $(sed -n 's/^LINUX=//p' "$R/kernel/build.sh")"
