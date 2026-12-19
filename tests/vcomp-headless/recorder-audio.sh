#!/bin/sh
# Screen Recorder's Audio Recorder page end to end (2026-12-19): the real vsnip in hh, a private vaudio that writes to a file
# instead of the speakers, a test app that plays a counting pattern. Clicks "Audio Recorder", Start, Stop; the WAV in
# Gallery/Audio/Recordings must hold the speakers' sound bit for bit. Pictures of both new pages are kept.
# MINIMIZE=1 checks suspension and the installed ALSA plug-in. STALL=1 deliberately overruns the monitor ring.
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
open(sys.argv[1], 'wb').write(b''.join(struct.pack('<hh', i % 32000, -(i % 32000)) for i in range(96000)))
PY
mkdir -p "$T/trusted.d" "$T/sock" "$T/home" "$T/look"
echo snipping > "$T/trusted"; echo 0 > "$T/mic"
printf 'anim off\n' > "$T/look/look"
"$T/vaudio" --listen "$T/va" --sink "$T/out.raw" --playing "$T/playing" --recording "$T/recording" --mic "$T/mic" \
	--trusted-dir "$T/trusted.d" --trusted-file "$T/trusted" --idle-ms 6000 --linger-ms 300 --app snipping > "$T/vaudio.log" 2>&1 &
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
4700 click 525 542
4900 move 5 5
5000 rshot $T/after.ppm
5200 click 525 542
6000 click 525 542
7400 quit
SCRIPT
# With MINIMIZE=1 give the recorder a test uid and a mock cgroup so hh applies the desktop freeze rules.
case "${BITS:-24}" in
	16) sed -i '/1100 rshot/a 1150 click 525 455' "$T/script" ;;
	24) ;;
	32) sed -i '/1100 rshot/a 1150 click 900 455' "$T/script" ;;
	*) echo "invalid WAV precision"; exit 1 ;;
esac
set -- "${VSNIP:-$B/desktop/vapps/vsnip}"
if [ "${MINIMIZE:-0}" = 1 ]; then
	mkdir -p "$T/apps/snipping"
	echo 0 > "$T/apps/snipping/cgroup.freeze"
	echo 'snipping 20002' > "$T/uids"
	: > "$T/background"
	export VCOMP_APPS_CGROUP="$T/apps" VCOMP_APPS_UIDS="$T/uids" VCOMP_BACKGROUND="$T/background"
	export VCOMP_PLAYING="$T/no-players" VCOMP_RECORDING="$T/recording"
	cp "$1" "$T/vsnip"
	chmod 711 "$T" "$T/sock"
	chown 20002 "$T/home"
	set -- chroot --userspec=20002:20002 --groups=20002 / "$T/vsnip"
	sed -i '/1200 click/a 1400 chord 125 108
	/2700 rshot/a 4100 chord 56 15
	/6000 click/a 6200 chord 125 108' "$T/script"
fi
HH_GPU_TEX=1 HH_LOOK="$T/look" "$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" 1440 900 > "$T/hh.log" 2>&1 &
hp=$!
for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$T/sock/wayland-0" ] && break; sleep 0.05; done
[ "${MINIMIZE:-0}" != 1 ] || chmod 666 "$T/sock/wayland-0"
XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" HOME="$T/home" VAUDIO_SOCKET="$T/va" VSNIP_DEBUG=1 \
	timeout 10 sh -c 'echo $$ > "$0"; exec "$@"' "$T/recorder.pid" "$@" > "$T/app.log" 2>&1 &
ap=$!
sleep 1.9
if [ "${STALL:-0}" = 1 ]; then
	# timeout's only child is our isolated recorder.
	child=$(cat "$T/recorder.pid")
	kill -STOP "$child"
	(sleep 1.5; kill -CONT "$child") &
fi
if [ "${MINIMIZE:-0}" = 1 ]; then
	VAUDIO_SOCKET="$T/va" aplay -q -D voidix -t raw -f S16_LE -r 48000 -c 2 "$T/pat.raw"
else
	"$T/mon" "$T/va" play "$T/pat.raw"
fi
if [ "${MINIMIZE:-0}" = 1 ]; then
	grep -qx snipping "$T/recording"
	grep -qx 0 "$T/apps/snipping/cgroup.freeze" || { echo "FAIL recorder frozen during capture"; exit 1; }
	sleep 3
	grep -qx 1 "$T/apps/snipping/cgroup.freeze" || { echo "FAIL idle recorder stayed awake"; exit 1; }
fi
wait "$hp"
wait "$ap"
w="$T/home/Gallery/Audio/Recordings/Recording 1.wav"
[ -f "$w" ] || { echo "FAIL no recording; app log:"; cat "$T/app.log"; exit 1; }
# started at 1.2 s, the sound at about 1.9 s, stopped at 4.7 s
if [ "${STALL:-0}" = 1 ]; then
	grep -Fq "Audio dropped. Saved incomplete clip" "$T/app.log"
else
	python3 -I "$REPO/tests/audio/wavcheck.py" "$w" "$T/out.raw" 0.3 1.2 3.1 3.9
	python3 -I - "$w" "$T/pat.raw" "${BITS:-24}" <<'PY'
import pathlib, struct, sys
wav = pathlib.Path(sys.argv[1]).read_bytes()
bits = int(sys.argv[3])
assert struct.unpack_from("<H", wav, 70)[0] == bits
raw = pathlib.Path(sys.argv[2]).read_bytes()
wide = b"".join(b"\0" * (bits // 8 - 2) + raw[i:i+2] for i in range(0, len(raw), 2))
assert wide in wav[80:]
PY
fi
grep -Fq 'No sound detected. Recording 2.wav is silent.' "$T/app.log"
python3 -I - "$T/home/Gallery/Audio/Recordings/Recording 2.wav" <<'PY'
import sys, wave
with wave.open(sys.argv[1]) as w:
    assert 0.5 < w.getnframes() / w.getframerate() < 1.1
    assert not any(w.readframes(w.getnframes()))
PY
echo "Audio Recorder end to end passed"
