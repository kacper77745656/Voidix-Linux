#!/bin/sh
# (2026-11-21) A second start of Chromium while it runs, as the desktop makes it with `join = yes` in chromium.app (vapp
# starts the command inside the running sandbox: same namespaces, same user, same home): the pill's "New window" runs
# /usr/bin/chromium with nothing more, the Files app's "open with" runs it with the file's path in ~/Downloads.
# Chromium should hand both to the running copy (its lock socket in the profile), which opens a second window and the
# file in a tab; the start script must not delete the running copy's open profile files on a second start.
# The real Chromium on Wayland against the headless compositor hh, in the test root of run.sh (run that first: it builds
# the package with the recipe into $CHRT/dest). Usage: sh tests/chromium/second-start.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
T=${CHRT:-/tmp/claude-0/chrt}
XS=${XSTAGE:-/home/claude/build/xstage/usr/lib}
HH=${HH:-/home/claude/build/work-asan/hh}
OUT=$(mktemp -d /tmp/claude-0/chr2.XXXXXX); mkdir -p $OUT/sock; chmod 777 $OUT $OUT/sock
mkdir -p $T/run $T/home/app/Downloads
rm -rf $T/home/app/.config $T/home/app/.cache $T/tmp/chromium-cache $T/tmp/inner.*
printf '<!doctype html><title>Voidix second start</title><p>opened from Files</p>\n' > $T/home/app/Downloads/hello.html
chown -R 20001:20001 $T/home/app
rm -rf $T/etc/chromium; cp -a $T/dest/usr/share/voidix/app-etc/chromium/. $T/etc/

# What runs in the root as the app's user: the first start, then the two second starts.
cat > $T/tmp/inner.sh <<'IN'
P=$HOME/.config/chromium/Default
ids() { for f in History Favicons Sessions "Visited Links" "Network Action Predictor" Shortcuts "Top Sites"; do
	[ -e "$P/$f" ] && printf '%s=%s ' "$f" "$(stat -c %i "$P/$f")"; done; echo; }
/dest/usr/bin/chromium --disable-gpu --proxy-server=http://127.0.0.1:1 --enable-logging=stderr --v=0 about:blank > /tmp/inner.first 2>&1 &
sleep 12
echo "files before: $(ids)"
s=$(date +%s); /dest/usr/bin/chromium > /tmp/inner.second 2>&1; echo "second start: status $? after $(( $(date +%s) - s )) s"
sleep 5
s=$(date +%s); /dest/usr/bin/chromium /home/app/Downloads/hello.html > /tmp/inner.third 2>&1; echo "file start: status $? after $(( $(date +%s) - s )) s"
sleep 4
echo "files after:  $(ids)"
sleep 30
IN
chmod 755 $T/tmp/inner.sh

printf '26000 info\n27000 shot SHOTFILE\n32000 quit\n' | sed "s,SHOTFILE,$OUT/shot.ppm," > $OUT/script
ASAN_OPTIONS=detect_leaks=0 $HH $OUT/sock /usr/share/fonts/inter $OUT/script 1440 900 > $OUT/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $OUT/sock/wayland-0 ] && break; sleep 0.2; done
chmod 777 $OUT/sock/wayland-0
mkdir -p /usr/lib/chromium /usr/share/chromium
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
exec env -i PATH=/usr/bin:/bin HOME=/home/app TMPDIR=/tmp LANG=C.UTF-8 XDG_RUNTIME_DIR=/run WAYLAND_DISPLAY=wayland-0 LD_LIBRARY_PATH=/g244:/xs setpriv --reuid 20001 --regid 20001 --clear-groups sh /tmp/inner.sh' $T > $OUT/inner.log 2>&1 &
wait $HP 2>/dev/null
pkill -f 'chromium --disable-gpu'; sleep 1; pkill -9 -f '/usr/lib/chromium/chromium' 2>/dev/null; pkill -f 'sh /tmp/inner.sh'
cp $T/tmp/inner.first $T/tmp/inner.second $T/tmp/inner.third $OUT/ 2>/dev/null

pass=0 fail=0
check() { if [ "$1" = 0 ]; then echo "ok   $2"; pass=$((pass+1)); else echo "FAIL $2"; fail=$((fail+1)); fi; }
cat $OUT/inner.log
grep -a "^hh: window '\|^hh: [0-9]* windows" $OUT/hh.log
n=$(grep -a "^hh: window '" $OUT/hh.log | grep -c "app_id 'chromium' mapped=1")
[ "$n" -ge 2 ]; check $? "two Chromium windows after \"New window\" ($n)"
grep -a "^hh: window 'Voidix second start - Chromium'" $OUT/hh.log >/dev/null; check $? "the file from Files is open (window title)"
grep -q "second start: status 0" $OUT/inner.log; check $? "the second start handed over and ended"
grep -q "file start: status 0" $OUT/inner.log; check $? "the file start handed over and ended"
b=$(sed -n 's/^files before: //p' $OUT/inner.log); a=$(sed -n 's/^files after:  //p' $OUT/inner.log)
[ -n "$b" ] && [ "$a" = "$b" ]; check $? "the running copy's profile files were left alone"
[ "$(grep -a -c 'error [0-9]*:\|protocol error' $OUT/inner.first)" = 0 ]; check $? "no protocol error"
echo "$pass passed, $fail failed (files in $OUT)"
[ $fail = 0 ]
