#!/bin/sh
# The Files app in the workspace: the headless compositor (tests/vcomp-headless), a fake launch socket and a script of clicks and keys;
# screenshots (PPM) go to $V/work. Usage: run.sh SCRIPT-FILE-IN-/work [SECS] [vfiles arguments...]
# Needs the dev root $V (see tests/sandbox/README) with hh and vfiles in /work. The fake home is /work/fhome (setup.sh).
V=/home/claude/build/vroot
SCRIPT=${1:-fi1.txt}
SECS=${2:-10}
shift 2 2>/dev/null
HERE=$(dirname "$0")
mkdir -p /tmp/claude-0/s9
sh $HERE/setup.sh $V
rm -f $V/work/launch.log
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
mkdir -p $V/work/froot/run/vinit
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/$SCRIPT 2880 1800' > /tmp/claude-0/s9/hh.log 2>&1 &
HP=\$!
python3 -I $HERE/launcher-fake.py $V/work/froot/run/vinit/apps $V/work/launch.log &
LP=\$!
sleep 1.2
chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 VFILES_ROOT=/work/froot VFILES_HOME=/work/fhome VFILES_DEBUG=1 /work/vfiles --secs $SECS \"\$@\" > /tmp/claude-0/s9/vf.log 2>&1 &
sleep $((SECS + 2))
kill \$LP \$HP 2>/dev/null
" sh "$@"
cat /tmp/claude-0/s9/vf.log
echo "--- launch log:"; cat $V/work/launch.log 2>/dev/null
echo "--- home:"; (cd $V/work/fhome && find . -printf "%P %y %u:%g %m %s\n" | sort)
