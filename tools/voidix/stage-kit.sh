#!/bin/sh
# Build a kit and unpack its packages into a private system root. Installs nothing and does not touch /boot.
#   usage: PREV=/var/tmp/m91.XXXXXX sh tools/voidix/stage-kit.sh m92 "voidix-core voidix-desktop" "One or two lines on what is new."
# PREV: the folder an earlier run left. Its package repository, sources and packages that did not change are used again.
# REPO: a folder with the packages to build against, when PREV's own is not there any more (default $PREV/kit/repo).
# PLAIN: a plain build, for the test compositor and test window (default ~/vwork/plain).
# TOOLS: compiler and headers for the build (default kit-out/m55-work/tools). JOBS: 7.
# Raise the versions first (desktop/Makefile with recipes/voidix-desktop/info, core/Makefile). Prints the new folder last:
#   kit/out     the packages      stage       a root with them installed, for tests      bin-layout  the same programs where the
#   apps        the apps for /var/apps
#   *.log       what happened                                                            tests look for them (B=.../bin-layout)
set -eu
NAME=$1 ROUND=$2 NOTE=$3
: "${PREV:?the folder of the kit before this one}" "${PLAIN:=$HOME/vwork/plain}" "${REPO:=$PREV/kit/repo}"
[ -d recipes ] && [ -d "$REPO" ] || { echo "run this from the repo's top folder, with PREV=/var/tmp/mNN.XXXXXX"; exit 1; }
set -- "$REPO"/glibc-*.vx
[ -f "$1" ] || { echo "the packages in $REPO are gone: give another folder with REPO="; exit 1; }
W=$(mktemp -d "/var/tmp/$NAME.XXXXXX")
chmod 755 "$W"                                   # the build sandbox runs as another user
mkdir -p "$W/kit/out" "$W/vx" "$W/cache" "$W/stage"
ln -s "$(readlink -f "$REPO")" "$W/kit/repo"
cp "$PREV"/cache/* "$W/cache/"
export KIT="$W/kit" CACHE="$W/cache" WORK="$W/build" TOOLS="${TOOLS:-$PWD/kit-out/m55-work/tools}" W
fail() { echo "$1: see $W"; tail -5 "$2"; exit 1; }
sh kit/make-kit.sh "$NAME" "$ROUND" "$NOTE" > "$W/make.log" 2>&1 || fail "make-kit.sh failed" "$W/make.log"
(cd kit-out && sha256sum -c SHA256SUMS) || exit 1
sh kit/dry-run.sh "kit-out/build-kit-$NAME.tar" > "$W/dry.log" 2>&1 || fail "dry run failed" "$W/dry.log"
grep 'ROUND OK' "$W/dry.log" || fail "dry run did not finish" "$W/dry.log"
tar -xf "kit-out/build-kit-$NAME.tar" -C "$KIT"
chmod 755 "$W" "$KIT"
cp recipes/build-base "$KIT/recipes/"            # make-kit.sh leaves it out
for r in $ROUND; do                              # a package of the same version and release is not built again
	v=$(sed -n 's/^version *= *//p' "recipes/$r/info") n=$(sed -n 's/^release *= *//p' "recipes/$r/info")
	[ ! -f "$PREV/kit/out/$r-$v-$n.vx" ] || cp "$PREV/kit/out/$r-$v-$n.vx" "$KIT/out/"
done
# shellcheck disable=SC2086
JOBS=${JOBS:-7} sh "$KIT/build-set.sh" $ROUND voidix-release > "$W/kit.log" 2>&1 || fail "the build failed" "$W/kit.log"
vx --root "$W/stage" install --nodeps "$KIT"/out/*.vx > "$W/stage.log" 2>&1 || fail "installing into the stage failed" "$W/stage.log"
vx --root "$W/stage" verify > "$W/verify.log" 2>&1 || fail "vx verify failed" "$W/verify.log"
tail -1 "$W/verify.log"
mkdir -p "$W/bin-layout/desktop/vapps" "$W/bin-layout/desktop/vshell"
for f in "$W"/stage/usr/bin/*; do ln -s "$f" "$W/bin-layout/desktop/vapps/"; done
for f in "$W"/stage/usr/share/voidix/store/*.tzst; do     # the apps that Apps installs, unpacked as in /var/apps
	[ -f "$f" ] || continue
	n=${f##*/} n=${n%-*}
	mkdir -p "$W/apps/$n"; tar --zstd -xf "$f" -C "$W/apps/$n"
	ln -sf "$W/apps/$n"/bin/* "$W/bin-layout/desktop/vapps/"
done
[ ! -f "$W/stage/usr/bin/vshell" ] || ln -s "$W/stage/usr/bin/vshell" "$W/bin-layout/desktop/vshell/"
mkdir -p "$W/bin-layout/desktop/vtestwin"        # the tests' own programs, from the last plain build
for f in hh desktop/vtestwin/vtestwin; do [ ! -f "$PLAIN/$f" ] || ln -s "$PLAIN/$f" "$W/bin-layout/$f"; done
ls "$KIT/out"
echo "$W"
