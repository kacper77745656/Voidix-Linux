#!/bin/sh
# Open a stereo 24-bit WAV, preview a selection into an isolated ALSA file,
# delete the selection, undo, redo, export and compare every retained byte.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia.XXXXXX)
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
550 click 520 290
680 click 333 700
780 click 540 700
$(if [ "${FX:-0}" = eq ]; then
cat <<'EQ'
850 click 472 560
980 click 342 630
1110 down 819 636
1200 move 790 636
1280 up
1370 key 57
EQ
elif [ "${FX:-0}" = 1 ]; then
cat <<'FXSCRIPT'
950 down 482 626
1070 move 490 626
1160 up
1300 key 57
FXSCRIPT
elif [ "${CONTEXT_DELETE:-0}" = 1 ]; then
cat <<'CONTEXT'
900 keydown 42
950 down 510 322
1050 move 930 322
1150 up
1190 keyup 42
1300 key 57
1490 rclick 730 367
1590 click 380 641
1750 chord 29 44
1950 chord 29 21
CONTEXT
else
cat <<'EDITS'
950 down 510 367
1050 move 930 367
1150 up
1300 key 57
1550 key 111
1750 chord 29 44
1950 chord 29 21
EDITS
fi)
2150 click 1110 195
2400 key 28
2750 chord 29 17
2860 click 485 330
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
import os,wave,sys
root=Path(sys.argv[1])
def pcm(name):
    with wave.open(str(root/'Downloads'/name),'rb') as f:
        assert f.getparams()[:3]==(2,3,48000)
        return f.readframes(f.getnframes())
src=pcm('Test.wav')
if os.getenv('FX') in ('1','eq'):
    rendered=pcm('Edited.wav')
    if os.getenv('FX')=='eq':
        assert len(rendered)==len(src) and rendered!=src
    else:
        assert len(rendered)==len(src)//2
    assert (root/'preview').read_bytes()==b''.join(b'\0'+rendered[i:i+3] for i in range(0,len(rendered),3))
    print('V-Media',os.getenv('FX'),'preview matches export')
    sys.exit()
a,b=[6*6000*round((x-479)*16/678) for x in (510,930)]
assert pcm('Edited.wav')==src[:a]+src[b:]
assert (root/'preview').read_bytes()==b''.join(b'\0'+src[i:i+3] for i in range(a,b,3))
print('V-Media preview and export passed')
PY
