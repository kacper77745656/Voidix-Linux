#!/bin/sh
# (review 2026-11) Apps that misbehave on purpose, against the compositor's server code (the headless compositor hh): each case
# of `wltest abuse` is run, and after every one a well-behaved window must still appear, so the compositor has survived. With the
# checks of the review each case is either thrown out with an error or simply survived:
#   short-stride          a picture whose rows are shorter than it is wide (the server used to read past the app's memory)
#   popup-orphan          a popup whose parent is destroyed, then moved (the server used to read freed memory)
#   wm-base-gone          xdg_wm_base destroyed while its objects are in use (the same)
#   deep-subsurfaces(-up) 200 subsurfaces nested (drawing them overran the stack; past 64 a ring could be made)
#   many-objects          60000 objects (nothing stopped an app from filling the compositor's memory)
#   many-pictures         ten 128 MB pictures (the compositor keeps a copy of each)
#   cursor-odd-size      (2026-11-21) a surface with no role, scale 2, a 9x16 picture (Chromium's pointer): must be left alone
# and the older ones: buffer-before-configure, bad-serial, wrong-scale, huge-buffer, role-twice, destroy-order, shrink-memory.
# Needs the test root with hh and vtestwin in /work (tests/snip/build-hh.sh). Best run with hh built with -fsanitize=address:
# a wrong read then stops hh at once and shows in hh.log.
V=${VROOT:-/home/claude/build/vroot}
OUT=/tmp/claude-0/abuse; mkdir -p $OUT; rm -f $OUT/*
printf '120000 quit\n' > $V/work/abuse.txt
CASES="buffer-before-configure bad-serial wrong-scale cursor-odd-size huge-buffer role-twice destroy-order shrink-memory short-stride popup-orphan wm-base-gone deep-subsurfaces deep-subsurfaces-up many-objects many-pictures"
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && exec ./hh /run/vcomp /usr/share/fonts/inter /work/abuse.txt 1440 900' > $OUT/hh.log 2>&1 &
sleep 1.5
for c in $CASES; do
	chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 timeout 60 /work/vtestwin abuse \$c > $OUT/\$c.txt 2>&1
	echo \"rc \$?\" >> $OUT/\$c.txt
	chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 timeout 20 /work/vtestwin win after 200 150 336699 --secs 1 > $OUT/\$c.after.txt 2>&1
done
pkill -x hh 2>/dev/null
sleep 0.5
"
pass=0; fail=0
ok() { echo "PASS $1"; pass=$((pass + 1)); }
bad() { echo "FAIL $1"; fail=$((fail + 1)); }
for c in $CASES; do
	if grep -q '^rc 0$' $OUT/$c.txt; then ok "$c: $(grep -a 'ABUSE' $OUT/$c.txt | sed 's/.*ABUSE [^:]*: //')"
	else bad "$c: $(tail -2 $OUT/$c.txt | tr '\n' '|')"; fi
	if grep -q 'mapped-request' $OUT/$c.after.txt && grep -q 'bye' $OUT/$c.after.txt; then ok "$c: a window still opens afterwards"
	else bad "$c: the compositor does not answer afterwards: $(tail -1 $OUT/$c.after.txt)"; fi
done
if grep -q 'ERROR: \|runtime error' $OUT/hh.log; then bad "the memory checker found something: $(grep -m1 'ERROR: \|runtime error' $OUT/hh.log)"; else ok "nothing found by the memory checker (if hh was built with it)"; fi
echo "RESULT pass=$pass fail=$fail"
[ $fail = 0 ]
