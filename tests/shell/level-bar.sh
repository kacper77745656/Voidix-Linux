#!/bin/sh
# (review 2026-11) The level bar (volume and brightness keys) shown, hidden and shown again, in the headless compositor
# (tests/vcomp-headless) with the real vshell and a small stand-in for vpower that says "osd TEXT|VALUE|MAX" when told to.
# Since the review a hidden panel gives its picture back and gets a new one when it is shown again: the bar must be on the
# screen while it is shown, gone after it hid itself, and back, with the new text, at the next key.
# Needs the test root with hh and vshell in /work. Screenshots: $V/work/l-*.ppm; the shell's answers: /tmp/claude-0/level.
V=${VROOT:-/home/claude/build/vroot}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=/tmp/claude-0/level; mkdir -p $OUT; rm -f $OUT/*
mkdir -p $V/work/socks $V/work/sroot/state $V/work/sroot/sys $V/work/m-apps
rm -f $V/work/socks/power-l; : > $OUT/say.txt
cp "$HERE/../../desktop/vshell/vshell" $V/work/vshell 2>/dev/null
cat > $OUT/fake.py <<'PY'
import os, socket, sys, time
path, say = sys.argv[1], sys.argv[2]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.bind(path); os.chmod(path, 0o666); s.listen(1)
c, _ = s.accept()
c.sendall(b"volume 40 0\nbrightness 7 16\nairplane 0\nidle 0 0\npowersaver 0\nmic 0\nwifi connected Home-5G\n")
done = 0
while True:                                  # every line added to the file goes to the shell as it is
    lines = open(say).read().split("\n")[:-1]
    for l in lines[done:]: c.sendall((l + "\n").encode())
    done = len(lines)
    time.sleep(0.05)
PY
python3 -I $OUT/fake.py $V/work/socks/power-l $OUT/say.txt > $OUT/fake.log 2>&1 &
FP=$!
sleep 0.5
cat > $V/work/l.txt <<'X'
6000 shot /work/l-0.ppm
8000 shot /work/l-1.ppm
13000 shot /work/l-2.ppm
15000 shot /work/l-3.ppm
17000 quit
X
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
ctl() { chroot $V /usr/bin/env -i PATH=/usr/bin /work/vshell --run /run/vsrun --ctl \"\$1\"; }
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/l.txt 2880 1800' > $OUT/hh.log 2>&1 &
T0=\$(date +%s%N)
at() { n=\$(( (\$1 * 1000000 - (\$(date +%s%N) - T0)) / 1000000 )); [ \$n -gt 0 ] && sleep \$(printf '%d.%03d' \$((n / 1000)) \$((n % 1000))); }
sleep 1.2
chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 /work/vshell --test --fonts /usr/share/fonts/inter --apps /work/m-apps --state /work/sroot/state --run /run/vsrun --sys /work/sroot/sys --power /work/socks/power-l --launch /work/socks/none > $OUT/vshell.log 2>&1 &
at 7000;  echo 'osd Volume|45|100' >> $OUT/say.txt
at 7300;  echo 'osd Volume|50|100' >> $OUT/say.txt
at 7800;  ctl dump > $OUT/d1.txt 2>&1
at 12500; ctl dump > $OUT/d2.txt 2>&1
at 14000; echo 'osd Brightness|8|16' >> $OUT/say.txt
at 14700; ctl dump > $OUT/d3.txt 2>&1
at 18500
"
kill $FP 2>/dev/null
pass=0; fail=0
ok() { echo "ok   $1"; pass=$((pass + 1)); }
bad() { echo "FAIL $1"; fail=$((fail + 1)); }
has() { if grep -aq -- "$2" $OUT/$1; then ok "$3"; else bad "$3 (wanted \"$2\" in $1)"; fi; }
has d1.txt " level 1 \[Volume 50/100\]" "a volume key shows the bar with the newest value"
has d2.txt " level 0 " "it hides itself after a few seconds"
has d3.txt " level 1 \[Brightness 8/16\]" "a brightness key shows it again"
python3 - $V/work <<'PY' > $OUT/pictures.txt 2>&1
import sys
from PIL import Image, ImageChops
d = sys.argv[1]
im = [Image.open('%s/l-%d.ppm' % (d, i)).convert('RGB').crop((0, 0, 1440, 800)) for i in range(4)]   # without the pills (the clock)
def box(a, b): return ImageChops.difference(im[a], im[b]).getbbox()
print('shown', box(0, 1))
print('shown-on-screen', box(0, 1) is not None)
print('hidden-is-gone', box(0, 2) is None)
print('shown-again', box(0, 3) is not None and box(0, 3) == box(0, 1))
print('new-text', box(1, 3) is not None)
b = box(0, 3)
if b: Image.open('%s/l-3.ppm' % d).crop((b[0] - 20, b[1] - 20, b[2] + 20, b[3] + 20)).resize(((b[2] - b[0] + 40) * 2, (b[3] - b[1] + 40) * 2)).save('/tmp/claude-0/level/l-3.png')
PY
has pictures.txt "^shown-on-screen True" "picture: the bar is on the screen"
has pictures.txt "^hidden-is-gone True" "picture: hidden, it is gone from the screen"
has pictures.txt "^shown-again True" "picture: shown again it is back in the same place"
has pictures.txt "^new-text True" "picture: with the new text and value"
if grep -aq 'ERROR: \|runtime error' $OUT/vshell.log $OUT/hh.log; then bad "the memory checker found something: $(grep -ahm1 'ERROR: \|runtime error' $OUT/vshell.log $OUT/hh.log | head -1)"; else ok "nothing found by the memory checker (if built with it)"; fi
echo "level bar: $pass passed, $fail failed"
[ $fail = 0 ]
