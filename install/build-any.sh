#!/bin/sh
# Build packages for any PC (devices/generic: x86-64 with AVX2) for the installer stick. What the stick does not need rebuilt
# comes from the laptop's own packages: only programs in which the laptop's compiler used instructions other PCs lack.
#   usage: sh install/build-any.sh RECIPE...        (results in $OUT, already built ones are skipped)
set -eu
R=$(cd "$(dirname "$0")/.." && pwd)
W=${LIVEWORK:-/var/tmp/live}
OUT=${OUT:-$W/any}
REPO=${REPO:-$OUT:$W/tools-any:/root/kit/out:${PREV:-/var/tmp/m101.mD00am}/kit/out:${PREV:-/var/tmp/m101.mD00am}/kit/repo:/root/kit/repo:$R/kit-out/m55-work/tools}      # PREV: the newest folder of tools/voidix/stage-kit.sh
JOBS=${JOBS:-$(nproc)}
mkdir -p "$OUT" "$W/tools-any" "$W/build" "$W/cache"
chmod 755 "$W" "$W/build"
for r in "$@"; do
	d=$R/recipes/$r; [ -d "$R/install/recipes/$r" ] && d=$R/install/recipes/$r
	to=$OUT; case $r in rust|bindgen|cbindgen) to=$W/tools-any;; esac
	f=$to/$r-$(sed -n 's/^version *= *//p' "$d/info")-$(sed -n 's/^release *= *//p' "$d/info").vx
	[ -f "$f" ] && { echo "== $r: already built"; continue; }
	for c in /var/cache/vx/*; do [ -f "$c" ] && ! [ -e "$W/cache/$(basename "$c")" ] && ln "$c" "$W/cache/" 2>/dev/null || :; done
	echo "== $r: start $(date +%H:%M:%S)"
	if [ "$r" = gcc ]; then      # the compiler's default processor, too
		rm -rf "$W/recipe-gcc"; mkdir -p "$W/recipe-gcc"; cp "$R/recipes/build-base" "$W/recipe-gcc/"; cp -a "$d" "$W/recipe-gcc/gcc"
		sed -i 's/--with-arch=arrowlake-s --with-tune=arrowlake-s/--with-arch=x86-64-v3 --with-tune=generic/' "$W/recipe-gcc/gcc/build"
		d=$W/recipe-gcc/gcc
	fi
	if [ "$r" = voidix-desktop ]; then      # links against the Mesa for every PC, whose AMD driver needs libelf
		rm -rf "$W/recipe-desktop"; mkdir -p "$W/recipe-desktop/$r"; cp "$R/recipes/build-base" "$W/recipe-desktop/"
		cp "$d/info" "$d/build" "$d/voidix-desktop-$(sed -n 's/^version *= *//p' "$d/info").tar.gz" "$W/recipe-desktop/$r/"
		sed -i '/^build-needs/s/$/ libelf/' "$W/recipe-desktop/$r/info"
		d=$W/recipe-desktop/$r
	fi
	vx build "$d" --cache "$W/cache" --work "$W/build" --flags "$R/devices/generic/build.conf" --jobs "$JOBS" --repo "$REPO" --out "$to" \
		> "$W/build.$r.log" 2>&1 || { tail -20 "$W/build.$r.log"; echo "== $r: FAILED ($W/build.$r.log)"; exit 1; }
	echo "== $r: done $(date +%H:%M:%S)"
done
