#!/bin/sh
# Native x86-64 developer build. Nothing is installed system-wide.
set -eu
src=$(cd "$(dirname "$0")" && pwd)
out=${VMEDIA_LIBRARY:-$HOME/vwork/vmedia-sounds}
case "$out" in /*) ;; *) out=$PWD/$out;; esac
mkdir -p "$out"
work=$(mktemp -d "$out/.build.XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
fetch() {
    curl --fail --location --silent --show-error --retry 2 -o "$1" "$2"
    printf '%s  %s\n' "$3" "$1" | sha256sum -c -
}
fetch fluid.tar.gz https://codeload.github.com/FluidSynth/fluidsynth/tar.gz/refs/tags/v2.6.4 ee31ce876b17ab2d0e65f8f53269e99994e9b0621bf870dfdd1d2da750a10f9f
fetch gcem.tar.gz https://codeload.github.com/kthohr/gcem/tar.gz/012ae73c6d0a2cb09ffe86475f5c6fba3926e200 34ab0ee87a9eb26d3087fa9b49c2572ea8ee03db0c9705b83648301a3a3fc172
fetch sfizz.tar.gz https://github.com/sfztools/sfizz/releases/download/1.2.3/sfizz-1.2.3.tar.gz a9339eac7620d7f0f6b44bdfe860680fab73e66efad4b5f15b21198dd9436822
fetch clap.tar.gz https://codeload.github.com/free-audio/clap/tar.gz/refs/tags/1.2.6 6548b5831ad9e92551c752753e535b18fead4001165ef1df8e643efefa7133b7
fetch surge.tar.gz https://github.com/surge-synthesizer/releases-xt/releases/download/1.3.4/surge-xt-linux-x86_64-1.3.4.tar.gz fdd578eea384f5ec1b40cd26936b213dc75438a18a787b21227f941d2a680ecd
fetch GeneralUser-GS.sf2 https://raw.githubusercontent.com/mrbumpy409/GeneralUser-GS/684543d5e5efaef08d02be50dcda8d552478fa60/GeneralUser-GS.sf2 9575028c7a1f589f5770fccc8cff2734566af40cd26ed836944e9a5152688cfe
for p in fluid gcem sfizz clap; do tar -xzf "$p.tar.gz"; done
mkdir surge
tar -xzf surge.tar.gz -C surge './lib/clap/Surge XT.clap' ./share/surge-xt
cmake -S fluidsynth-2.6.4 -B fb -DGCEM_INCLUDE_DIR="$PWD/gcem-012ae73c6d0a2cb09ffe86475f5c6fba3926e200/include" \
    -DCMAKE_BUILD_TYPE=Release -Denable-alsa=OFF -Denable-jack=OFF -Denable-pulseaudio=OFF \
    -Denable-libsndfile=OFF -Denable-readline=OFF -Denable-network=OFF -Denable-dbus=OFF
cmake --build fb -j"${JOBS:-4}" --target libfluidsynth
cmake -S sfizz-1.2.3 -B sb -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DSFIZZ_JACK=OFF -DSFIZZ_RENDER=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build sb -j"${JOBS:-4}" --target sfizz_shared
cc -O2 -Wall -Iclap-1.2.6/include -Ifb/include -Ifluidsynth-2.6.4/include -Isfizz-1.2.3/src \
    "$src/render.c" -Lfb/src -Lsb/library/lib -Wl,-rpath,"$PWD/fb/src:$PWD/sb/library/lib" \
    -lfluidsynth -lsfizz -ldl -lm -o render
python3 "$src/library.py" "$out"
mv GeneralUser-GS.sf2 "$out/"
