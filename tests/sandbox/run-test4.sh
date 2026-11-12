#!/bin/sh
# Review fixes (2026-11-08): a LibreWolf start while the first copy is closing; the second start must not die with the first
# (the 5 s rule), there must never be two copies, and Voidix's LibreWolf settings must load (no configuration error).
V=/home/claude/build/vroot
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mkdir -p $V/sys/fs/cgroup/vxtest4/apps
E='/usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest4/apps VAPP_HOME=/root'
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && VCOMP_APPS_CGROUP=/sys/fs/cgroup/vxtest4/apps HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/lw4.txt 2880 1800' > /tmp/claude-0/m9/hh4.log 2>&1 &
sleep 1.5
chroot $V \$E /work/vapp librewolf 3>/dev/null || echo vapp1-exit=\$?
sleep 25
echo procs after Alt+F4: \$(wc -l < $V/sys/fs/cgroup/vxtest4/apps/librewolf/cgroup.procs)
chroot $V \$E /work/vapp librewolf 3>/dev/null || echo vapp2-exit=\$?
sleep 14
echo procs at the end: \$(wc -l < $V/sys/fs/cgroup/vxtest4/apps/librewolf/cgroup.procs), sandboxes: \$(grep -c . $V/run/vapp/librewolf.pid)
echo '--- debug log:'; grep -v 'scroll' $V/run/vcomp-debug.log | tail -14
echo '--- vapp lines:'; grep '^vapp' $V/run/vapp/librewolf.log
echo '--- config errors:'; grep -i 'configuration file\|autoconfig\|cfg' $V/run/vapp/librewolf.log | head -3
echo '--- profile files:'; ls $V/root/.apps/librewolf/.librewolf/*/ 2>/dev/null | grep -i 'places\|session' | head
echo 1 > $V/sys/fs/cgroup/vxtest4/apps/librewolf/cgroup.kill 2>/dev/null
pkill -f 'hh /run/vcomp'
sleep 1
"
