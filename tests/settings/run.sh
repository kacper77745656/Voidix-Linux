#!/bin/sh
# Settings in the workspace: the headless compositor (tests/vcomp-headless), the fake power and Wi-Fi sockets and a script of
# clicks; writes screenshots (PPM) to $V/work. Usage: run.sh SCRIPT-FILE-IN-/work [SECS]
# Needs the dev root $V (see tests/sandbox/README) with hh and vsettings in /work and the fake root /work/sroot.
V=/home/claude/build/vroot
SCRIPT=${1:-set1.txt}
SECS=${2:-14}
HERE=$(dirname "$0")
mkdir -p /tmp/claude-0/s9
sh $HERE/setup.sh $V
mkdir -p $V/work/socks; rm -f $V/work/socks/log.txt
python3 -I $HERE/fakes.py $V/work/socks > /tmp/claude-0/s9/fakes.log 2>&1 &
FP=$!
sleep 0.5
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/$SCRIPT 2880 1800' > /tmp/claude-0/s9/hh.log 2>&1 &
sleep 1.2
chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 VSETTINGS_ROOT=/work/sroot VSETTINGS_POWER=/work/socks/power VSETTINGS_WIFI=/work/socks/wifi VSETTINGS_DISKPW=/work/vdiskpw-fake /work/vsettings --secs $SECS > /tmp/claude-0/s9/vs.log 2>&1 &
sleep $((SECS + 2))
pkill -f 'hh /run/vcomp'
"
kill $FP 2>/dev/null
cat $V/work/socks/log.txt
