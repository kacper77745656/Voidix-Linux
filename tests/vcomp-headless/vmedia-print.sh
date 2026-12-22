#!/bin/sh
# Print the original through each pinned CLAP and compare the WAV stems.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-rack.XXXXXX)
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
python3 - "$T/Downloads/Input.wav" <<'PY'
import wave,math,struct,sys
with wave.open(sys.argv[1],'wb') as w:
    w.setparams((2,2,48000,0,'NONE',''))
    w.writeframes(b''.join(struct.pack('<hh',int(math.sin(i*.05)*6000),2000) for i in range(48000)))
PY
cat >"$T/script" <<END
510 rclick 334 342
730 click 1071 681
940 click 379 639
1600 rclick 334 342
1770 click 1071 681
1950 click 572 639
2600 rclick 334 342
2810 click 1071 681
2980 click 750 639
3710 click 1110 195
3950 click 688 487
4200 key 28
5010 chord 29 17
5230 click 487 346
5620 info
5810 quit
END
desktop before "$T/Downloads/Input.wav"
python3 - "$T/Downloads" <<'PY'
from pathlib import Path
import sys,wave,struct
d=Path(sys.argv[1])
files=sorted((d/'Edited.stems').glob('*.wav'))
assert len(files)==4,len(files)
signals=set()
for file in files:
    with wave.open(str(file)) as f:
        assert f.getnframes()==48000
        data=f.readframes(48000)
        assert max(abs(a[0]) for a in struct.iter_unpack('<h',data))>100
        signals.add(data)
assert len(signals)==4,len(signals)
print('CHOW Tape, Airwindows ToTape6 and ToVinyl4 produced distinct non-silent stems')
PY
