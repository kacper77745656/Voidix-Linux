#!/bin/sh
# (review 2026-11) The clock in the pill moves on by itself: since the review the shell sleeps until the next full minute of
# the wall clock (a timer on the real-time clock) instead of waking every second or so. Two screenshots 61 seconds apart must
# show a different time. (The first version of that timer read the time with time(), which in the first milliseconds of a
# minute can still give the old one: the pill stayed a minute behind. This test found it.)
# Needs the test root with hh and vshell in /work. Takes 70 seconds.
V=${VROOT:-/home/claude/build/vroot}
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=/tmp/claude-0/clock; mkdir -p $OUT; rm -f $OUT/*
mkdir -p $V/work/socks $V/work/sroot/state $V/work/sroot/sys $V/work/m-apps
cp "$HERE/../../desktop/vshell/vshell" $V/work/vshell 2>/dev/null
printf '6000 shot /work/c-0.ppm\n67000 shot /work/c-1.ppm\n68000 quit\n' > $V/work/c.txt
unshare -m sh -c "
mount --make-rprivate /
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/c.txt 2880 1800' > $OUT/hh.log 2>&1 &
sleep 1.2
chroot $V /usr/bin/env -i PATH=/usr/bin XDG_RUNTIME_DIR=/run/vcomp WAYLAND_DISPLAY=wayland-0 /work/vshell --test --fonts /usr/share/fonts/inter --apps /work/m-apps --state /work/sroot/state --run /run/vsrun --sys /work/sroot/sys --power /work/socks/none --launch /work/socks/none > $OUT/vshell.log 2>&1 &
sleep 5
P=\$(pgrep -x vshell | head -1)
a=\$(awk '/^voluntary_ctxt/ {print \$2}' /proc/\$P/status)
sleep 60
b=\$(awk '/^voluntary_ctxt/ {print \$2}' /proc/\$P/status)
echo \"wakeups \$((b - a))\" > $OUT/wake.txt
sleep 4
"
python3 - $V/work <<'PY' > $OUT/pictures.txt 2>&1
import sys
from PIL import Image, ImageChops
d = sys.argv[1]
a, b = (Image.open('%s/c-%d.ppm' % (d, i)).convert('RGB') for i in (0, 1))
print('pill-changed', ImageChops.difference(a.crop((1150, 820, 1440, 900)), b.crop((1150, 820, 1440, 900))).getbbox() is not None)
print('rest-same', ImageChops.difference(a.crop((0, 0, 1440, 800)), b.crop((0, 0, 1440, 800))).getbbox() is None)
PY
pass=0; fail=0
ok() { echo "ok   $1"; pass=$((pass + 1)); }
bad() { echo "FAIL $1"; fail=$((fail + 1)); }
grep -q "^pill-changed True" $OUT/pictures.txt && ok "the time in the pill moved on within a minute" || bad "the time in the pill did not change in 61 seconds"
grep -q "^rest-same True" $OUT/pictures.txt && ok "nothing else on the screen changed" || bad "something else changed"
W=$(awk '{print $2}' $OUT/wake.txt)
# without vpower the shell also looks for it again (after 2, 4, 8, 16 and then every 30 seconds): those are counted here too
[ "${W:-999}" -le 12 ] && ok "the shell woke $W times in 60 idle seconds (with vpower missing, which it keeps looking for)" || bad "the shell woke $W times in 60 idle seconds"
echo "clock: $pass passed, $fail failed"
[ $fail = 0 ]
