#!/bin/sh
# Like rb.sh, but PATH holds only the tools of a Voidix build root (build-base) plus the recipe's own build-needs/build-tools.
# Usage: rb-strict.sh RECIPE [SOURCE-FILE]
set -e
R=/home/claude/voidix-linux/recipes/$1
X=/home/claude/build/xstage
W=/home/claude/build/rbwork/$1
SRCF=${2:-/tmp/claude-0/xw/$(basename "$(sed -n 's/^source *= *//p' $R/info | head -1)")}
T=/tmp/claude-0/vxpath-$1; rm -rf $T; cp -a /tmp/claude-0/vxpath $T
for t in $(sed -n 's/^build-\(needs\|tools\) *= *//p' $R/info); do
	case $t in
	cmake) ln -sf /tmp/claude-0/pycmake/cmake/data/bin/cmake $T/cmake ;;
	ninja|nasm|perl|gperf) ln -sf /usr/bin/$t $T/$t ;;
	meson) ln -sf /usr/local/bin/meson $T/meson ;;
	python) ln -sf /usr/local/bin/python3 $T/python3; ln -sf /usr/local/bin/python3 $T/python ;;
	esac
done
rm -rf $W; mkdir -p $W/src $W/dest $X
tar -C $W/src -xf "$SRCF"
cd $W/src/*/
export DEST=$W/dest JOBS=2 VX_HOST= CFLAGS="-O2" CXXFLAGS="-O2"
export PKG_CONFIG_PATH=$X/usr/lib/pkgconfig:$X/usr/share/pkgconfig:/home/claude/build/host/lib/x86_64-linux-gnu/pkgconfig
export LIBRARY_PATH=$X/usr/lib:/home/claude/build/host/lib LD_LIBRARY_PATH=$X/usr/lib:/home/claude/build/host/lib/x86_64-linux-gnu CPATH=$X/usr/include
export PATH=$T
sh -e $R/build > $W/build.log 2>&1 || { tail -25 $W/build.log; exit 1; }
for pc in $(find $W/dest/usr -name '*.pc'); do :; done
echo "built (strict) $1: $(find $W/dest -type f | wc -l) files"
