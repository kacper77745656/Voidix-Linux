#!/bin/sh
# Screen Recorder's Audio Recorder page end to end (2026-12-19): the real vsnip in hh, a private vaudio that writes to a file
# instead of the speakers, a test app that plays a counting pattern. Clicks "Audio Recorder", Start, Stop; the WAV in
# Gallery/Audio/Recordings must hold the speakers' sound bit for bit. Pictures of both new pages are kept.
# usage: sh tests/vcomp-headless/recorder-audio.sh   (B: the bd.sh work copy, default ~/vwork/plain)
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
B=${B:-$HOME/vwork/plain}
T=$(mktemp -d /tmp/voidix-recorder-audio.XXXXXX)
echo "Pictures in $T"
cc -O1 -Wall -Wextra -std=gnu11 -o "$T/vaudio" "$REPO/core/vaudio/vaudio.c" -lasound
cc -O1 -Wall -std=gnu11 -o "$T/mon" "$REPO/tests/audio/mon.c"
python3 -I - "$T/pat.raw" <<'PY'
import struct, sys
open(sys.argv[1], 'wb').write(b''.join(struct.pack('<hh', i % 32000, -(i % 32000)) for i in range(48000)))
PY
mkdir -p "$T/trusted.d" "$T/sock" "$T/home" "$T/look"
echo testapp > "$T/trusted"; echo 0 > "$T/mic"
printf 'anim off\n' > "$T/look/look"
"$T/vaudio" --listen "$T/va" --sink "$T/out.raw" --playing "$T/playing" --recording "$T/recording" --mic "$T/mic" \
	--trusted-dir "$T/trusted.d" --trusted-file "$T/trusted" --idle-ms 6000 --linger-ms 300 --app testapp > "$T/vaudio.log" 2>&1 &
vp=$!
trap 'kill $vp 2>/dev/null || true' EXIT
# window 582x360 at 429,270 on 1440x900; the page choice is y 57..91 in three parts; Start/Stop at 21,255 150x34
cat > "$T/script" <<SCRIPT
400 click 720 344
600 move 5 5
700 rshot $T/video.ppm
800 click 900 344
1000 move 5 5
1100 rshot $T/sound.ppm
1200 click 525 542
2600 move 5 6
2700 rshot $T/during.ppm
4200 click 525 542
4400 move 5 5
4500 rshot $T/after.ppm
4700 quit
SCRIPT
HH_GPU_TEX=1 HH_LOOK="$T/look" "$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" 1440 900 > "$T/hh.log" 2>&1 &
hp=$!
for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$T/sock/wayland-0" ] && break; sleep 0.05; done
XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" HOME="$T/home" VAUDIO_SOCKET="$T/va" VSNIP_DEBUG=1 \
	timeout 10 "$B/desktop/vapps/vsnip" > "$T/app.log" 2>&1 &
ap=$!
sleep 1.9
"$T/mon" "$T/va" play "$T/pat.raw"
wait "$hp"
wait "$ap"
w="$T/home/Gallery/Audio/Recordings/Recording 1.wav"
[ -f "$w" ] || { echo "FAIL no recording; app log:"; cat "$T/app.log"; exit 1; }
# started at 1.2 s, the sound at about 1.9 s, stopped at 4.2 s
python3 -I "$REPO/tests/audio/wavcheck.py" "$w" "$T/out.raw" 0.3 1.2 2.6 3.4
echo "Audio Recorder end to end passed"
