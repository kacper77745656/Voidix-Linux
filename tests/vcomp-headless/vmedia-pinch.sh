#!/bin/sh
# Two fingers on the touchpad zoom V-Media around the pointer: a cut made close up lands on the frame under it, and pinching
# back shows the whole song, no further. Ctrl and two fingers do the same. A window that closes in the middle of a pinch leaves the desktop and the next window working.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-pinch.XXXXXX)
trap 'rm -rf "$T"' EXIT
mkdir "$T/Downloads" "$T/look" "$T/run"
printf 'palette 4\nanim off\n' > "$T/look/look"
echo 'pcm.!default { type null }' > "$T/alsa"
python3 - "$T" <<'PY'
import struct,sys,wave
with wave.open(f'{sys.argv[1]}/Downloads/A.wav','wb') as w:
    w.setparams((2,2,48000,0,'NONE',''))
    w.writeframes(struct.pack("<hh",1000,-1000)*96000)
PY
s=${HH_SCALE:-1}
# The row starts at x 479 and is 678 wide. The second window opens 40 further right and down.
cat >"$T/script" <<END
400 move 1000 380
500 pinch 2.8284
700 key 46
800 click 800 380
1000 move 700 380
1100 pinch 0.01
1300 move 620 380
1400 click 600 380
1500 key 46
1700 chord 29 31
1900 key 28
2300 pinchbegin
2350 pinchto 2
2400 chord 29 17
2700 pinchto 3
2750 pinchend
3600 move 1040 420
3700 pinch 2.8284
3900 key 46
4000 click 840 420
4050 key 46
4100 keydown 29
4120 fingers 0 90
4140 fingers 0 90
4160 fingers 0 90
4180 keyup 29
4200 key 46
4250 click 640 420
4280 key 46
4400 chord 29 31
4600 key 28
5000 chord 29 17
5300 info
5500 quit
END
HH_LOOK="$T/look" "$B/hh" "$T/run" /usr/share/fonts/inter "$T/script" "$((1440*s))" "$((900*s))" >"$T/hh.log" 2>&1 &
hp=$!
sleep .15
start() { HOME="$T" XDG_RUNTIME_DIR="$T/run" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" ALSA_CONFIG_PATH="$T/alsa" timeout 9 "$APP" "$T/Downloads/A.wav"; }
start
mv "$T/Downloads/Song.vmedia" "$T/first.vmedia"
start
wait "$hp"
grep -q '^hh: 0 windows' "$T/hh.log"
python3 - "$T/first.vmedia" "$T/Downloads/Song.vmedia" <<'PY'
import struct,sys
def clips(path):
    data=open(path,'rb').read()
    n=struct.unpack_from('<qq',data,4)[1]
    first=3+2+4+20+64+8+9*21
    return sorted(struct.unpack_from('<7q',data,4+(first+7*i)*8)[1:4] for i in range(n))
def frame(x,left=0,span=96000): return left+(x-479)*span/678
# Fingers 2.83 times as far apart show an eighth of the song around x 1000, which keeps its place.
close=frame(800,frame(1000)-(1000-479)*12000/678,12000)
got=[c[0] for c in clips(sys.argv[1])]
assert len(got)==3 and got[0]==0,got
assert abs(got[1]-frame(600))<=142 and abs(got[2]-close)<=20,(got,frame(600),close)
got=[c[0] for c in clips(sys.argv[2])]
assert len(got)==3 and abs(got[1]-frame(600))<=142 and abs(got[2]-close)<=20,(got,frame(600),close)
print('Pinch to zoom, back to the whole song and a window closed during a pinch passed')
PY
