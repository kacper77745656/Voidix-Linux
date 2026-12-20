#!/bin/sh
# Create a song without source audio, edit independent tracks and split at the pointer.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-tracks.XXXXXX)
trap 'rm -rf "$T"' EXIT
mkdir "$T/Downloads" "$T/look"
printf 'palette 4\nanim off\n' > "$T/look/look"
echo 'pcm.!default { type null }' > "$T/alsa"
export ALSA_CONFIG_PATH="$T/alsa"
s=${HH_SCALE:-1}
desktop() {
    run="$T/$1"
    mkdir "$run"
    HH_LOOK="$T/look" "$B/hh" "$run" /usr/share/fonts/inter "$T/script" "$((1440*s))" "$((900*s))" >"$T/hh.log" 2>&1 &
    hp=$!
    sleep .15
    shift
    HOME="$T" XDG_RUNTIME_DIR="$run" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" timeout 8 "$APP" "$@" &
    ap=$!
    wait "$hp"
    wait "$ap"
    grep -q '^hh: 0 windows' "$T/hh.log"
}
cat >"$T/script" <<END
400 click 795 482
680 click 590 366
870 click 540 344
990 click 540 344
1160 click 495 495
1460 click 320 289
1700 click 590 518
2070 click 540 459
2190 click 540 459
2380 click 498 608
2490 click 318 701
2650 click 518 240
2800 move 570 337
3100 click 570 337
3400 chord 29 42 31
3600 key 28
4000 click 1110 195
4200 key 28
4750 chord 29 17
4900 info
5050 quit
END
desktop before
mv "$T/Downloads/Edited.wav" "$T/before.wav"
python3 - "$T" <<'PY'
import pathlib, struct, sys, wave
root=pathlib.Path(sys.argv[1])
data=(root/'Downloads/Song.vmedia').read_bytes()
assert data[:4]==b'VMP4'
def fields(offset, n):
    return struct.unpack_from('<'+'q'*n, data, 4+offset*8)
assert fields(0, 3)==(2, 3, 120)
# Track count, clip count, tempo, effects, and the legacy pattern precede track sequences.
offset=3+2+4+20+9+64+8
assert fields(offset, 3)==(1, 1, 1)
assert fields(offset+266, 3)==(2, 1, 1<<39)
# Each sequence has type, octave, 256 steps and eight bar assignments.
# The mixer metadata follows the two sequences and precedes the clip records.
offset+=2*266+9*(5+16)
clips=[fields(offset+i*7, 7) for i in range(3)]
assert clips[0][0]==clips[1][0]==0 and clips[2][0]==1
assert clips[0][1]==0 and clips[0][3]==clips[1][1]==clips[1][2]
assert clips[0][3]==round((570-479)*384000/678)
assert clips[0][3]+clips[1][3]==96000
with wave.open(str(root/'before.wav'),'rb') as w:
    assert w.getparams()[:4]==(2,3,48000,96000)
    assert any(w.readframes(6000))
PY
cat >"$T/script" <<END
650 click 1110 195
900 key 28
1400 chord 29 17
1600 info
1800 quit
END
desktop after "$T/Downloads/Song.vmedia"
cmp "$T/before.wav" "$T/Downloads/Edited.wav"
echo 'V-Media Add, beat and piano tracks, pointer split and portable project round trip passed'
