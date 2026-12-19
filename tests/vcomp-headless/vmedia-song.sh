#!/bin/sh
# Save an arrangement, remove its source, then render twice from the project.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-song.XXXXXX)
trap 'rm -rf "$T"' EXIT
mkdir "$T/Downloads" "$T/look"
printf 'palette 4\nanim off\n' > "$T/look/look"
python3 - "$T" <<'PY'
import sys,wave,struct
with wave.open(sys.argv[1]+'/Downloads/A.wav','wb') as w:
    w.setparams((2,2,48000,0,'NONE',''))
    w.writeframes(struct.pack('<hh',1000,-1000)*96000)
PY
s=${HH_SCALE:-1}
desktop() {
 mkdir "$T/$1"
 HH_LOOK="$T/look" "$B/hh" "$T/$1" /usr/share/fonts/inter "$T/script" "$((1440*s))" "$((900*s))" >"$T/hh.log" 2>&1 &
 hp=$!
 sleep .15
 HOME="$T" XDG_RUNTIME_DIR="$T/$1" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" timeout 7 "$APP" "$T/Downloads/$2" &
 ap=$!
 wait "$hp"
 wait "$ap"
 grep -q '^hh: 0 windows' "$T/hh.log"
}
cat >"$T/script" <<END
480 click 318 287
730 click 510 290
1050 click 790 410
1220 chord 29 48
1450 click 804 248
1700 click 549 706
1850 click 445 351
2020 click 665 701
2150 click 535 365
2300 click 786 702
2440 click 585 341
2670 chord 29 42 31
2940 key 28
3300 chord 29 31
3530 key 28
4050 chord 29 17
4250 info
4450 quit
END
desktop before A.wav
test -s "$T/Downloads/Song.vmedia"
mv "$T/Downloads/Edited.wav" "$T/before.wav"
rm "$T/Downloads/A.wav"
cat >"$T/script" <<END
650 chord 29 31
900 key 28
1400 chord 29 17
1600 info
1800 quit
END
desktop after Song.vmedia
cmp "$T/before.wav" "$T/Downloads/Edited.wav"
python3 - "$T" <<'PY'
import sys,wave,struct
with wave.open(sys.argv[1]+'/before.wav','rb') as w:
    assert w.getnframes()==96000
    samples=w.readframes(96000)
    assert samples[:4]==struct.pack('<hh',2000,-2000)
    assert len(set(samples))>64
    assert samples[-4:]==struct.pack("<hh",1000,-1000)
print('Multitrack, crossfade, sequencer and project round trip passed')
PY
