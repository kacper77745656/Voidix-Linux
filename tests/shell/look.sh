#!/bin/sh
# (2026-11-22) Personalisation in the shell: the real vshell in the headless compositor (2880x1800 at scale 2, as the laptop),
# its look changed while it runs by writing the look file the way Settings does (a new file, then rename). For each look:
# a picture (hh draws the scene in logical pixels, 1440x900), then pixels and the strip the compositor keeps free at the bottom are checked (tests/shell/look-check.py):
#   a  no file: the pills (56 high, 12 from the edges), solid; 80 kept free
#   b  bar, apps centred: a full-width strip 56 high at the bottom with a line on top; 56 kept free
#   c  bar, apps on the left, size 72, opacity 50: the strip is 72 high and half see-through; the home button at the left;
#      a click on it opens the home menu at the left, 13 above the bar
#   d  pills, size 40, opacity 0: the pills nearly invisible (alpha 1/255), 64 kept free; the icons still drawn
#   e  back to the pills at 56 (the default file again)
# Usage: sh tests/shell/look.sh   (after /home/claude/build/bd.sh asan and bhh.sh asan)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; VS=${VS:-$B/desktop/vshell/vshell}
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d /tmp/claude-0/look.XXXXXX); mkdir -p $T/sock $T/run $T/state $T/sys $T/apps $T/look; chmod 777 $T $T/sock
printf 'palette 3\nstyle pill\nopacity 100\n' > "$T/look/look"
printf '4000 info\n4000 shot %s/a.ppm\n7000 info\n7000 shot %s/b.ppm\n10000 info\n10000 shot %s/c.ppm\n10300 click 40 864\n10800 shot %s/c2.ppm\n13000 info\n13000 shot %s/d.ppm\n16000 info\n16000 shot %s/e.ppm\n17000 quit\n' $T $T $T $T $T $T > $T/script
HH_SCALE=2 ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 ASAN_OPTIONS=detect_leaks=0 $VS --test --fonts /usr/share/fonts/inter --apps $T/apps --state $T/state --run $T/run --sys $T/sys --power $T/nopower --look $T/look > $T/vshell.log 2>&1 &
VP=$!
put() { printf "$1" > $T/look/look.new && mv $T/look/look.new $T/look/look; }
sleep 5;  put 'palette 3\nstyle bar\napps centre\nsize 56\nopacity 100\nwallpaper mountains\n'
sleep 3;  put 'palette 3\nstyle bar\napps left\nsize 72\nopacity 50\nwallpaper fold\n'
sleep 3;  put 'palette 3\nstyle pill\napps centre\nsize 40\nopacity 0\nwallpaper mountains\n'
sleep 3;  put 'palette 3\nstyle pill\napps centre\nsize 56\nopacity 100\nwallpaper mountains\n'
wait $HP
kill $VP 2>/dev/null; wait $VP 2>/dev/null
python3 -I "$HERE/look-check.py" $T
