#!/bin/sh
# (sound, 2026-11-09) Apps have no sound card; their sound goes through vaudio (the mixer).
#  A: a sandboxed app plays through the ALSA plug-in: it sees /run/vaudio/sock and no /dev/snd, its sound reaches the mixer
#     exactly, and the mixer's list of playing apps names it (its control group name) while it plays.
#  B: the compositor does not freeze a minimised app that is on that list (VCOMP_PLAYING points the compositor at a test
#     copy of the list), and freezes it as soon as the list no longer names it.
# Needs the test root of the other sandbox tests (README), tests/audio/run.sh run once (builds vaudio and the plug-in there)
# and tests/snip/build-hh.sh (builds hh there). Takes about 45 s.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
sh "$(dirname "$0")/../apps/install.sh" $V          # the test window is not part of the desktop package any more
sh "$REPO/tests/snip/build-hh.sh" > /dev/null 2>&1
mkdir -p "$V/work/core/vapp" && rsync -a "$REPO/core/vapp/" "$V/work/core/vapp/"
cp "$REPO/core/vaudio/asound.conf" "$V/usr/etc/asound.conf"
cat > "$V/usr/bin/audioinfo" <<'X'
#!/bin/sh
echo "dev-snd: $(ls /dev/snd 2>&1 | head -1)"
echo "run-vaudio: $(ls /run/vaudio 2>&1)"
echo "playing-file: $(ls /run/vaudio/playing 2>&1 | head -1)"
X
chmod +x "$V/usr/bin/audioinfo"
cp "$V/work/va/client" "$V/usr/bin/vclient"
cat > "$V/usr/share/apps/audiotest.app" <<'X'
name = Audio test
command = /usr/bin/vclient -l 1500 -t 2.5 -D
windows = many
X
cat > "$V/usr/share/apps/audioinfo.app" <<'X'
name = Audio info
command = /usr/bin/audioinfo
windows = many
X
printf '6000 chord 125 108\n24000 quit\n' > "$V/work/snd.txt"
OUT=/tmp/claude-0/t7; mkdir -p $OUT; rm -f $OUT/*
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mkdir -p $V/sys/fs/cgroup/vxtest/apps $V/run/vaudio
chroot $V /usr/bin/sh -c 'cd /work && cc -O1 -g -o /work/vapp /work/core/vapp/vapp.c 2>&1 | grep -c error'
E='/usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/root'
# --- A
chroot $V /usr/bin/sh -c 'cd /work/va && rm -f /tmp/sink.raw && ./vaudio --listen /run/vaudio/sock --sink /tmp/sink.raw --playing /run/vaudio/playing --idle-ms 4000 --linger-ms 300' > $OUT/vaudio.log 2>&1 &
sleep 0.5
chroot $V \$E /work/vapp audioinfo || echo vapp-info-exit=\$?
sleep 1
chroot $V \$E /work/vapp audiotest || echo vapp-exit=\$?
sleep 1.2
cat $V/run/vaudio/playing > $OUT/playing.during
sleep 3
cat $V/run/vaudio/playing > $OUT/playing.after 2>&1
cp $V/run/vapp/audioinfo.log $OUT/audioinfo.log; cp $V/run/vapp/audiotest.log $OUT/audiotest.log
cp $V/tmp/sink.raw $OUT/sink.raw
sleep 4
# --- B
echo testwin > $V/run/playing-test
date +%s.%N > $OUT/hh.start
chroot $V /usr/bin/sh -c 'mkdir -p /run/vcomp; cd /work && VCOMP_PLAYING=/run/playing-test VCOMP_APPS_CGROUP=/sys/fs/cgroup/vxtest/apps HH_SCALE=2 ./hh /run/vcomp /usr/share/fonts/inter /work/snd.txt 2880 1800' > $OUT/hh.log 2>&1 &
sleep 1.5
chroot $V \$E /work/vapp testwin &
sleep 14
: > $V/run/playing-test
date +%s.%N > $OUT/hh.emptied
sleep 6
cp $V/run/vcomp-debug.log $OUT/vcomp-debug.log
pkill -f 'hh /run/vcomp'; pkill -f vtestwin
sleep 1
"
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
grep -q "^dev-snd: ls: .*No such file" $OUT/audioinfo.log && ok "a sandboxed app has no /dev/snd at all" || bad "dev-snd: $(cat $OUT/audioinfo.log)"
grep -q "^run-vaudio: sock$" $OUT/audioinfo.log && ok "it sees only the mixer's socket in /run/vaudio (not the list of who plays)" || bad "run-vaudio: $(cat $OUT/audioinfo.log)"
grep -q "^played 120000 frames" $OUT/audiotest.log && ok "it plays 2.5 s through the plug-in (default sound device) from inside the sandbox" || bad "audiotest: $(cat $OUT/audiotest.log)"
[ "$(python3 "$REPO/tests/audio/analyze.py" $OUT/sink.raw | head -1)" = "1500 120000" ] && ok "the mixer received exactly that sound" || bad "sink: $(python3 "$REPO/tests/audio/analyze.py" $OUT/sink.raw | tr '\n' ' ')"
[ "$(cat $OUT/playing.during)" = audiotest ] && ok "the list of playing apps names it (by its control group) while it plays" || bad "playing.during: '$(cat $OUT/playing.during)'"
[ ! -s $OUT/playing.after ] && ok "and is empty after" || bad "playing.after: '$(cat $OUT/playing.after)'"
# B: the app is minimised at 6 s (hh script). While the list names it, it must stay awake; once the list is empty it is frozen.
st=$(cat $OUT/hh.start); em=$(cat $OUT/hh.emptied)
fz=$(sed -n 's/^\[ *\([0-9.]*\)\] app testwin frozen.*/\1/p' $OUT/vcomp-debug.log | head -1)
if [ -z "$fz" ]; then bad "B: the minimised app was never frozen: $(tail -3 $OUT/vcomp-debug.log | tr '\n' '|')"
else
	t_empty=$(python3 -c "print(round($em-$st,1))")
	if python3 -c "import sys; sys.exit(0 if $fz > $t_empty else 1)"; then
		ok "B: a minimised app that the list names stays awake (frozen only at ${fz} s, after the list was emptied at ${t_empty} s; minimised since 6 s)"
	else
		bad "B: frozen at ${fz} s although the list named it until ${t_empty} s"
	fi
fi
echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
