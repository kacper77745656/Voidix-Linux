#!/bin/sh
# Tests of recording through vaudio and its ALSA plug-in (2026-11-09), in the dev root. The mixer reads a file that counts
# (frame number, modulo 32000, in the left channel; minus that in the right) instead of a microphone, so every sample an app
# receives can be checked. vpower's microphone switch is a file. See README.
#   usage: tests/audio/run-rec.sh
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
HERE=$REPO/tests/audio
IN="sh ${INROOT:-/tmp/claude-0/fft/inroot.sh}"
mkdir -p "$V/work/va" "$V/usr/lib/alsa-lib" "$V/usr/etc"
rsync -a --delete "$REPO/core/vaudio/" "$V/work/va/"
mkdir -p "$V/work/va/t" && rsync -a "$HERE/" "$V/work/va/t/"
mkdir -p "$V/work/tests/audio" && rsync -a "$HERE/" "$V/work/tests/audio/"
mkdir -p "$V/work/core" && rsync -a --delete "$REPO/core/vaudio/" "$V/work/core/vaudio/"
python3 - "$V/work/va-mic.raw" <<'PY'
import struct, sys
n = 96000
open(sys.argv[1], 'wb').write(b''.join(struct.pack('<hh', i % 32000, -(i % 32000)) for i in range(n)))
PY
$IN 'cd /work/va &&
  cc -O1 -g -Wall -Wextra -std=gnu11 -o vaudio vaudio.c -lasound &&
  cc -O1 -g -Wall -Wextra -std=gnu11 -fPIC -DPIC -shared -o libasound_module_pcm_voidix.so pcm_voidix.c -lasound &&
  cc -O1 -g -Wall -o client t/client.c -lasound &&
  cc -O1 -g -Wall -o rec t/rec.c -lasound &&
  cc -O1 -g -Wall -o evil /work/tests/audio/evil.c &&
  cp libasound_module_pcm_voidix.so /usr/lib/alsa-lib/ && cp asound.conf /usr/etc/asound.conf' || { echo "build failed"; exit 1; }
cp "$HERE/inner-rec.sh" "$V/work/va/inner-rec.sh"
pass=0 fail=0
ok()   { echo "ok   $1"; pass=$((pass+1)); }
bad()  { echo "FAIL $1"; fail=$((fail+1)); }
T=$V/tmp/va
run_case() { $IN "sh /work/va/inner-rec.sh $1" > /dev/null 2>&1; }
rf() { python3 "$HERE/recfile.py" "$T/$1"; }          # FRAMES FIRST CONTIGUOUS
frames() { rf "$1" | cut -d' ' -f1; }

run_case trusted
r=$(rf r1.raw)
set -- $r
[ "$(cat $T/r1.exit)" = 0 ] && [ "$1" -ge 72000 ] && [ "$2" = 0 ] && [ "$3" = 1 ] && ok "a trusted app records 1.5 s: $1 frames, the first is the microphone's first, every frame follows the one before (no gap, no repeat)" || bad "trusted: $r $(cat $T/r1.log $T/server.log)"
[ "$(cat $T/recording.during)" = "testapp" ] && [ -z "$(cat $T/recording.after)" ] && ok "/run/vaudio/recording names the app while it records and is empty afterwards" || bad "recording list: during='$(cat $T/recording.during)' after='$(cat $T/recording.after)'"
[ "$(grep -c 'microphone opened' $T/server.log)" = 1 ] && [ "$(grep -c 'microphone released' $T/server.log)" = 1 ] && ok "the microphone is opened once when the recording starts and released when it stops" || bad "open/release: $(cat $T/server.log)"
[ "$(cat $T/server.exit)" = "server exit 0" ] && [ ! -e "$T/recording" ] && ok "vaudio ends by itself afterwards and removes the recording list" || bad "exit: $(cat $T/server.exit; ls $T)"

run_case package
[ "$(cat $T/r1.exit)" = 0 ] && [ "$(frames r1.raw)" -ge 24000 ] && ok "an app named in a package's trust list (trusted.d) may record" || bad "package: $(cat $T/r1.log)"

run_case denied
grep -q "^open failed: EACCES" $T/r1.log && [ "$(cat $T/r1.exit)" = 3 ] && ok "an app that is not trusted: opening the microphone fails with \"Permission denied\"" || bad "denied: $(cat $T/r1.log)"
! grep -q "microphone opened" $T/server.log && grep -q "stranger asked to record: refused (not a trusted app)" $T/server.log && ok "and the microphone was never opened (the refusal is in vaudio's log)" || bad "denied log: $(cat $T/server.log)"

run_case off
grep -q "^open failed: ENODEV" $T/r1.log && [ "$(cat $T/r1.exit)" = 3 ] && ! grep -q "microphone opened" $T/server.log && ok "microphone switched off: a trusted app's recording fails at open (\"No such device\") and nothing is opened" || bad "off: $(cat $T/r1.log $T/server.log)"

run_case plain
r=$(rf r1.raw); set -- $r
[ "$(cat $T/r1.exit)" = 0 ] && [ "$3" = 1 ] && [ "$(cat $T/recording.during)" = "-" ] && ok "a program that is not an app (terminal) may record; the list names it \"-\"" || bad "plain: $r $(cat $T/r1.log) during='$(cat $T/recording.during)'"

run_case switchoff
r=$(rf r1.raw); set -- $r
if grep -q "^read failed: EPIPE" $T/r1.log && [ "$(cat $T/r1.exit)" = 4 ] && [ "$3" = 1 ] && [ "$1" -ge 24000 ] && [ "$1" -le 96000 ]; then
	ok "switching the microphone off ends the recording: the app's read fails (EPIPE) after $1 good frames, all contiguous"
else bad "switchoff: $r $(cat $T/r1.log)"; fi
grep -q "^prepare after the error: ENODEV" $T/r1.log && ok "the app cannot simply start again: snd_pcm_prepare fails with ENODEV (it must open the device again)" || bad "prepare: $(cat $T/r1.log)"
python3 - "$T/t_off" "$T/t_end" <<'PY' && ok "the recording ended within 0.6 s of the switch" || bad "switch-off delay too long"
import sys
a, b = (int(open(f).read()) for f in sys.argv[1:3])
assert 0 <= (b - a) / 1e9 < 0.6, (b - a) / 1e9
PY
grep -q "recording ended (the microphone was switched off)" $T/server.log && grep -q "microphone released" $T/server.log && ok "vaudio's log says the recording ended and the microphone was released" || bad "switchoff log: $(cat $T/server.log)"
[ -z "$(cat $T/recording.after)" ] && [ "$(cat $T/r2.exit)" = 0 ] && ok "after switching it on again a new recording works, and the list was empty meanwhile" || bad "switch back on: $(cat $T/r2.log) after='$(cat $T/recording.after)'"

run_case twice
r1=$(rf r1.raw); r2=$(rf r2.raw); set -- $r1; a=$2; b=$3; set -- $r2
[ "$a" = 0 ] && [ "$2" = 0 ] && [ "$b" = 1 ] && [ "$3" = 1 ] && [ "$(grep -c 'microphone opened' $T/server.log)" = 2 ] && ok "two recordings one after the other: the microphone is released between them and opened again (both start at the start)" || bad "twice: $r1 / $r2 $(cat $T/server.log)"

run_case two
r1=$(rf r1.raw); r2=$(rf r2.raw); set -- $r1; n1=$1; c1=$3; set -- $r2
if [ "$c1" = 1 ] && [ "$3" = 1 ] && [ "$2" -ge 10000 ] && [ "$n1" -ge 72000 ] && [ "$(grep -c 'microphone opened' $T/server.log)" = 1 ]; then
	ok "two apps record at once from one microphone: the second starts $2 frames in, both contiguous, the microphone opened once"
else bad "two: $r1 / $r2 $(cat $T/server.log)"; fi

run_case overrun
r=$(rf r1.raw); set -- $r
grep -q "^overrun seen: recovered" $T/r1.log && [ "$(cat $T/r1.exit)" = 0 ] && ok "an app that does not read in time gets an overrun (EPIPE), recovers and records on" || bad "overrun: $(cat $T/r1.log)"

run_case both
r=$(rf r1.raw); set -- $r
[ "$(cat $T/r1.exit)" = 0 ] && [ "$3" = 1 ] && [ "$(cat $T/c1.exit)" = 0 ] && python3 "$HERE/analyze.py" "$T/out.raw" | tr '\n' ' ' | grep -q "^1000 48000" && ok "playing and recording at the same time: the sound out is exact (48000 frames of 1000) and the recording is contiguous" || bad "both: $r $(python3 $HERE/analyze.py $T/out.raw | tr '\n' ' ') $(cat $T/r1.log $T/c1.log)"

run_case evil
grep -q "closed by vaudio" $T/evil6.log && grep -q "closed by vaudio" $T/evil7.log && grep -q "still open" $T/evil8.log && grep -q "xrun=1 run=0" $T/evil8.log && ok "hostile recording clients: a ring position that makes no sense gets the client dropped, a 1-frame window gets an overrun, nothing crashes" || bad "evil: $(cat $T/evil6.log $T/evil7.log $T/evil8.log)"
[ "$(cat $T/r1.exit)" = 0 ] && [ "$(frames r1.raw)" -ge 24000 ] && [ "$(cat $T/server.exit)" = "server exit 0" ] && ok "and a good recording works afterwards; vaudio ends normally" || bad "after evil: $(cat $T/r1.log $T/server.exit)"

echo "recording: $pass passed, $fail failed"
[ "$fail" = 0 ]
