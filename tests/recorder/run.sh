#!/bin/sh
# The Screen Recorder's file-making code on the real GPU, natively on Voidix (no compositor, no dev root). See README.
#   usage: sh tests/recorder/run.sh [full]   (full adds 2880x1800 at 120 Hz for 10 s: about 30 s and 13 MB)
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=$REPO/desktop/vapps
T=$(mktemp -d /tmp/voidix-recorder.XXXXXX)
trap 'rm -rf "$T"' EXIT
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
cc -O2 -Wall -Wextra -I "$V" -o "$T/flac-test" "$REPO/tests/recorder/flac-test.c" "$V/rec_flac.c" -lFLAC -lm || exit 1
cc -O2 -Wall -Wextra -o "$T/flac-tone" "$REPO/tests/recorder/flac-tone.c" -lFLAC -lm || exit 1
cc -O2 -Wall -Wextra -I "$V" -o "$T/enc-test" "$REPO/tests/recorder/enc-test.c" "$V/rec_video.c" "$V/rec_h264.c" "$V/rec_mp4.c" \
	"$V/rec_flac.c" -lva -lva-drm -lopenh264 -lEGL -lGLESv2 -lgbm -lm || exit 1

r=$("$T/flac-test" "$T/t.flac" 2>&1) && ok "FLAC: $(echo "$r" | tail -1)" || bad "FLAC: $r"

# WxHxPICTURESxFPS: a small picture, one that is not a multiple of 16 (cropping), and with "full" the panel's own mode
cases="640x360x60x60 1366x770x300x60"
[ "${1:-}" = full ] && cases="$cases 2880x1800x1200x120"
for c in $cases; do
	set -- $(echo "$c" | tr x ' ')
	m="$T/$1x$2.mp4"
	r=$("$T/enc-test" "$1" "$2" "$3" "$4" "$m" 2>&1) && ok "GPU H.264 $1x$2 at $4 Hz: $(echo "$r" | tail -1)" || { bad "encode $1x$2: $(echo "$r" | tail -3)"; continue; }
	r=$(python3 -I "$REPO/tests/recorder/mp4check.py" "$m" "$m.h264" "$m.flac" 2>&1) && ok "MP4 $1x$2: $(echo "$r" | tail -1)" || bad "MP4 $1x$2: $r"
	r=$("$T/flac-tone" "$m.flac" 2>&1) && ok "sound track $1x$2: $(echo "$r" | tail -1)" || bad "sound track $1x$2: $r"
done
echo "$pass ok, $fail failed"
[ $fail = 0 ]
