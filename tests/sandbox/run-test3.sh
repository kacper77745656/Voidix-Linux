#!/bin/sh
V=/home/claude/build/vroot
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mkdir -p $V/sys/fs/cgroup/vxtest/apps
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && VCOMP_APPS_CGROUP=/sys/fs/cgroup/vxtest/apps HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/lw.txt 2880 1800' > /tmp/claude-0/m9/hh.log 2>&1 &
sleep 1.5
chroot $V /usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/root /work/vapp twbg || echo vapp-exit=\$?
sleep 2
echo procs: \$(cat $V/sys/fs/cgroup/vxtest/apps/twbg/cgroup.procs | tr '\n' ' ')
for p in \$(cat $V/sys/fs/cgroup/vxtest/apps/twbg/cgroup.procs); do echo \"pid \$p \$(tr '\\\\0' ' ' < /proc/\$p/cmdline | cut -c1-40) uid=\$(awk '/^Uid/{print \$2}' /proc/\$p/status)\"; done
sleep 12
echo procs after: \$(cat $V/sys/fs/cgroup/vxtest/apps/twbg/cgroup.procs 2>&1 | tr '\n' ' ')
pgrep -f 'sleep 600' >/dev/null && echo 'sleep still runs' || echo 'sleep is gone'
echo '--- debug log:'; grep -v 'connected\|disconnected\|has ended' $V/run/vcomp-debug.log | tail -8
pkill -f 'hh /run/vcomp'
sleep 1
"
