#!/bin/sh
# Two songs in a row through a private mixer: the first must come out bit for bit and run into the second without a gap,
# and the second, a float file 3.5 dB over full scale, must be held below it instead of being cut off flat. About 6 s.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmusic}
T=$(mktemp -d /tmp/vmusic-level.XXXXXX)
mkdir "$T/sock" "$T/Downloads" "$T/trusted.d"
cc -O2 -o "$T/vaudio" core/vaudio/vaudio.c -lasound
cc -O2 -fPIC -DPIC -shared -o "$T/mod.so" core/vaudio/pcm_voidix.c -lasound
printf 'pcm_type.voidix { lib "%s/mod.so" }\n' "$T" > "$T/alsa"
cat core/vaudio/asound.conf >>"$T/alsa"
python3 - "$T" <<'PY'
import math,struct,sys,wave
root=sys.argv[1]
data=b''.join(struct.pack('<ii', 0x12340000+i, -0x12340000-i) for i in range(72000))
open(root+'/expected','wb').write(data)
with wave.open(root+'/Downloads/A.wav','wb') as w:
 w.setparams((2,4,48000,0,'NONE',''))
 w.writeframes(data)
loud=b''.join(struct.pack('<ff',v,-v) for v in (1.5*math.cos(i*2*math.pi*997/48000) for i in range(48000)))
open(root+'/Downloads/B.wav','wb').write(b'RIFF'+struct.pack('<I',36+len(loud))+b'WAVEfmt '+
 struct.pack('<IHHIIHH',16,3,2,48000,384000,8,32)+b'data'+struct.pack('<I',len(loud))+loud)
PY
"$T/vaudio" --listen "$T/va" --sink32 "$T/out" --app vmusic --playing "$T/playing" --recording "$T/recording" --trusted-dir "$T/trusted.d" --trusted-file "$T/trusted" --idle-ms 600 --linger-ms 300 > "$T/va.log" 2>&1 &
sp=$!
trap 'kill "$sp" 2>/dev/null || true; wait "$sp" || true; rm -rf "$T"' EXIT
# Both are in the library; the space bar plays the first.
printf 'V-Music 2\nS\t0\t0\t%s\nS\t0\t0\t%s\n' "$T/Downloads/A.wav" "$T/Downloads/B.wav" >"$T/.vmusic-library-v2"
printf '500 key 57\n4300 chord 29 17\n4500 quit\n' >"$T/script"
HH_LOOK="$T" "$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" 1440 900 >"$T/hh.log" 2>&1 &
hp=$!
sleep .15
VAUDIO_SOCKET="$T/va" HOME="$T" XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T" ALSA_CONFIG_PATH="$T/alsa" timeout 6 "$APP" >"$T/log" 2>&1 &
ap=$!
wait "$hp"
wait "$ap"
python3 - "$T" <<'PY'
from pathlib import Path
import array,sys
t=Path(sys.argv[1])
out=(t/'out').read_bytes()
first=(t/'expected').read_bytes()
at=out.find(first)
assert at>=0 and at%8==0, 'the first song changed'
v=array.array('i',out[at+len(first):])
l,r=v[0:96000:2],v[1:96000:2]
assert len(l)==48000, f'only {len(l)} frames after the first song'
assert l[0]>.9*2**31, 'a gap between the songs'
assert all(a==-b for a,b in zip(l,r)), 'left and right moved apart'
peak=max(map(abs,l))
assert .99*2**31<peak<2**31-1, f'peak {peak/2**31:.4f}'
flat=max(sum(1 for x in l[i:i+48] if abs(x)>.9999*2**31) for i in range(0,48000,48))
assert flat<=6, f'{flat} of 48 samples are flat at the top'
print('V-Music: exact first song, no gap, loud song held below full scale without flat tops')
PY
