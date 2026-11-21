#!/bin/sh
# (2026-11-21) Chromium's window as the compositor sees it: the real Chromium (the package of tests/chromium/run.sh, built
# by the recipe) on Wayland against the headless compositor hh (tests/vcomp-headless; built with /home/claude/build/bhh.sh).
# Shows the app id Chromium sets (the desktop finds the app's .app file by it: titlebar = app, the icon, the freeze rules),
# the window title, and any protocol error the compositor sends (the 9x16 pointer picture of 2026-11-21 ended Chromium).
# Needs the test root of run.sh (CHRT) with the package built in it. Usage: sh tests/chromium/wayland.sh [extra environment, e.g. CHROME_DESKTOP=chromium.desktop]
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
T=${CHRT:-/tmp/claude-0/chrt}
XS=${XSTAGE:-/home/claude/build/xstage/usr/lib}
HH=${HH:-/home/claude/build/work-asan/hh}
OUT=$(mktemp -d /tmp/claude-0/chrw.XXXXXX); mkdir -p $OUT/sock; chmod 777 $OUT $OUT/sock
mkdir -p $T/run; chown 20001:20001 $T/home/app
printf '10000 info\n20000 shot SHOTFILE\n24000 info\n30000 quit\n' | sed "s,SHOTFILE,$OUT/shot.ppm," > $OUT/script
ASAN_OPTIONS=detect_leaks=0 $HH $OUT/sock /usr/share/fonts/inter $OUT/script 1440 900 > $OUT/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $OUT/sock/wayland-0 ] && break; sleep 0.2; done
chmod 777 $OUT/sock/wayland-0
mkdir -p /usr/lib/chromium /usr/share/chromium
rm -rf $T/home/app/.config $T/home/app/.cache $T/tmp/chromium-cache
rm -rf $T/etc/chromium; cp -a $T/dest/usr/share/voidix/app-etc/chromium/. $T/etc/
unshare -m sh -c '
mount --make-rprivate /
mount --bind $0 $0
mount --rbind /usr $0/usr && mount -o remount,bind,ro $0/usr
mount --bind '"$XS"' $0/xs
mount --rbind /dev $0/dev
mount -t proc proc $0/proc
mount --rbind /sys $0/sys
mount --bind '"$OUT"'/sock $0/run
mount --bind $0/dest/usr/lib/chromium $0/usr/lib/chromium
mount --bind $0/dest/usr/share/chromium $0/usr/share/chromium
cd $0 && mkdir -p .old && export LD_LIBRARY_PATH=/g244:/xs && pivot_root . .old && umount -l /.old
cd /
exec env -i PATH=/usr/bin:/bin HOME=/home/app TMPDIR=/tmp LANG=C.UTF-8 XDG_RUNTIME_DIR=/run WAYLAND_DISPLAY=wayland-0 LD_LIBRARY_PATH=/g244:/xs '"$*"' setpriv --reuid 20001 --regid 20001 --clear-groups /dest/usr/bin/chromium --disable-gpu --proxy-server=http://127.0.0.1:1 --enable-logging=stderr --v=0 '"${CHRFLAGS:-}"' about:blank' $T > $OUT/chromium.log 2>&1 &
CP=$!
sleep 33
pkill -f 'chromium --disable-gpu' ; sleep 1; pkill -9 -f '/usr/lib/chromium/chromium' 2>/dev/null
wait $HP 2>/dev/null
echo "== the windows hh saw:"; grep -a "window '" $OUT/hh.log | tail -3
echo "== protocol errors:"; grep -a -i 'error [0-9]*:\|wl_surface#\|protocol error' $OUT/chromium.log | head -3
echo "(files in $OUT)"
