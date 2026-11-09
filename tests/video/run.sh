#!/bin/sh
# Checks the minimal FFmpeg package: decodes an H.264 and an AAC stream with the built libavcodec (inside the Voidix dev root,
# because the libraries need Voidix's glibc) and compares every frame, bit for bit, with a reference FFmpeg (PyAV).
# Usage: run.sh [OUT]    OUT: folder with the .vx files (default /home/claude/build/gout)
# Needs: pip install av numpy (the reference and the stream maker), the dev root /home/claude/build/vroot (see tests/sandbox).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-/home/claude/build/gout}
VX=$HERE/../../vx/vx
V=/home/claude/build/vroot
T=/tmp/claude-0/vtest
rm -rf $T $V/work/ffm; mkdir -p $T/root $V/work/ffm/inc/libavcodec $V/work/ffm/inc/libavutil $V/work/ffm/lib
ver=$(sed -n 's/^version *= *//p' $HERE/../../recipes/ffmpeg/info)
rel=$(sed -n 's/^release *= *//p' $HERE/../../recipes/ffmpeg/info)
vaver=$(sed -n 's/^version *= *//p' $HERE/../../recipes/libva/info)
varel=$(sed -n 's/^release *= *//p' $HERE/../../recipes/libva/info)
$VX --root $T/root install --nodeps $OUT/ffmpeg-$ver-$rel.vx $OUT/libva-$vaver-$varel.vx > /dev/null
cp -a $T/root/usr/lib/libav*.so* $T/root/usr/lib/libva*.so* $V/work/ffm/lib/
# the headers come from the source tarball (the package carries none); avconfig.h is made by FFmpeg's configure
tar xf /home/claude/build/gcache/ffmpeg_$ver.orig.tar.xz -C $T --strip-components=1 --wildcards '*/libavcodec/*.h' '*/libavutil/*.h' 2>/dev/null || true
for d in libavcodec libavutil; do [ -d $T/$d ] && cp $T/$d/*.h $V/work/ffm/inc/$d/; done
printf '#ifndef AVUTIL_AVCONFIG_H\n#define AVUTIL_AVCONFIG_H\n#define AV_HAVE_BIGENDIAN 0\n#define AV_HAVE_FAST_UNALIGNED 1\n#endif\n' > $V/work/ffm/inc/libavutil/avconfig.h
cp $HERE/dec.c $V/work/ffm/
(cd $T && python3 -I $HERE/gen.py && cp t.h264 t.aac $V/work/ffm/ && cp $HERE/ref.py . && python3 -I ref.py)
unshare -m sh -c "mount --make-rprivate /; mount --bind /dev $V/dev; mount -t proc proc $V/proc; chroot $V /usr/bin/env -i PATH=/usr/bin HOME=/root LD_LIBRARY_PATH=/work/ffm/lib /bin/sh -c 'cd /work/ffm && cc -O1 -Iinc -o dec dec.c -Llib -lavcodec -lavutil -lm && ./dec h264 t.h264 > h264.mine && ./dec aac t.aac > aac.mine'"
fails=0
for k in h264 aac; do
	if cmp -s $T/$k.ref $V/work/ffm/$k.mine; then echo "ok   $k: $(wc -l < $T/$k.ref) frames identical to the reference"; else echo "FAIL $k"; fails=1; fi
done
exit $fails
