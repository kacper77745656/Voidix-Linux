#!/bin/sh
# (2026-11-09) The "Microphone in use" card: the real vshell in the headless compositor, watching a file that stands in for vaudio's
# /run/vaudio/recording (written the way vaudio writes it: a new file, then rename). Checks (dump lines "card N ICON | TITLE | DETAIL"):
#   a name that appears makes one card ("Viewer is recording."); the same name written again makes none; a second app makes one
#   more; once the list is empty a name that appears again makes a card again; "-" says "A program that is not an app ...";
#   deleting the file makes no card. Needs the test root with hh and vshell in /work (see tests/sandbox/README).
V=${VROOT:-/home/claude/build/vroot}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=/tmp/claude-0/rc; mkdir -p $OUT; rm -f $OUT/*
mkdir -p $V/work/sroot
# the test's own two apps (it used to rely on apps that happened to be installed in the test root)
rm -rf $V/work/rc-apps; mkdir -p $V/work/rc-apps
printf 'name = Viewer\ncommand = /usr/bin/true\n' > $V/work/rc-apps/viewer.app
printf 'name = Test window\ncommand = /usr/bin/true\n' > $V/work/rc-apps/testwin.app
cp "$HERE/../../desktop/vshell/vshell" $V/work/vshell 2>/dev/null
printf '4000 shot /work/rc-a.ppm\n' > $V/work/rc.txt
printf '16000 shot /work/rc-b.ppm\n20000 quit\n' >> $V/work/rc.txt
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp /run/vaudio; cd /work && HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/rc.txt 2880 1800' > $OUT/hh.log 2>&1 &
sleep 1.2
chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 /work/vshell --test --fonts /usr/share/fonts/inter --apps /work/rc-apps --state /work/sroot/state --run /run/vsrun --sys /work/sroot/sys --recording /run/vaudio/recording > $OUT/vshell.log 2>&1 &
sleep 3.5
dump() { chroot $V /usr/bin/env -i PATH=/usr/bin /work/vshell --run /run/vsrun --ctl dump 2>&1 | grep -a '^card ' > $OUT/\$1.txt; }
put() { chroot $V /usr/bin/sh -c \"printf '%s' \\\"\$1\\\" > /run/vaudio/recording.new && mv /run/vaudio/recording.new /run/vaudio/recording\"; }
sleep 0.5; dump d0
put 'viewer
'; sleep 1; dump d1
put 'viewer
'; sleep 1; dump d2
put 'viewer
testwin
'; sleep 1; dump d3
put ''; sleep 1; dump d4
put 'viewer
'; sleep 1; dump d5
put '-
'; sleep 1; dump d6
chroot $V /usr/bin/sh -c 'rm -f /run/vaudio/recording'; sleep 1; dump d7
sleep 6
"
pass=0; fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
n() { [ -s $OUT/$1.txt ] && wc -l < $OUT/$1.txt || echo 0; }
[ "$(n d0)" = 0 ] && ok "no card before anything records" || bad "d0: $(cat $OUT/d0.txt)"
[ "$(n d1)" = 1 ] && grep -q "mic | Microphone in use | Viewer is recording\." $OUT/d1.txt && ok "an app that starts recording makes one card with the mic icon, the title and the app's own name (Viewer)" || bad "d1: $(cat $OUT/d1.txt)"
[ "$(n d2)" = 1 ] && ok "the same name written again makes no new card" || bad "d2: $(cat $OUT/d2.txt)"
[ "$(n d3)" = 2 ] && grep -q "Test window is recording\." $OUT/d3.txt && ok "a second app that starts recording makes one more card" || bad "d3: $(cat $OUT/d3.txt)"
[ "$(n d4)" = 2 ] && ok "an empty list makes no card" || bad "d4: $(cat $OUT/d4.txt)"
[ "$(n d5)" = 3 ] && ok "after it stopped, the same app recording again makes a new card" || bad "d5: $(cat $OUT/d5.txt)"
[ "$(n d6)" = 4 ] && grep -q "A program that is not an app is recording\." $OUT/d6.txt && ok "a program that is not an app (\"-\") says so" || bad "d6: $(cat $OUT/d6.txt)"
[ "$(n d7)" = 4 ] && ok "removing the file (vaudio ended) makes no card and the shell carries on" || bad "d7: $(cat $OUT/d7.txt)"
echo "recording card: $pass passed, $fail failed"
[ "$fail" = 0 ]
