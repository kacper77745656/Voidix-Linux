#!/bin/sh
# Copies desktop/ and tests/vcomp-headless/ into the dev root (/home/claude/build/vroot/work) and builds hh there (run after changing vcomp).
V=/home/claude/build/vroot
R=$(cd "$(dirname "$0")/../.." && pwd)
rsync -a --exclude "*.o" $R/desktop/ $V/work/desktop/ && mkdir -p $V/work/tests/vcomp-headless && rsync -a $R/tests/vcomp-headless/ $V/work/tests/vcomp-headless/ || exit 1
unshare -m sh -c "mount --make-rprivate /; mount --bind /dev $V/dev; mount -t proc proc $V/proc; chroot $V /usr/bin/sh -c 'cd /work && sh tests/vcomp-headless/build.sh'"
