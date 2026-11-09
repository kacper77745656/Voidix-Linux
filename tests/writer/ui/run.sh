#!/bin/sh
# Writer in the workspace: the headless compositor (tests/vcomp-headless), a fake launch socket and a script of clicks and keys;
# screenshots (PPM) go to $V/work. Usage: run.sh SCRIPT-FILE-IN-/work [SECS] [vwriter arguments...]
# Needs the dev root $V (see tests/sandbox/README) with hh in /work; vwriter is copied there from the repo. The fake home is
# /work/whome (setup.sh). Window ids: the title says what the window shows.
V=/home/claude/build/vroot
SCRIPT=${1:-wr1.txt}
SECS=${2:-10}
shift 2 2>/dev/null
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p /tmp/claude-0/s9
sh $HERE/setup.sh $V
cp $HERE/scripts/*.txt $V/work/ 2>/dev/null
cp $HERE/../../../desktop/vapps/vwriter $V/work/vwriter
rm -f $V/work/launch.log
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
mkdir -p $V/work/wroot/run/vinit
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && HH_SCALE=${HHS:-2} ./hh /run/vcomp /usr/share/fonts/inter /work/$SCRIPT 2880 1800' > /tmp/claude-0/s9/hh.log 2>&1 &
HP=\$!
python3 -I $HERE/launcher-fake.py $V/work/wroot/run/vinit/apps $V/work/launch.log &
LP=\$!
sleep 1.2
chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 VWRITER_ROOT=/work/wroot VWRITER_HOME=/work/whome ${DBGENV:+VWRITER_DEBUG=1} /work/vwriter --secs $SECS \"\$@\" > /tmp/claude-0/s9/vw.log 2>&1 &
sleep $((SECS + 2))
kill \$LP \$HP 2>/dev/null
" sh "$@"
tail -n ${LOGLINES:-15} /tmp/claude-0/s9/vw.log
echo "--- launch log:"; cat $V/work/launch.log 2>/dev/null
echo "--- home:"; (cd $V/work/whome && find . -printf "%P %y %m %s\n" | sort)
