#!/bin/sh
# usage: run-test.sh SCRIPT_SECONDS  (runs hh at 2x + LibreWolf through vapp, in a private mount namespace)
V=/home/claude/build/vroot
T=${1:-30}
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mkdir -p $V/sys/fs/cgroup/vxtest/apps
chroot $V /usr/bin/sh -c 'umask 0; mkdir -p /run/vcomp; cd /work && VCOMP_APPS_CGROUP=/sys/fs/cgroup/vxtest/apps HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/lw.txt 2880 1800' > /tmp/claude-0/m9/hh.log 2>&1 &
sleep 1.5
chroot $V /usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/root /work/vapp librewolf > /tmp/claude-0/m9/vapp.log 2>&1 || echo vapp-exit=\$?
sleep $T
echo '--- cgroup procs:'; cat $V/sys/fs/cgroup/vxtest/apps/librewolf/cgroup.procs | head -3 | tr '\n' ' '; echo
for p in \$(head -3 $V/sys/fs/cgroup/vxtest/apps/librewolf/cgroup.procs); do echo \"pid \$p: \$(tr '\\0' ' ' < /proc/\$p/cmdline | cut -c1-60) uid=\$(awk '/^Uid/{print \$2}' /proc/\$p/status) groups=\$(awk '/^Groups/{print \$2}' /proc/\$p/status) netdevs=\$(tail -n +3 /proc/\$p/net/dev | cut -d: -f1 | tr -d ' ' | tr '\\n' ',') seccomp=\$(awk '/^Seccomp:/{print \$2}' /proc/\$p/status) userns=\$(readlink /proc/\$p/ns/user) pidns=\$(readlink /proc/\$p/ns/pid)\"; done
p=\$(head -1 $V/sys/fs/cgroup/vxtest/apps/librewolf/cgroup.procs)
[ -n \"\$p\" ] && grep -E '^(Uid|Gid|Groups)' /proc/\$p/status | tr '\t' ' '
[ -n \"\$p\" ] && ls -l /proc/\$p/ns | awk '{print \$9 \$10 \$11}' | tr '\n' ' '; echo
echo '--- own ns:'; ls -l /proc/self/ns | awk '{print \$9 \$10 \$11}' | tr '\n' ' '; echo
echo '--- debug log:'; grep -v 'connected\\|disconnected\\|has ended' $V/run/vcomp-debug.log | tail -12; echo '--- app log:'; tail -5 $V/run/vapp/librewolf.log 2>/dev/null
echo 1 > $V/sys/fs/cgroup/vxtest/apps/librewolf/cgroup.kill 2>/dev/null || true
pkill -f 'hh /run/vcomp' || true
sleep 1
"
