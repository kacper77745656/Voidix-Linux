#!/bin/sh
# (2026-11-22) Settings' Personalisation page, the shell and the look file together: the real vsettings and vshell (built with
# the host's libraries by /home/claude/build/bd.sh asan) in the headless compositor (2880x1800, scale 2), a home with three
# pictures (a 4000x3000 JPEG with a red band along its top in Gallery/Pictures, an 800x600 PNG and a progressive JPEG in
# Downloads). Settings opens at 240,142 (hh's place for it; the content starts below a 25-high strip at 142); the clicks are
# on the page as drawn (settings.c draw_look). Steps:
#   Settings started with --pick 0 (the tests' stand-in for clicking the newest picture, sunset.jpg): the wallpaper is made
#   5 s  "Bar"; 7.5 s "Left"; 10 s the size slider at 72; 12.5 s the background slider at 50%; 15 s "Smoke" (the second tile)
#   20 s a second Settings with --pick 2 (the progressive JPEG): refused, nothing changes
# tests/settings/look-page-check.py checks the shell's log, the strip kept free, the look file and the wallpaper picture.
# Usage: sh tests/settings/look-page.sh
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; VS=${VS:-$B/desktop/vshell/vshell}; VSET=${VSET:-$B/desktop/vapps/vsettings}
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d /tmp/claude-0/lookpage.XXXXXX)
mkdir -p $T/sock $T/run $T/state $T/sys $T/apps $T/root/var/lib/voidix $T/home/Gallery/Pictures $T/home/Downloads; chmod 777 $T $T/sock
python3 -I - $T/home <<'P'
import sys
from PIL import Image, ImageDraw
h = sys.argv[1]
im = Image.new("RGB", (4000, 3000), (20, 40, 80))
d = ImageDraw.Draw(im)
for i in range(0, 4000, 200): d.ellipse((i, 1000 + (i % 600), i + 400, 1400 + (i % 600)), fill=(200, 120 + i % 100, 40))
d.rectangle((0, 0, 4000, 150), fill=(255, 0, 0))     # a red band along the top: "Fill" on a 16:10 screen cuts it off
im.save(f"{h}/Gallery/Pictures/sunset.jpg", quality=88)
im.resize((800, 600)).save(f"{h}/Downloads/small.png")
im.resize((640, 480)).save(f"{h}/Downloads/web.jpg", progressive=True, quality=80)
P
touch -d '2026-11-20' $T/home/Downloads/small.png; touch -d '2026-11-19' $T/home/Downloads/web.jpg   # (newest first: sunset, small, web)
cat > $T/script <<E
3000 info
4000 shot $T/0.ppm
5000 click 1072 310
7500 click 1072 382
10000 down 1023 466
10100 up
12500 down 830 538
12600 up
15000 click 737 660
18000 shot $T/1.ppm
26000 quit
E
HH_SCALE=2 ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
E="env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 ASAN_OPTIONS=detect_leaks=0"
LOOK=$T/root/var/lib/voidix/look
$E $VS --test --fonts /usr/share/fonts/inter --apps $T/apps --state $T/state --run $T/run --sys $T/sys --power $T/nopower --look $LOOK > $T/vshell.log 2>&1 &
VP=$!
sleep 0.8
$E VSETTINGS_ROOT=$T/root VSETTINGS_HOME=$T/home $VSET --page 4 --pick 0 > $T/vset.log 2>&1 &
SP=$!
sleep 3.5
cp $LOOK/look $T/look-after-pick 2>/dev/null
sleep 15
cp $LOOK/look $T/look-after-clicks 2>/dev/null
sha256sum $LOOK/wallpaper > $T/wp-sum-1 2>/dev/null
kill $SP 2>/dev/null
$E VSETTINGS_ROOT=$T/root VSETTINGS_HOME=$T/home $VSET --page 4 --pick 2 --secs 4 > $T/vset2.log 2>&1
cp $LOOK/look $T/look-after-progressive 2>/dev/null
sha256sum $LOOK/wallpaper > $T/wp-sum-2 2>/dev/null
wait $HP
cp $T/sock/vcomp-debug.log $T/vcomp-debug.log 2>/dev/null
kill $VP 2>/dev/null; wait 2>/dev/null
python3 -I "$HERE/look-page-check.py" $T
