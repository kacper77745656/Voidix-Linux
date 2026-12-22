#!/bin/sh
# Listening to the mix (VA_HELLO_MONITOR, 2026-12-19), run natively on Voidix (no dev root): a fresh vaudio with its own
# socket writes to a file instead of the speakers, a test app plays a counting pattern, and a listener must get exactly the
# frames the "speakers" got. See README.  usage: tests/audio/run-mon.sh
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=${TMPDIR:-/tmp}/va-mon.$$
mkdir -p "$T/trusted.d"
trap 'kill $SP 2>/dev/null; rm -rf "$T"' EXIT
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
cc -O1 -Wall -Wextra -std=gnu11 -o "$T/vaudio" "$REPO/core/vaudio/vaudio.c" -lasound || exit 1
cc -O1 -Wall -std=gnu11 -o "$T/mon" "$REPO/tests/audio/mon.c" || exit 1
cc -O2 -Wall -Wextra -std=gnu11 -o "$T/flood" "$REPO/tests/audio/flood-tests.c" || exit 1
cc -O1 -Wall -Wextra -std=gnu11 -I"$REPO/core" -o "$T/wavrec" "$REPO/tests/audio/wavrec.c" "$REPO/desktop/vapps/rec_sound.c" || exit 1
python3 - "$T/pat.raw" <<'PY'
import struct, sys
open(sys.argv[1], 'wb').write(b''.join(struct.pack('<hh', i % 32000, -(i % 32000)) for i in range(48000)))
PY
echo testapp > "$T/trusted"
echo 0 > "$T/mic"
server() {
	"$T/vaudio" --listen "$T/sock" --sink "$T/out.raw" --playing "$T/playing" --recording "$T/recording" --mic "$T/mic" \
		--trusted-dir "$T/trusted.d" --trusted-file "$T/trusted" --idle-ms 800 --linger-ms 300 "$@" > "$T/server.log" 2>&1 &
	SP=$!
	sleep 0.3
}

# a trusted app listens while another plays 1 s; the microphone is off (does not matter)
server --app testapp
"$T/mon" "$T/sock" listen "$T/heard.raw" 2.5 > "$T/batches" &
L=$!
sleep 0.3
cat "$T/recording" > "$T/rec.during"
"$T/mon" "$T/sock" play "$T/pat.raw"
wait $L
sleep 0.3
cat "$T/recording" > "$T/rec.after"
wait $SP; echo $? > "$T/exit"
cmp -s "$T/heard.raw" "$T/out.raw" && ok "the listener got exactly what the speakers got ($(($(wc -c < "$T/out.raw") / 4)) frames), with the microphone off" || bad "heard $(wc -c < "$T/heard.raw") bytes, speakers $(wc -c < "$T/out.raw")"
python3 - "$T/heard.raw" <<'PY' && ok "the pattern is all there, in order, then silence (the speakers' linger)" || bad "pattern"
import struct, sys
d = open(sys.argv[1], 'rb').read()
s = [struct.unpack_from('<hh', d, i) for i in range(0, len(d), 4)]
first = next(i for i, x in enumerate(s) if x != (0, 0)) if any(x != (0, 0) for x in s) else -1
if first < 0: sys.exit(1)
body = s[first - 1:first - 1 + 48000] if first else s[:48000]
ok = all(body[i] == (i % 32000, -(i % 32000)) for i in range(len(body))) and len(body) == 48000
sys.exit(0 if ok and all(x == (0, 0) for x in s[first - 1 + 48000:]) else 1)
PY
awk 'NR > 1 && $4 != "" { if ($4 < prev) bad = 1 } { prev = $4 } $6 != 0 { bad = 1 } END { exit bad }' "$T/batches" && [ -s "$T/batches" ] && ok "stamps move forward, no period lost (xrun 0)" || bad "stamps: $(head -3 "$T/batches")"
[ "$(cat "$T/rec.during")" = testapp ] && [ -z "$(cat "$T/rec.after")" ] && ok "/run/vaudio/recording names the listener while it listens, empty after" || bad "list: '$(cat "$T/rec.during")' '$(cat "$T/rec.after")'"
grep -q "testapp listens to the mix" "$T/server.log" && [ "$(cat "$T/exit")" = 0 ] && ok "vaudio logs the listener and ends by itself afterwards" || bad "log: $(cat "$T/server.log")"

# an app that is not trusted is refused
server --app stranger
"$T/mon" "$T/sock" listen "$T/x.raw" 0.2 > "$T/out.txt"; e=$?
wait $SP
[ $e = 3 ] && grep -q "refused errno 13" "$T/out.txt" && grep -q "stranger asked to listen to the mix: refused" "$T/server.log" && ok "an app that is not trusted is refused (EACCES)" || bad "stranger: $e $(cat "$T/out.txt")"

# with nothing playing, a listener gets nothing and the speakers stay closed
rm -f "$T/out.raw"
server --app testapp
"$T/mon" "$T/sock" listen "$T/q.raw" 0.6 > /dev/null
wait $SP
[ ! -s "$T/q.raw" ] && [ ! -s "$T/out.raw" ] && ok "nothing playing: the listener gets nothing and the speakers are never opened" || bad "quiet: $(wc -c < "$T/q.raw") $(wc -c < "$T/out.raw" 2>/dev/null)"

# the Screen Recorder's WAV (desktop/vapps/rec_sound.c): 0.6 s of nothing, then the pattern; 2.2 s in all
rm -f "$T/out.raw"
server --app testapp
VAUDIO_SOCKET="$T/sock" "$T/wavrec" "$T/rec.wav" 2.2 > "$T/wavrec.txt" &
L=$!
sleep 0.6
"$T/mon" "$T/sock" play "$T/pat.raw"
wait $L; wait $SP
r=$(python3 "$REPO/tests/audio/wavcheck.py" "$T/rec.wav" "$T/out.raw" 0.5 0.8 2.1 2.4 2>&1) && ok "$r" || bad "wav: $r $(cat "$T/wavrec.txt")"

# one app floods the mixer with messages: another app is still answered (2026-12-22)
server --app testapp
r=$("$T/flood" "$T/sock" 2>&1) && ok "$r" || bad "flood: $r"
kill $SP 2>/dev/null; wait $SP 2>/dev/null

echo "$pass ok, $fail failed"
[ $fail = 0 ]
