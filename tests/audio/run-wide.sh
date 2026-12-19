#!/bin/sh
# Preserve 32-bit samples through the mixer and monitor and export 24/32-bit WAV.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /tmp/voidix-wide.XXXXXX)
mkdir "$T/trusted.d"
echo testapp > "$T/trusted"
if [ -z "${VAUDIO:-}" ]; then
  cc -O2 -Wall -Wextra -std=gnu11 -o "$T/vaudio" "$R/core/vaudio/vaudio.c" -lasound
  VAUDIO="$T/vaudio"
fi
cc -O2 -Wall -std=gnu11 -o "$T/mon" "$R/tests/audio/mon.c"
cc -O2 -Wall -std=gnu11 -I"$R/core" -o "$T/wavrec" "$R/tests/audio/wavrec.c" "$R/desktop/vapps/rec_sound.c"
python3 - "$T/pat.raw" <<'PY'
import struct, sys
open(sys.argv[1], 'wb').write(b''.join(struct.pack('<ii', 0x12340000+i, -0x12340000-i) for i in range(48000)))
PY
"$VAUDIO" --listen "$T/sock" --sink32 "$T/out.raw" --sink-chunk 137 --app testapp --playing "$T/playing" --recording "$T/recording"   --trusted-dir "$T/trusted.d" --trusted-file "$T/trusted" --idle-ms 600 --linger-ms 300 > "$T/server.log" 2>&1 &
sp=$!
trap 'kill "$sp" 2>/dev/null || true' EXIT
sleep .2
"$T/mon" "$T/sock" listen32 "$T/heard.raw" 2.5 > "$T/batches" &
l=$!
VAUDIO_SOCKET="$T/sock" "$T/wavrec" "$T/24.wav" 2.5 24 > "$T/24.log" &
a=$!
VAUDIO_SOCKET="$T/sock" "$T/wavrec" "$T/32.wav" 2.5 32 > "$T/32.log" &
b=$!
sleep .3
"$T/mon" "$T/sock" play32 "$T/pat.raw"
wait "$l"; wait "$a"; wait "$b"; wait "$sp"
cmp "$T/heard.raw" "$T/out.raw"
python3 - "$T" <<'PY'
import pathlib, struct, sys
p = pathlib.Path(sys.argv[1])
raw = (p / 'pat.raw').read_bytes()
assert raw in (p / 'out.raw').read_bytes()
for bits in (24, 32):
    wav = (p / f'{bits}.wav').read_bytes()
    assert struct.unpack_from('<HHIIHH', wav, 56) == (1, 2, 48000, 48000 * bits // 4, bits // 4, bits)
    assert struct.unpack_from('<I', wav, 76)[0] == len(wav) - 80
    if bits == 24:
        src = b''.join((min(8388607, (v[0]+128)>>8) & 0xffffff).to_bytes(3, 'little')
                       for v in struct.iter_unpack('<i', raw))
    else:
        src = raw
    assert src in wav[80:], f'{bits}-bit data changed'
print('PASS: 32-bit mixer and monitor are bit-exact; 24/32-bit WAV exports preserve the expected precision')
PY
