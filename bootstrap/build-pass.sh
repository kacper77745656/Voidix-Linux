#!/bin/sh
# Build the Voidix base system in two passes (decided 2026-10-15).
#   pass 1: temporary tools, cross-compiled in vx bootstrap mode
#   pass 2: final packages, built in vx normal mode (only Voidix packages
#           in the build root: finished pass-2 packages first, temporary
#           tools only where nothing final exists yet)
# Usage: bootstrap/build-pass.sh 1|2 [package...]
# Packages already built (same version) are skipped, so it can resume.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-/home/claude/build}
VX=$REPO/vx/vx
PASS=$1; shift
TEMP=$WORK/repo/temporary
FINAL=$WORK/repo/final
COMMON="--cache $WORK/vx-cache --work $WORK/vx-work --flags $REPO/devices/galaxybook5pro/build.conf --jobs $(nproc)"

PASS1="linux-headers pkgconf glibc binutils gcc m4 ncurses bash coreutils diffutils file findutils gmp mpfr gawk grep gzip make patch sed tar xz bzip2"
# Pass 2 rebuilds the basic tools first: the cross-built temporary gawk
# produced broken output for GCC's option scripts (2026-10-15), so nothing
# important is built with temporary tools that have a native replacement.
PASS2="linux-headers gmp mpfr gawk m4 ncurses bash coreutils diffutils file findutils grep gzip make patch sed tar xz bzip2 bison perl zlib python glibc binutils gcc readline zstd cmake mbedtls ca-certificates curl nano pkgconf procps-ng util-linux e2fsprogs dosfstools tzdata vx ninja meson libffi expat libwayland libevdev mtdev libudev-zero libinput freetype harfbuzz inter-font"

if [ "$PASS" = 1 ]; then LIST=${*:-$PASS1}; OUT=$TEMP; MODE="--bootstrap $WORK/sysroot --repo $TEMP"
else LIST=${*:-$PASS2}; OUT=$FINAL; MODE="--repo $FINAL:$TEMP"; fi
mkdir -p "$OUT"
# vx's own source archive (the recipe names it), made from vx/ when it is missing.
[ -f "$REPO/recipes/vx/$(sed -n 's/^source *= *//p' "$REPO/recipes/vx/info")" ] || make -s -C "$REPO/vx" dist

for p in $LIST; do
	ver=$(sed -n 's/^version *= *//p' "$REPO/recipes/$p/info")
	rel=$(sed -n 's/^release *= *//p' "$REPO/recipes/$p/info")
	if [ -f "$OUT/$p-$ver-$rel.vx" ]; then echo "== $p $ver-$rel: already built"; continue; fi
	echo "== $p $ver-$rel: start $(date -u +%H:%M:%S)"
	$VX build "$REPO/recipes/$p" $COMMON $MODE --out "$OUT"
	echo "== $p: done $(date -u +%H:%M:%S)"
done
echo "== pass $PASS complete"
