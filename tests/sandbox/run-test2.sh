#!/bin/sh
# Two apps: LibreWolf (sandboxed) and the test window (trusted), plus a second LibreWolf start while the first runs: since
# 2026-11-08 (code review) that ends the first copy and starts a fresh one (no joining; the shell never asks while a window
# is open). The trusted test window runs in the foreground of its vapp (no sandbox to hold it), so it is started with &.
V=/home/claude/build/vroot
sh "$(dirname "$0")/../apps/install.sh" $V          # the test window is not part of the desktop package any more
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mkdir -p $V/sys/fs/cgroup/vxtest/apps
E='/usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/root'
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && VCOMP_APPS_CGROUP=/sys/fs/cgroup/vxtest/apps HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/lw.txt 2880 1800' > /tmp/claude-0/m9/hh.log 2>&1 &
sleep 1.5
chroot $V \$E /work/vapp librewolf || echo vapp1-exit=\$?
sleep 20
chroot $V \$E /work/vapp testwin &
sleep 2
echo testwin: \$(cat $V/sys/fs/cgroup/vxtest/apps/testwin/cgroup.procs | head -1 | xargs -I{} awk '/^Uid/{print \"uid\", \$2}' /proc/{}/status)
sleep 11
chroot $V \$E /work/vapp librewolf || echo vapp3-exit=\$?
sleep 9
echo '--- debug log:'; grep -v 'connected\|disconnected\|has ended' $V/run/vcomp-debug.log | tail -16
echo '--- vapp log:'; grep -v -e 'channel error' -e 'DBus proxy' -e 'glib warning' -e '^$' $V/run/vapp/librewolf.log | tail -8 | cut -c1-180
echo 1 > $V/sys/fs/cgroup/vxtest/apps/librewolf/cgroup.kill 2>/dev/null
pkill -f 'hh /run/vcomp'
sleep 1
"
