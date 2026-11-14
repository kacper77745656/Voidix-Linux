#!/bin/sh
# Build packages from the kit on Voidix, one after the other, and stop at the
# first failure.  Packages that are already built are skipped.
#   usage: sh /root/kit/build-set.sh RECIPE...
# Results (the .vx files) go to /root/kit/out, logs to /var/tmp/vx-work.NAME.log
# and /var/tmp/vx-work/NAME/build.log.
K=${KIT:-/root/kit}
VX=${VX:-vx}
TOOLS=${TOOLS:-/boot/tools}
CACHE=${CACHE:-/var/cache/vx}
WORK=${WORK:-/var/tmp/vx-work}
JOBS=${JOBS:-8}
OUT=$K/out
if [ "$TOOLS" = /boot/tools ] && ! [ -d /boot/tools ]; then . "$K/boot-part.sh" && boot_part; fi
[ -d "$TOOLS" ] || { echo "cannot find $TOOLS (is the boot partition mounted on /boot?)"; exit 1; }
mkdir -p "$OUT"
for r in "$@"; do
	ver=$(sed -n 's/^version *= *//p' "$K/recipes/$r/info")
	rel=$(sed -n 's/^release *= *//p' "$K/recipes/$r/info")
	if [ -f "$OUT/$r-$ver-$rel.vx" ]; then echo "== $r $ver-$rel: already built"; continue; fi
	echo "== $r $ver-$rel: start $(date +%H:%M:%S)"
	if ! $VX build "$K/recipes/$r" --cache "$CACHE" --work "$WORK" --flags "$K/devices/galaxybook5pro/build.conf" \
		--jobs "$JOBS" --repo "$OUT:$TOOLS:$K/repo" --out "$OUT" > "$WORK.$r.log" 2>&1; then
		tail -15 "$WORK.$r.log"
		echo "== $r: FAILED (full log: $WORK.$r.log and $WORK/$r/build.log)"
		exit 1
	fi
	echo "== $r: done $(date +%H:%M:%S)"
done
echo "== all done"
