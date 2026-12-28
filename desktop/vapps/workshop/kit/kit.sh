#!/bin/sh
# Builds the private package of Workshop from the last commit and unpacks it into a private root. Installs nothing.
#   usage: PREV=/var/tmp/m108.XXXXXX sh desktop/vapps/workshop/kit/kit.sh 0.1      (PREV: the folder of the last Voidix kit, for its package repository)
# Prints the package and the private root last. Installing it: vx install PACKAGE (used from the next restart), and the line
# "workshop" in /etc/voidix/background, so that the team keeps working while the window is minimised.
set -eu
cd "$(dirname "$0")/../../../.."
V=$1; : "${PREV:?the folder of the last Voidix kit}" "${TOOLS:=$HOME/Voidix-Linux/kit-out/m55-work/tools}"
[ -z "$(git status --porcelain)" ] || { echo "commit the changes first"; exit 1; }
W=$(mktemp -d /var/tmp/workshop.XXXXXX)
chmod 755 "$W"                                   # the build sandbox runs as another user
mkdir -p "$W/kit/out" "$W/kit/recipes/workshop" "$W/cache" "$W/stage" "$W/src/workshop-$V"
git archive HEAD desktop/Makefile desktop/protocol desktop/apps desktop/vapps desktop/vkit desktop/vcomp desktop/vshell core/lib core/vterm core/vaudio | tar -x -C "$W/src/workshop-$V"
tar --sort=name --mtime="@$(git log -1 --format=%ct)" --owner=0 --group=0 --numeric-owner -C "$W/src" -cf - "workshop-$V" | gzip -n > "$W/kit/recipes/workshop/workshop-$V.tar.gz"
sum=$(sha256sum "$W/kit/recipes/workshop/workshop-$V.tar.gz" | cut -d' ' -f1)
sed "s/@VERSION@/$V/; s/@SHA256@/$sum/" desktop/vapps/workshop/kit/info > "$W/kit/recipes/workshop/info"
cp desktop/vapps/workshop/kit/build "$W/kit/recipes/workshop/"
cp -r recipes/build-base "$W/kit/recipes/"
cp -r devices "$W/kit/"
ln -s "$(readlink -f "$PREV/kit/repo")" "$W/kit/repo"
KIT=$W/kit CACHE=$W/cache WORK=$W/build TOOLS=$TOOLS JOBS=${JOBS:-6} sh kit/build-set.sh workshop
vx --root "$W/stage" install --nodeps "$W/kit/out/"*.vx
vx --root "$W/stage" verify
ls "$W"/kit/out/*.vx; echo "$W/stage"
