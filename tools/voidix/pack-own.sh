#!/bin/sh
# Pack the sources of vx, voidix-core, voidix-desktop and voidix-apps for their recipes, with the checksums, as kit/make-kit.sh does.
# For builds without a kit (install/build-any.sh). Usage: sh tools/voidix/pack-own.sh
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd); cd "$R"
make -s -C vx dist; make -s -C core dist; make -s -C desktop dist
v=$(sed -n 's/^VERSION *= *//p' desktop/Makefile)
cp "recipes/voidix-desktop/voidix-desktop-$v.tar.gz" recipes/voidix-apps/
sh store/pack.sh "$R/recipes/voidix-apps/store-catalog.tar.gz"
a=$(sha256sum "recipes/voidix-desktop/voidix-desktop-$v.tar.gz" | cut -d' ' -f1) b=$(sha256sum recipes/voidix-apps/store-catalog.tar.gz | cut -d' ' -f1)
sed -i "s/^sha256 *=.*/sha256      = $a/" recipes/voidix-desktop/info
awk -v a="$a" -v b="$b" '/^sha256 *=/ { n++; $0 = "sha256      = " (n == 1 ? a : b) } { print }' recipes/voidix-apps/info > recipes/voidix-apps/info.new
cat recipes/voidix-apps/info.new > recipes/voidix-apps/info; rm recipes/voidix-apps/info.new
