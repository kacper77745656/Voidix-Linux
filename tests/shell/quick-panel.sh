#!/bin/sh
# (2026-11-09) The quick panel with the Power Saver and Mic tiles, in the headless compositor (tests/vcomp-headless) with the real
# vshell and the fake vpower of tests/settings/fakes.py: the panel opens 360x346 (2026-12-10: with the keyboard light row) with a second row; a click on the Saver tile
# sends "powersaver 1" and on the Mic tile "mic 1"; the tiles show the state the fake sends back; a click on the Bluetooth tile
# and on the empty place in the second row sends nothing; the sliders (moved down one row) still work. Needs the test root with
# hh and vshell in /work. Writes screenshots (PPM) to $V/work/q-*.ppm and pictures of the panel to /tmp/claude-0/q/q-*.png;
# prints what the fake vpower was sent (expected: powersaver 1, powersaver 0, mic 1, mic 0, brightness N).
V=${VROOT:-/home/claude/build/vroot}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=/tmp/claude-0/q; mkdir -p $OUT; rm -f $OUT/*
mkdir -p $V/work/socks $V/work/sroot; rm -f $V/work/socks/log.txt
cp "$HERE/../../desktop/vshell/vshell" $V/work/vshell 2>/dev/null
python3 -I "$HERE/../settings/fakes.py" $V/work/socks > $OUT/fakes.log 2>&1 &
FP=$!
sleep 0.5
# logical screen 1440x900 (scale 2); the panel: x 1068..1428, y 474..820; hh's clicks and pictures are in logical pixels
cat > $V/work/q.txt <<'X'
8000 shot /work/q-open.ppm
8500 click 1137 625
10000 shot /work/q-on.ppm
10500 click 1137 625
12000 shot /work/q-off.ppm
12500 click 1360 532
12800 click 1360 625
13200 click 1248 625
14500 shot /work/q-mic.ppm
15000 click 1248 625
16000 shot /work/q-micoff.ppm
16500 click 1250 703
17500 shot /work/q-slider.ppm
18000 quit
X
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/q.txt 2880 1800' > $OUT/hh.log 2>&1 &
sleep 1.2
chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 /work/vshell --test --fonts /usr/share/fonts/inter --apps /usr/share/apps --state /work/sroot/state --run /run/vsrun --sys /work/sroot/sys --power /work/socks/power --launch /work/socks/launch > $OUT/vshell.log 2>&1 &
sleep 3.5
chroot $V /usr/bin/env -i PATH=/usr/bin /work/vshell --run /run/vsrun --ctl quick > $OUT/ctl1.txt 2>&1
sleep 0.5
chroot $V /usr/bin/env -i PATH=/usr/bin /work/vshell --run /run/vsrun --ctl dump > $OUT/dump.txt 2>&1
sleep 12
chroot $V /usr/bin/env -i PATH=/usr/bin /work/vshell --run /run/vsrun --ctl dump > $OUT/dump2.txt 2>&1
sleep 5
"
kill $FP 2>/dev/null
cp $V/work/socks/log.txt $OUT/power.log 2>/dev/null
for f in open on off mic micoff slider; do python3 -c "
from PIL import Image
im=Image.open('$V/work/q-$f.ppm'); print('$f', im.size); im.crop((1040,450,1460,840)).resize((840,700)).save('$OUT/q-$f.png')" 2>&1 | head -1; done
grep -a "quickrect\|saver" $OUT/dump.txt | head; echo --- power log; cat $OUT/power.log | head -20
