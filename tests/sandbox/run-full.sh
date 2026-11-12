#!/bin/sh
# Full path: shell (home menu) -> "Allow internet?" card -> vinit's launch socket -> vapp -> sandboxed LibreWolf -> compositor rules.
V=/home/claude/build/vroot
T=${1:-60}
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mkdir -p $V/run/vcomp $V/run/vinit
chroot $V /usr/bin/sh -c 'cd /work && HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/lw.txt 2880 1800' > /tmp/claude-0/m9/hh.log 2>&1 &
chroot $V /work/launchd /run/vinit/apps /usr/share/apps > /tmp/claude-0/m9/launchd.log 2>&1 &
sleep 1.5
chroot $V /usr/bin/env -i PATH=/usr/bin HOME=/root XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 /usr/bin/vshell > /tmp/claude-0/m9/vshell.log 2>&1 &
sleep $T
echo network: \$(cat $V/etc/voidix/network 2>&1)
for p in \$(cat $V/sys/fs/cgroup/apps/librewolf/cgroup.procs 2>/dev/null | head -2); do echo \"pid \$p \$(tr '\\\\0' ' ' < /proc/\$p/cmdline | cut -c1-40) uid=\$(awk '/^Uid/{print \$2}' /proc/\$p/status) groups=\$(awk '/^Groups/{print \$2}' /proc/\$p/status)\"; done
echo cpu.max: \$(cat $V/sys/fs/cgroup/apps/librewolf/cpu.max 2>&1)
echo '--- debug log:'; grep -v 'connected\|disconnected\|has ended' $V/run/vcomp-debug.log | tail -10
echo '--- vapp log:'; grep -v -e 'channel error' -e 'DBus proxy' -e 'glib warning' -e '^$' $V/run/vapp/librewolf.log 2>/dev/null | tail -5 | cut -c1-160
echo 1 > $V/sys/fs/cgroup/apps/librewolf/cgroup.kill 2>/dev/null
pkill -f 'hh /run/vcomp'; pkill -f /usr/bin/vshell; pkill -f launchd
sleep 1
rmdir $V/sys/fs/cgroup/apps/librewolf $V/sys/fs/cgroup/apps 2>/dev/null
"
