#!/bin/sh
# The Snipping app in the workspace: the headless compositor (tests/vcomp-headless) with its picture-taking stand-in, a launch socket
# that really starts vsnip, and a script of keys and clicks. Usage: run.sh SCRIPT SECS MODE
#   MODE key   a Writer window as backdrop; the script presses Windows + Shift + S and the "launcher" starts vsnip
#   MODE win   vsnip is started at once (as from the home menu), no backdrop
#   MODE deny  like win, but the compositor's real rule (only the app "snipping" in its control group) is in force
# Results in the dev root's /work: shome (the fake home), grab-N.ppm (every picture the compositor took), clip*.png, shots *.ppm,
# vsnip*.log; the compositor's log is /tmp/claude-0/s10/hh.log.
V=/home/claude/build/vroot
SCRIPT=$1
SECS=${2:-14}
MODE=${3:-key}
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p /tmp/claude-0/s10
sh $HERE/../writer/ui/setup.sh $V
rm -rf $V/work/shome $V/work/grab-*.ppm $V/work/clip*.png $V/work/vsnip*.log $V/work/launch.log
mkdir -p $V/work/shome/Documents $V/work/shome/Gallery
cp $HERE/scripts/*.txt $V/work/
cp $HERE/../../desktop/vapps/vsnip $V/work/vsnip
cp $HERE/../../desktop/vapps/vwriter $V/work/vwriter
EXTRA=""
[ "$MODE" = deny ] && EXTRA="HH_CAPTURE_POLICY_DEFAULT=1"
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
mkdir -p $V/work/wroot/run/vinit
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && HH_SCALE=2 HH_ANIM=\${HH_ANIM:-0} HH_GRAB_DUMP=/work/grab HH_LAUNCH=/work/wroot/run/vinit/apps $EXTRA ./hh /run/vcomp /usr/share/fonts/inter /work/$SCRIPT 2880 1800' > /tmp/claude-0/s10/hh.log 2>&1 &
HP=\$!
python3 -I $HERE/launcher.py $V/work/wroot/run/vinit/apps $V/work/launch.log $V &
LP=\$!
sleep 1.2
if [ $MODE = key ]; then
  chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 VWRITER_ROOT=/work/wroot VWRITER_HOME=/work/whome /work/vwriter --secs $((SECS + 4)) /work/whome/Documents/sample.vxd > /tmp/claude-0/s10/vw.log 2>&1 &
else
  chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 VSNIP_HOME=/work/shome VSNIP_DEBUG=1 /work/vsnip --secs $SECS > $V/work/vsnip0.log 2>&1 &
fi
sleep $((SECS + 2))
kill \$LP \$HP 2>/dev/null
pkill -f /work/vsnip 2>/dev/null
" sh
echo "--- launch log:"; cat $V/work/launch.log 2>/dev/null
for f in $V/work/vsnip*.log; do [ -f "$f" ] && { echo "--- $(basename $f):"; tail -n ${LOGLINES:-25} $f; }; done
echo "--- screenshots:"; (cd $V/work/shome && find . -type f -printf "%P %s\n" | sort)
