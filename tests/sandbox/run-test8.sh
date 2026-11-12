#!/bin/sh
# (2026-11-09) Starting an app a second time just as the old copy ends: the compositor removes the app's (empty) control group
# at the very moment the new start is about to enter it. vapp used to fail then with "cannot enter the app's control group ...
# No such file or directory"; now it makes the group again and retries. Here rmloop plays the compositor (rmdir of the group
# again and again) while the app "sleeper" is started twice, 12 times over. Needs the test root of the other sandbox tests.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
VAPPSRC=${VAPPSRC:-$REPO/core/vapp/vapp.c}
mkdir -p "$V/work"
cp "$VAPPSRC" "$V/work/vapp8.c"; cp "$REPO/tests/sandbox/rmloop.c" "$V/work/rmloop.c"
cat > "$V/usr/share/apps/sleeper.app" <<'X'
name = Sleeper
command = /usr/bin/sleep 120
windows = many
X
OUT=/tmp/claude-0/t8; mkdir -p $OUT; rm -f $OUT/*
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mkdir -p $V/sys/fs/cgroup/vxtest/apps
chroot $V /usr/bin/sh -c 'cd /work && cc -O1 -o vapp8 vapp8.c && cc -O1 -o rmloop rmloop.c' || exit 1
E='/usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/root'
chroot $V /work/rmloop /sys/fs/cgroup/vxtest/apps/sleeper 60 &
n=0; bad=0
while [ \$n -lt 12 ]; do
	n=\$((n+1))
	chroot $V \$E /work/vapp8 sleeper >> $OUT/starts.log 2>&1 || { bad=\$((bad+1)); echo \"start \$n.1 failed\" >> $OUT/fails.log; }
	chroot $V \$E /work/vapp8 sleeper >> $OUT/starts.log 2>&1 || { bad=\$((bad+1)); echo \"start \$n.2 failed\" >> $OUT/fails.log; }
done
echo \$bad > $OUT/bad; cp $V/run/vapp/sleeper.log $OUT/sleeper.log 2>/dev/null
echo 1 > $V/sys/fs/cgroup/vxtest/apps/sleeper/cgroup.kill 2>/dev/null
pkill rmloop
sleep 1
"
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
[ "$(cat $OUT/bad 2>/dev/null)" = 0 ] && ok "24 starts (12 times: start, start again at once) while the group is removed again and again: none failed" || { bad "$(cat $OUT/bad) of 24 starts failed"; grep -m3 "cannot enter" $OUT/sleeper.log; }
n=$(grep -c "ended it" $OUT/sleeper.log)
[ "$n" -ge 6 ] && ok "the second start really met a running copy and ended it ($n times)" || bad "only $n times an old copy was ended (the test did not exercise the race)"
echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
