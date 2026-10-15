#!/bin/sh
# Assemble the Voidix daily base system from the pass-2 packages with vx
# (full dependency checks, no --nodeps), then test it inside a chroot.
# Usage: bootstrap/assemble-base.sh [ROOT]
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-/home/claude/build}
FINAL=$WORK/repo/final
ROOT=${1:-$WORK/base-root}
VX=$REPO/vx/vx

# Daily base system (decided 2026-10-15): essentials + nano, procps, curl.
# gmp, mpfr, file and file-libs are pulled in by dependencies (coreutils and
# gawk use gmp/mpfr; util-linux and nano use libmagic from file, which uses libbz2).
BASE="glibc gcc-libs bash coreutils grep sed gawk findutils diffutils tar gzip xz xz-libs
      util-linux util-linux-libs e2fsprogs dosfstools tzdata zstd zstd-libs zlib mbedtls vx
      nano ncurses-libs procps-ng curl curl-libs ca-certificates
      gmp mpfr file file-libs bzip2-libs"

pkgs=
for p in $BASE; do
	f=$(ls -v "$FINAL/$p"-[0-9]*.vx 2>/dev/null | tail -1)
	[ -n "$f" ] || { echo "missing package $p"; exit 1; }
	pkgs="$pkgs $f"
done
rm -rf "$ROOT"
mkdir -p "$ROOT"
# Top-level layout (minimal set, merged /usr).
for d in usr etc var home boot dev proc sys run tmp; do mkdir -p "$ROOT/$d"; done
ln -s usr/bin "$ROOT/bin"; ln -s usr/bin "$ROOT/sbin"; ln -s usr/lib "$ROOT/lib"; ln -s usr/lib "$ROOT/lib64"
chmod 1777 "$ROOT/tmp"
echo "== installing $(echo $BASE | wc -w) packages with dependency checks"
$VX --root "$ROOT" install $pkgs
echo "== installed size: $(du -sh "$ROOT/usr" | cut -f1)"
$VX --root "$ROOT" verify
