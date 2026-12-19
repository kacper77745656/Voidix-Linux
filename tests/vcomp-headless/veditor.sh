#!/bin/sh
# Open a stereo 24-bit WAV, preview a selection into an isolated ALSA file,
# delete the selection, undo, redo, export and compare every retained byte.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/veditor}
T=$(mktemp -d /tmp/veditor.XXXXXX)
trap 'rm -rf "$T"' EXIT
mkdir "$T/sock" "$T/Downloads" "$T/look"
printf 'palette 4\nanim off\n' > "$T/look/look"
cat > "$T/audio.conf" <<END
pcm.null { type null }
pcm.!default { type file slave.pcm "null" file "$T/preview" format "raw" }
END
python3 - "$T" <<'PY'
import sys,wave
with wave.open(sys.argv[1]+'/Downloads/Test.wav','wb') as f:
    f.setparams((2,3,48000,0,'NONE',''))
    f.writeframes(bytes(range(256))*2250)
PY
cat > "$T/script" <<END
400 chord 29 24
650 click 520 290
950 down 510 410
1050 move 930 410
1150 up
1300 key 57
1550 key 111
1750 chord 29 44
1950 chord 29 21
2150 chord 29 31
2400 key 28
2750 chord 29 17
2950 info
3150 quit
END
s=${HH_SCALE:-1}
HH_LOOK="$T/look" "$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" "$((1440*s))" "$((900*s))" >"$T/hh.log" 2>&1 &
hp=$!
sleep .15
HOME="$T" XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" ALSA_CONFIG_PATH="$T/audio.conf" timeout 5 "$APP" &
ap=$!
wait "$hp"
wait "$ap"
grep -q '^hh: 0 windows' "$T/hh.log"
python3 - "$T" <<'PY'
from pathlib import Path
import wave,sys
root=Path(sys.argv[1])
def pcm(name):
    with wave.open(str(root/'Downloads'/name),'rb') as f:
        assert f.getparams()[:3]==(2,3,48000)
        return f.readframes(f.getnframes())
src=pcm('Test.wav')
a,b=[6*round((x-295)*96000/850) for x in (510,930)]
assert pcm('Edited.wav')==src[:a]+src[b:]
assert (root/'preview').read_bytes()==b''.join(b'\0'+src[i:i+3] for i in range(a,b,3))
print('V-Editor preview and export passed')
PY
