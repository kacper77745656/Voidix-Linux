#!/bin/sh
V=/home/claude/build/vroot
T=${1:-10}
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/lw.txt 2880 1800' > /tmp/claude-0/m9/hh.log 2>&1 &
sleep 1.5
chroot $V /usr/bin/env -i PATH=/usr/bin HOME=/root XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 /work/desktop/vshell/vshell > /tmp/claude-0/m9/vshell.log 2>&1 &
sleep $T
echo network file: \$(cat $V/etc/voidix/network 2>&1)
pkill -f 'hh /run/vcomp'; pkill -f vshell/vshell
sleep 1
"
