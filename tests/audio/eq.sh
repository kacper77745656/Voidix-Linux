#!/bin/sh
# The equalizer of V-Music (eq.c), or with the word `music` its history, albums file, loudness and changes of the sound
# (music.c), against the app's own objects in the work copy B (default ~/vwork/plain).
# Build the app first: sh tools/voidix/bd.sh plain vapps/vmusic
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /tmp/vmusic-eq.XXXXXX)
trap 'rm -rf "$T"' EXIT
cd "${B:-$HOME/vwork/plain}/desktop"
cc -O2 -g ${EXTRA:-} -std=gnu11 -Wall -Wno-unused-result -I../core/lib -I../core -Ivapps -Ivcomp -Ivkit -Ivshell -c -o "$T/eq.o" "$R/tests/audio/${1:-eq}.c"
# The app's own link line, with the test in the place of music.o.
link=$(make -n -W vapps/music_audio.o DEPS="${DEPS:-/usr}" CFLAGS="${EXTRA:-}" vapps/vmusic | tail -n 1)
eval "$(printf %s "$link" | sed "s|-o vapps/vmusic|-o $T/eq|; s|vapps/music\.o|$T/eq.o|")"
"$T/eq" "$T"
