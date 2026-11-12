#!/bin/sh
# (review 2026-11) The shell's menus opened, closed and opened again, in the headless compositor (tests/vcomp-headless) with the
# real vshell. Since the review a panel that is hidden gives its picture back (the shell frees the buffer, the compositor forgets
# its copy) and the app files are only read again when they changed; this checks that
#   - a closed menu is really gone from the screen, and comes back the same when opened again,
#   - typing filters the home menu, the right-click menu opens on a row and Esc gives the keyboard back to the home menu,
#   - an app file added while the shell runs shows up at the next opening,
#   - Enter starts the chosen app once: a second Enter while it is still starting does not start it again, also after the
#     app files changed in between (reading them again used to forget that it was starting).
# Needs the test root with hh and vshell in /work. Screenshots: $V/work/m-*.ppm; the shell's answers: /tmp/claude-0/menus.
V=${VROOT:-/home/claude/build/vroot}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=/tmp/claude-0/menus; mkdir -p $OUT; rm -f $OUT/*
mkdir -p $V/work/socks $V/work/sroot/state $V/work/sroot/sys; rm -f $V/work/socks/log.txt
rm -rf $V/work/m-apps; mkdir -p $V/work/m-apps
for a in files settings snipping writer; do cp "$HERE/../../desktop/apps/$a.app" $V/work/m-apps/; done
cp "$HERE/../../desktop/vshell/vshell" $V/work/vshell 2>/dev/null
python3 -I "$HERE/../settings/fakes.py" $V/work/socks > $OUT/fakes.log 2>&1 &
FP=$!
rm -f $V/work/socks/launch $OUT/launch.log
python3 -I "$HERE/../files/ui/launcher-fake.py" $V/work/socks/launch $OUT/launch.log > /dev/null 2>&1 &
LP=$!
sleep 0.5
# logical screen 1440x900 (scale 2); hh's clicks and pictures are in logical pixels. The home menu with four apps: x 540..900,
# y 493..820; its first row (Files) is at y 570..594
cat > $V/work/m.txt <<'X'
6000 shot /work/m-0.ppm
8500 shot /work/m-1.ppm
9000 type set
10000 shot /work/m-2.ppm
12000 shot /work/m-3.ppm
14000 shot /work/m-4.ppm
14500 move 700 582
14700 rclick 700 582
15500 shot /work/m-5.ppm
16200 key 1
17000 shot /work/m-6.ppm
18500 shot /work/m-7.ppm
21000 shot /work/m-8.ppm
21300 key 28
23200 key 28
26000 quit
X
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
ctl() { chroot $V /usr/bin/env -i PATH=/usr/bin /work/vshell --run /run/vsrun --ctl \"\$1\"; }
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/m.txt 2880 1800' > $OUT/hh.log 2>&1 &
T0=\$(date +%s%N)
at() { n=\$(( (\$1 * 1000000 - (\$(date +%s%N) - T0)) / 1000000 )); [ \$n -gt 0 ] && sleep \$(printf '%d.%03d' \$((n / 1000)) \$((n % 1000))); }
sleep 1.2
chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 /work/vshell --test --fonts /usr/share/fonts/inter --apps /work/m-apps --state /work/sroot/state --run /run/vsrun --sys /work/sroot/sys --power /work/socks/power --launch /work/socks/launch > $OUT/vshell.log 2>&1 &
at 7000;  ctl home > $OUT/c1.txt 2>&1
at 8000;  ctl dump > $OUT/d1.txt 2>&1
at 9600;  ctl dump > $OUT/d2.txt 2>&1
at 10700; ctl home > $OUT/c2.txt 2>&1
at 11500; ctl dump > $OUT/d3.txt 2>&1
at 12700; ctl home > $OUT/c3.txt 2>&1
at 15800; ctl dump > $OUT/d5.txt 2>&1
at 16700; ctl dump > $OUT/d6.txt 2>&1
at 17500; ctl closeall > $OUT/c4.txt 2>&1
at 19000; printf 'name = Zebra test\ncommand = /usr/bin/true\n' > $V/work/m-apps/zebra.app
at 19500; ctl home > $OUT/c5.txt 2>&1
at 20500; ctl dump > $OUT/d8.txt 2>&1
at 22000; ctl dump > $OUT/d9.txt 2>&1
at 22300; printf 'name = Yak test\ncommand = /usr/bin/true\n' > $V/work/m-apps/yak.app
at 22600; ctl home > $OUT/c6.txt 2>&1
at 24000; ctl dump > $OUT/d10.txt 2>&1
at 24500; ctl closeall > $OUT/c7.txt 2>&1
at 27500
"
kill $FP $LP 2>/dev/null
pass=0; fail=0
ok() { echo "ok   $1"; pass=$((pass + 1)); }
bad() { echo "FAIL $1"; fail=$((fail + 1)); }
has() { if grep -aq -- "$2" $OUT/$1; then ok "$3"; else bad "$3 (wanted \"$2\" in $1)"; fi; }
hasnot() { if grep -aq -- "$2" $OUT/$1; then bad "$3 (\"$2\" in $1)"; else ok "$3"; fi; }
has d1.txt "^home 1 " "the home menu opens"
has d1.txt "^homerow 0 Files" "it lists the apps by name"
has d2.txt "^homeq \[set\]" "typing goes to the menu's search"
has d2.txt "^homerow 0 Settings" "and the list is filtered"
hasnot d2.txt "^homerow 1 " "to the one app that matches"
has d3.txt "^home 0 " "the menu closes"
has d5.txt " ctx 1 " "a right click on a row opens the menu for it"
has d5.txt "^ctxitem 0 Pin to bar\|^ctxitem 0 Unpin from bar" "with Pin or Unpin in it"
has d6.txt "^home 1 quick 0 ctx 0 " "Esc closes that menu and leaves the home menu open"
has d8.txt "^homerow 4 Zebra test" "an app file added while the shell runs is in the list at the next opening"
has d8.txt "^homerow 0 Files" "and the others are still there"
has d9.txt "^home 0 " "Enter starts the chosen app and closes the menu"
has launch.log "^launch files$" "the start was asked of the launcher"
has d10.txt "^homerow 4 Yak test" "another new app file is read at the next opening"
[ "$(grep -c '^launch files$' $OUT/launch.log)" = 1 ] && ok "a second Enter while the app is starting does not start it again, although the app files were read again" || bad "the launcher was asked $(grep -c '^launch files$' $OUT/launch.log) times for one app"
python3 - $V/work <<'PY' > $OUT/pictures.txt 2>&1
import sys
from PIL import Image, ImageChops
d = sys.argv[1]
im = {i: Image.open('%s/m-%d.ppm' % (d, i)).convert('RGB') for i in range(9)}
box = (500, 380, 960, 840)                          # the home menu and the right-click menu on its first row
def same(a, b): return ImageChops.difference(im[a].crop(box), im[b].crop(box)).getbbox() is None
print('open-differs', not same(0, 1))
print('filtered-differs', not same(1, 2))
print('closed-is-gone', same(0, 3))
print('reopened-same', same(1, 4))
print('ctx-differs', not same(4, 5))
inside = (720, 590, 880, 624)                       # a piece of the right-click menu that lies over the home menu
print('ctx-on-top', ImageChops.difference(im[4].crop(inside), im[5].crop(inside)).getbbox() is not None)
print('all-closed-is-gone', same(0, 7))
print('new-app-differs', not same(1, 8))
PY
for i in 1 5 8; do python3 -c "
from PIL import Image
Image.open('$V/work/m-$i.ppm').crop((480,360,980,860)).resize((1000,1000)).save('$OUT/m-$i.png')" 2>/dev/null; done
has pictures.txt "^open-differs True" "picture: the open menu is on the screen"
has pictures.txt "^filtered-differs True" "picture: the filtered list is drawn"
has pictures.txt "^closed-is-gone True" "picture: the closed menu is gone from the screen"
has pictures.txt "^reopened-same True" "picture: opened again it looks as it did the first time"
has pictures.txt "^ctx-differs True" "picture: the right-click menu is on the screen"
has pictures.txt "^ctx-on-top True" "picture: and it lies over the home menu, not under it"
has pictures.txt "^all-closed-is-gone True" "picture: with everything closed the screen is as before"
has pictures.txt "^new-app-differs True" "picture: the new app's row is drawn"
if grep -aq 'ERROR: \|runtime error' $OUT/vshell.log $OUT/hh.log; then bad "the memory checker found something: $(grep -ahm1 'ERROR: \|runtime error' $OUT/vshell.log $OUT/hh.log | head -1)"; else ok "nothing found by the memory checker (if built with it)"; fi
echo "menus: $pass passed, $fail failed"
[ $fail = 0 ]
