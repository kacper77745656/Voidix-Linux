#!/bin/sh
# Rate conversion through the real plug-ins and mixer, on a private socket and into a file. Runs natively on Voidix, all
# cases at once (about 5 s). PLUGINS=DIR and CONFIG=FILE test packaged files; VAUDIO=FILE another mixer.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d "${TMPDIR:-/tmp}/voidix-rate.XXXXXX")
trap 'rm -rf "$T"' EXIT
cc -O2 -Wall -o "$T/rate" "$R/tests/audio/rate.c" -lasound -lm
if [ -z "${VAUDIO:-}" ]; then VAUDIO=$T/vaudio; cc -O2 -o "$VAUDIO" "$R/core/vaudio/vaudio.c" -lasound; fi
if [ -z "${PLUGINS:-}" ]; then
  PLUGINS=$T/plugins; mkdir "$PLUGINS"
  for p in pcm rate; do cc -O2 -fPIC -DPIC -shared -o "$PLUGINS/libasound_module_${p}_voidix.so" "$R/core/vaudio/${p}_voidix.c" -lasound -lm; done
fi
{ grep -v '/etc/' /usr/share/alsa/alsa.conf > "$T/alsa.conf"; } # only its defaults: ours is added below
printf 'pcm_type.voidix { lib "%s/libasound_module_pcm_voidix.so" }\n' "$PLUGINS" > "$T/asound.conf"
cat "${CONFIG:-$R/core/vaudio/asound.conf}" >> "$T/asound.conf"

# case NAME "PLAY ARGUMENTS" "CHECK" ARGUMENTS...
one() {
  name=$1 args=$2 how=$3; shift 3
  D=$(mktemp -d "$T/case.XXXXXX")
  "$VAUDIO" --listen "$D/sock" --sink32 "$D/out" --playing "$D/playing" --recording "$D/recording" --idle-ms 300 --linger-ms 100 > "$D/log" 2>&1 &
  server=$!
  while [ ! -S "$D/sock" ]; do sleep .02; done
  if ALSA_PLUGIN_DIR=$PLUGINS ALSA_CONFIG_PATH=$T/asound.conf VAUDIO_SOCKET=$D/sock "$T/rate" play $args 2> "$D/err" &&
     wait "$server" && r=$("$T/rate" "$how" "$D/out" "$@"); then echo "ok   $name: $r"; else echo "FAIL $name: ${r:-} $(cat "$D/err")"; fi
}
{
  # rate, bits, period, Hz, dBFS, seconds
  one "48000 is not touched"            "48000 32 2400 1000 -6 1.2"   check 1000 -6 .001 -170 &
  one "44100, 1 kHz"                    "44100 32 2205 1000 -6 1.2"   check 1000 -6 .01 -130 &
  one "44100, 10 kHz"                   "44100 32 2205 10000 -6 1.2"  check 10000 -6 .01 -120 &
  one "44100, 18 kHz"                   "44100 32 2205 18000 -6 1.2"  check 18000 -6 .01 -115 &
  one "44100, 20 kHz"                   "44100 32 2205 20000 -6 1.2"  check 20000 -6 .05 -115 &
  one "44100, odd period (1024)"        "44100 32 1024 10000 -6 1.2"  check 10000 -6 .01 -110 &
  one "44100, 24-bit detail at -100 dB" "44100 32 2205 1000 -100 1.2" check 1000 -100 .1 -140 &
  one "44100, 16-bit file"              "44100 16 2205 1000 -6 1.2"   check 1000 -6 .01 -95 &
  one "88200, 20 kHz"                   "88200 32 4410 20000 -6 1.2"  check 20000 -6 .05 -115 &
  one "96000, 20 kHz"                   "96000 32 4800 20000 -6 1.2"  check 20000 -6 .05 -115 &
  one "88200, 30 kHz does not fold back" "88200 32 4410 30000 -6 1.2" silent -110 &
  one "44100, odd period, table between" "44100 32 4000 10000 -6 1.2" check 10000 -6 .01 -100 &
  one "22050, 5 kHz"                    "22050 32 1102 5000 -6 1.2"   check 5000 -6 .01 -110 &
  wait
} > "$T/results"
sort "$T/results"
[ "$(grep -c '^ok' "$T/results")" = 13 ] && echo "PASS: rate conversion" || { echo "FAIL: rate conversion"; exit 1; }
