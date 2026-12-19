#!/bin/sh
# Play, pause and resume a 32-bit pattern through a private mixer.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmusic}
T=$(mktemp -d /tmp/vmusic-mixer.XXXXXX)
mkdir "$T/sock" "$T/Downloads" "$T/trusted.d"
cc -O2 -o "$T/vaudio" core/vaudio/vaudio.c -lasound
cc -O2 -fPIC -DPIC -shared -o "$T/mod.so" core/vaudio/pcm_voidix.c -lasound
printf 'pcm_type.voidix { lib "%s/mod.so" }\n' "$T" > "$T/alsa"
cat core/vaudio/asound.conf >>"$T/alsa"
python3 - "$T" <<'PY'
import sys,struct,wave
root=sys.argv[1]
data=b''.join(struct.pack('<ii', 0x12340000+i, -0x12340000-i) for i in range(96000))
open(root+'/expected','wb').write(data)
with wave.open(root+'/Downloads/Song.wav','wb') as w:
 w.setparams((2,4,48000,0,'NONE',''))
 w.writeframes(data)
PY
"$T/vaudio" --listen "$T/va" --sink32 "$T/out" --app vmusic --playing "$T/playing" --recording "$T/recording" --trusted-dir "$T/trusted.d" --trusted-file "$T/trusted" --idle-ms 600 --linger-ms 300 > "$T/va.log" 2>&1 &
sp=$!
trap 'kill "$sp" 2>/dev/null || true; wait "$sp" || true; rm -rf "$T"' EXIT
cat >"$T/script" <<END
500 shot $T/one.ppm
700 key 57
1000 shot $T/two.ppm
1300 shot $T/three.ppm
1450 key 57
1900 shot $T/four.ppm
3700 chord 29 17
3900 quit
END
HH_LOOK="$T" "$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" 1440 900 >"$T/hh.log" 2>&1 &
hp=$!
sleep .15
VAUDIO_SOCKET="$T/va" HOME="$T" XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T" ALSA_CONFIG_PATH="$T/alsa" timeout 5 "$APP" "$T/Downloads/Song.wav" >$T/log 2>&1 &
ap=$!
wait "$hp"
wait "$ap"
python3 - "$T" <<'PY'
from pathlib import Path
import sys
t=Path(sys.argv[1])
data=(t/'out').read_bytes()
expected=(t/'expected').read_bytes()
# Exclude the silence the mixer writes while idle. Every source frame
# should appear once, including the transition through pause and resume.
assert b''.join(data[i:i+8] for i in range(0,len(data),8) if data[i:i+8]!=bytes(8))==expected
assert (t/"two.ppm").read_bytes()==(t/"three.ppm").read_bytes()
assert (t/"two.ppm").read_bytes()!=(t/"four.ppm").read_bytes()
assert (t/'one.ppm').read_bytes()!=(t/'two.ppm').read_bytes()
print('V-Music pause, resume and 96,000 stereo frames passed')
PY
