#!/bin/sh
# (microphone, 2026-11-09) Who may record, through vapp and vaudio (the mixer) with the real ALSA plug-in. The mixer reads a counting
# file instead of a microphone (--capture-source); vpower's switch is a file (--mic).
#  A: a sandboxed app (not trusted) cannot record: opening the microphone fails with "Permission denied", the mixer never opens
#     the microphone, and the sandboxed app has no /dev/snd.
#  B: a trusted app (named in /etc/voidix/trusted: its own user, no sandbox) records 1.5 s, sample-exact; the mixer's list names
#     it while it records.
#  C: the same trusted app with the microphone switched off: opening fails ("No such device").
#  E: (review 2026-11-10) one app can hold at most 16 of the mixer's 32 connections.
#  D: (review 2026-11-10) a sandboxed app asks over a connection that a child process made before it ended: still refused
#     (the mixer names a client by its user, which the kernel reports, not by a process number that may be gone).
# Needs the test root of the other sandbox tests (README) and tests/audio/run-rec.sh run once just before (builds vaudio, the plug-in and
# the test recorder there; tests/audio/run.sh deletes the recorder again). Takes about 20 s.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
mkdir -p "$V/work/core/vapp" && rsync -a "$REPO/core/vapp/" "$V/work/core/vapp/"
cp "$REPO/core/vaudio/asound.conf" "$V/usr/etc/asound.conf"
cp "$V/work/va/rec" "$V/usr/bin/vrec"
cp "$V/work/va/evil" "$V/usr/bin/vevil"
cat > "$V/usr/share/apps/recmany.app" <<'X'
name = Rec many
command = /usr/bin/vevil /run/vaudio/sock 10
windows = many
X
cat > "$V/usr/share/apps/recghost.app" <<'X'
name = Rec ghost
command = /usr/bin/vevil /run/vaudio/sock 9
windows = many
X
mkdir -p "$V/etc/voidix"
echo rectrust > "$V/etc/voidix/trusted"
cat > "$V/usr/share/apps/recstranger.app" <<'X'
name = Rec stranger
command = /usr/bin/vrec -t 0.5 -o /tmp/rec-stranger.raw
windows = many
X
cat > "$V/usr/share/apps/rectrust.app" <<'X'
name = Rec trusted
command = /usr/bin/vrec -t 1.5 -o /tmp/rec-trust.raw
windows = many
X
cat > "$V/usr/share/apps/rectrust2.app" <<'X'
name = Rec trusted 2
command = /usr/bin/vrec -t 0.5 -o /tmp/rec-trust2.raw
windows = many
X
echo rectrust2 >> "$V/etc/voidix/trusted"
cat > "$V/usr/share/apps/recinfo.app" <<'X'
name = Rec info
command = /usr/bin/sh -c 'ls /dev/snd 2>&1 | head -1'
windows = many
X
OUT=/tmp/claude-0/t10; mkdir -p $OUT; rm -f $OUT/*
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
echo 1 > $V/run/vpower-mic
rm -f $V/tmp/rec-*.raw
chroot $V /usr/bin/sh -c 'cd /work/va && ./vaudio --listen /run/vaudio/sock --sink /tmp/sink.raw --playing /run/vaudio/playing --recording /run/vaudio/recording --mic /run/vpower-mic --capture-source /work/va-mic.raw --idle-ms 12000 --linger-ms 300' > $OUT/vaudio.log 2>&1 &
sleep 0.5
# A
chroot $V \$E /work/vapp recinfo || echo vapp-info-exit=\$?
chroot $V \$E /work/vapp recstranger || echo vapp-a-exit=\$?
sleep 1.5
cp $V/run/vapp/recstranger.log $OUT/stranger.log; cp $V/run/vapp/recinfo.log $OUT/recinfo.log
# D (while the microphone is on)
chroot $V \$E /work/vapp recghost || echo vapp-d-exit=\$?
sleep 1.5
cp $V/run/vapp/recghost.log $OUT/ghost.log
chroot $V \$E /work/vapp recmany || echo vapp-e-exit=\$?
sleep 1
cp $V/run/vapp/recmany.log $OUT/many.log
# B
chroot $V \$E /work/vapp rectrust &
sleep 0.3
i=0; : > $OUT/recording.during
while [ \$i -lt 18 ]; do cat $V/run/vaudio/recording >> $OUT/recording.during 2>/dev/null; sleep 0.2; i=\$((i+1)); done
sleep 0.5
cp $V/run/vapp/rectrust.log $OUT/trust.log
cp $V/tmp/rec-trust.raw $OUT/trust.raw 2>/dev/null
cp $V/run/vaudio/recording $OUT/recording.after 2>/dev/null
# C
echo 0 > $V/run/vpower-mic
chroot $V \$E /work/vapp rectrust2 || echo vapp-c-exit=\$?
sleep 1.5
cp $V/run/vapp/rectrust2.log $OUT/trust2.log
pkill -f 'vaudio --listen'
sleep 0.5
"
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
grep -q "open failed: EACCES" $OUT/stranger.log && ok "A: a sandboxed app that is not trusted cannot record: \"Permission denied\" when it opens the microphone" || bad "A: $(cat $OUT/stranger.log)"
grep -q "No such file" $OUT/recinfo.log && ok "A: and it has no /dev/snd" || bad "A /dev/snd: $(cat $OUT/recinfo.log)"
ref=$(grep -n "recstranger asked to record: refused (not a trusted app)" $OUT/vaudio.log | head -1 | cut -d: -f1); opn=$(grep -n "microphone opened" $OUT/vaudio.log | head -1 | cut -d: -f1)
[ -n "$ref" ] && { [ -z "$opn" ] || [ "$ref" -lt "$opn" ]; } && ok "A: the mixer refused it by its control group name and had not opened the microphone" || bad "A mixer: $(cat $OUT/vaudio.log)"
r=$(python3 "$REPO/tests/audio/recfile.py" $OUT/trust.raw 2>&1); set -- $r
grep -q "recorded 72000 frames" $OUT/trust.log && [ "$2" = 0 ] && [ "$3" = 1 ] && ok "B: a trusted app (its own user, no sandbox) records 1.5 s through the plug-in: 72000 frames, sample-exact, from the microphone's start" || bad "B: $r $(cat $OUT/trust.log)"
grep -qx rectrust $OUT/recording.during && ! grep -qv '^rectrust$' $OUT/recording.during && [ ! -s $OUT/recording.after ] && ok "B: the mixer's list names it (rectrust) while it records and is empty after" || bad "B list: during='$(cat $OUT/recording.during 2>&1)' after='$(cat $OUT/recording.after 2>&1)'"
grep -q "open failed: ENODEV" $OUT/trust2.log && ok "C: the same kind of app with the microphone switched off: \"No such device\" when it opens it" || bad "C: $(cat $OUT/trust2.log)"
grep -q "reply type 3 a=13 " $OUT/ghost.log && grep -q "recghost asked to record: refused (not a trusted app)" $OUT/vaudio.log && ok "D: a connection made by a child that had already ended is still the sandboxed app: refused (Permission denied)" || bad "D: $(cat $OUT/ghost.log) / $(grep ghost $OUT/vaudio.log)"
grep -q "many: 16 of 20 connections taken" $OUT/many.log && ok "E: one app can hold 16 connections to the mixer, not all 32 (the other apps keep their sound)" || bad "E: $(grep many: $OUT/many.log)"
echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
