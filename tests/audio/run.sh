#!/bin/sh
# Tests of vaudio (the sound mixer) and its ALSA plug-in, in the dev root. The mixer writes to a file instead of a sound
# card, so the real speakers (hw:0,0) are not covered here (see README.md).
#   usage: tests/audio/run.sh
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
HERE=$REPO/tests/audio
IN="sh ${INROOT:-/tmp/claude-0/fft/inroot.sh}"
mkdir -p "$V/work/va" "$V/usr/lib/alsa-lib" "$V/usr/etc"
rsync -a --delete "$REPO/core/vaudio/" "$V/work/va/"
mkdir -p "$V/work/va/t" && rsync -a "$HERE/" "$V/work/va/t/"
mkdir -p "$V/work/core" && rsync -a --delete "$REPO/core/vaudio/" "$V/work/core/vaudio/"
mkdir -p "$V/work/tests/audio" && rsync -a "$HERE/" "$V/work/tests/audio/"
$IN 'cd /work/va &&
  cc -O1 -g -Wall -Wextra -std=gnu11 -o vaudio vaudio.c -lasound &&
  cc -O1 -g -Wall -Wextra -std=gnu11 -fPIC -DPIC -shared -o libasound_module_pcm_voidix.so pcm_voidix.c -lasound &&
  cc -O1 -g -Wall -o client t/client.c -lasound &&
  cc -O1 -g -Wall -o evil /work/tests/audio/evil.c &&
  cp libasound_module_pcm_voidix.so /usr/lib/alsa-lib/ && cp asound.conf /usr/etc/asound.conf' || { echo "build failed"; exit 1; }
cp "$HERE/inner.sh" "$V/work/va/inner.sh"
pass=0 fail=0
ok()   { echo "ok   $1"; pass=$((pass+1)); }
bad()  { echo "FAIL $1"; fail=$((fail+1)); }
T=$V/tmp/va
runs() { python3 "$HERE/analyze.py" "$T/out.raw"; }
run_case() { $IN "sh /work/va/inner.sh $1" > /dev/null 2>&1; }

run_case single
r=$(runs | tr '\n' ' ')
[ "$r" = "1000 48000 0 14400 " ] && ok "single app: exactly 48000 frames of its sound, then the 300 ms of silence before the speakers are released" || bad "single: $r"
grep -q "^played 48000 frames" "$T/c1.log" && [ "$(cat $T/c1.exit)" = 0 ] && ok "single app: the app's drain returns and it exits cleanly" || bad "single app exit: $(cat $T/c1.log)"
grep -q "^delay after" "$T/c1.log" && ok "the plug-in reports a delay" || bad "delay missing"
[ "$(cat $T/server.exit)" = "server exit 0" ] && [ ! -e "$T/playing" ] && ok "vaudio ends by itself when nothing is left, and removes the playing list" || bad "idle exit: $(cat $T/server.exit; ls $T)"

run_case two
python3 - "$T/out.raw" <<'PY' && ok "two apps: mixed (1000 + 2000 = 3000 for exactly the second app's 48000 frames, 1000 before and after)" || bad "two apps: $(runs | tr '\n' ' ')"
import struct, sys
d = open(sys.argv[1], 'rb').read()
n = len(d) // 4
v = struct.unpack('<%dh' % (2 * n), d)
L, R = v[0::2], v[1::2]
assert L == R
c = {}
for x in L: c[x] = c.get(x, 0) + 1
first3 = L.index(3000)
last3 = n - 1 - L[::-1].index(3000)
assert c.get(3000) == 48000 and last3 - first3 + 1 == 48000, c
assert c.get(1000) == 96000 - 48000, c           # app one's 2 s, the middle second is inside the 3000
assert 0.38 * 48000 < first3 < 0.62 * 48000, first3
assert set(c) <= {0, 1000, 2000, 3000}, c
PY

run_case clip
r=$(runs | tr '\n' ' ')
echo "$r" | grep -q "32767" && ! echo "$r" | grep -q -- "-" && ok "clipping: the sum of two loud apps is held at 32767 (no wrap-around)" || bad "clip: $r"

run_case convert
python3 - "$T/out.raw" <<'PY' && ok "mono 44100 per second becomes stereo 48000 (about 48000 frames of the same level, left = right)" || bad "convert: $(runs | head -5 | tr '\n' ' ')"
import struct, sys
d = open(sys.argv[1], 'rb').read()
n = len(d) // 4
v = struct.unpack('<%dh' % (2 * n), d)
L, R = v[0::2], v[1::2]
assert L == R
near = sum(1 for x in L if abs(x - 5000) <= 3)
assert 46500 < near < 49500, near
PY

run_case xrun
[ "$(cat $T/c1.exit)" = 0 ] && grep -q "Broken pipe" "$T/c1.log" && ok "an app that starts and never writes gets an underrun (EPIPE), like a real sound card" || bad "xrun: $(cat $T/c1.log)"

run_case gap
r=$(runs | tr '\n' ' ')
[ "$r" = "1000 24000 0 14400 2000 24000 0 14400 " ] && ok "a pause longer than the linger time: speakers released and opened again, nothing lost" || bad "gap: $r"

run_case killed
r=$(runs)
echo "$r" | grep -q "^3000" && bad "killed: the dead app's sound was still mixed" || { [ "$(cat $T/c2.exit)" = 0 ] && echo "$r" | grep -q "^2000 24000$" && ok "an app killed while playing is dropped; the next app's 24000 frames arrive exactly" || bad "killed: $(echo $r | tr '\n' ' ')"; }

run_case evil
grep -q "closed by vaudio" "$T/evil1.log" && ok "an app claiming a ring position far beyond the ring is dropped" || bad "evil1: $(cat $T/evil1.log)"
grep -q "closed by vaudio" "$T/evil2.log" && ok "an app with written behind played is dropped" || bad "evil2: $(cat $T/evil2.log)"
grep -q "refused (sealed)" "$T/evil1.log" && ok "the ring cannot be shrunk by the app (sealed)" || bad "seal: $(cat $T/evil1.log)"
grep -q "^reply type 3" "$T/evil3.log" && ok "a wrong protocol version is refused" || bad "evil3: $(cat $T/evil3.log)"
grep -q "a=48000" "$T/evil4.log" && ok "an absurd ring size is cut down to the maximum" || bad "evil4: $(cat $T/evil4.log)"
grep -q "recv=0 after [4-6] s" "$T/evil5.log" && ok "a connection that never says hello is dropped after 5 s" || bad "evil5: $(cat $T/evil5.log)"
[ "$(runs | tail -2 | tr '\n' ' ')" = "1000 24000 0 14400 " ] && [ "$(cat $T/c1.exit)" = 0 ] && ok "after all that, a good app still plays exactly (its 24000 frames, nothing but silence from the bad ones)" || bad "after evil: $(runs | tr '\n' ' ')"
runs | awk '$1 != 0 && $1 != 1000 { exit 1 }' && ok "the bad apps added no sound to the mix" || bad "evil sound in the mix"

run_case many
okc=$(grep -l "^played" "$T"/m*.log 2>/dev/null | wc -l)
[ "$okc" = 32 ] && [ "$(grep -l "open failed" "$T"/m*.log | wc -l)" = 1 ] && ok "33 apps at once: 32 play, the 33rd is refused" || bad "many: played=$okc"

run_case name
[ "$(cat $T/playing.during)" = testapp ] && [ ! -s "$T/playing.after" ] && ok "the playing list names the app while it plays and is empty after" || bad "name: during='$(cat $T/playing.during)' after='$(cat $T/playing.after)'"

echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
