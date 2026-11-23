#!/bin/sh
# Trial-build a recipe's build script on the workspace (outside vx, with the host's libraries) and put the result into a
# staging prefix that later trial builds find through pkg-config. Usage: rb.sh RECIPE [SOURCE-FILE]
set -e
R=/home/claude/voidix-linux/recipes/$1
X=/home/claude/build/xstage
W=/home/claude/build/rbwork/$1
SRCF=${2:-/tmp/claude-0/xw/$(basename "$(sed -n 's/^source *= *//p' $R/info | head -1)")}
rm -rf $W; mkdir -p $W/src $W/dest $X
tar -C $W/src -xf "$SRCF"
cd $W/src/*/
export DEST=$W/dest JOBS=2 VX_HOST= CFLAGS="-O2" CXXFLAGS="-O2"
export PKG_CONFIG_PATH=$X/usr/lib/pkgconfig:$X/usr/share/pkgconfig:/home/claude/build/host/lib/x86_64-linux-gnu/pkgconfig
export LIBRARY_PATH=$X/usr/lib:/home/claude/build/host/lib LD_LIBRARY_PATH=$X/usr/lib:/home/claude/build/host/lib/x86_64-linux-gnu CPATH=$X/usr/include
export PATH=$X/usr/bin:$PATH
sh -e $R/build > $W/build.log 2>&1 || { tail -25 $W/build.log; exit 1; }
cp -a $W/dest/usr/. $X/usr/
for pc in $(find $W/dest/usr -name '*.pc'); do f=$X/usr/${pc#$W/dest/usr/}; sed -i "s|^prefix=/usr|prefix=$X/usr|" $f; done
echo "built $1: $(find $W/dest -type f | wc -l) files"
