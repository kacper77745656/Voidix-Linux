#!/bin/sh
# Mesa for one graphics maker each, from the same recipe as the Mesa for all of them on the stick. install/tailor.sh puts the
# PC's own on the installed system.
#   usage: sh install/build-graphics.sh [intel] [amd] [nvidia]        (results in $W/graphics/MAKER, about 3 minutes each)
set -eu
R=$(cd "$(dirname "$0")/.." && pwd)
W=${LIVEWORK:-/var/tmp/live}
[ $# -gt 0 ] || set -- intel amd nvidia
for v in "$@"; do
	case $v in
	intel) g=iris,crocus,softpipe k=intel ;;
	amd) g=r600,radeonsi,softpipe k=amd ;;
	nvidia) g=nouveau,zink,softpipe k=nouveau ;;
	*) echo "no such maker: $v"; exit 1 ;;
	esac
	T=$W/gfx/$v; rm -rf "$T"; mkdir -p "$T/install/recipes" "$T/recipes" "$W/graphics/$v"
	cp "$R/recipes/build-base" "$T/recipes/"; cp "$R/install/recipes/build-base" "$T/install/recipes/" 2>/dev/null || :
	cp -a "$R/install/recipes/mesa" "$T/install/recipes/"; cp "$R/install/build-any.sh" "$T/install/"; cp -a "$R/devices" "$T/"
	sed -i "s/^meson setup build /GALLIUM=$g VULKAN=$k\\n&/" "$T/install/recipes/mesa/build"
	grep -q "^GALLIUM=$g VULKAN=$k\$" "$T/install/recipes/mesa/build" || { echo "$v: the recipe has changed"; exit 1; }
	# (Intel's video decoder is intel-media-driver, and Mesa has none for its cards)
	[ $v != intel ] || sed -i 's/-Dgallium-va=enabled -Dvideo-codecs=all/-Dgallium-va=disabled/' "$T/install/recipes/mesa/build"
	REPO="$W/any:$W/tools-any:/root/kit/out:${PREV:-/var/tmp/m101.mD00am}/kit/out:${PREV:-/var/tmp/m101.mD00am}/kit/repo:/root/kit/repo:$R/kit-out/m55-work/tools" \
		OUT=$W/graphics/$v sh "$T/install/build-any.sh" mesa
done
ls -la "$W"/graphics/*/
