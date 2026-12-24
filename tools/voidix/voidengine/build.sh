#!/bin/sh
set -eu
out=${1:?Output directory required}
mkdir -p "$out"
out=$(cd "$out" && pwd)
cd "$(dirname "$0")"
deps=${AUDIO_DEPS:-/usr}
apps=../../../desktop/vapps
compile_voidengine() {
    c++ -D__STDC_CONSTANT_MACROS -std=c++17 -O3 -Wall -Wextra -D_GLIBCXX_ASSERTIONS \
        -I"$apps" -idirafter "$deps/include" "$@"
}
compile_voidengine -c pitch.cpp -o "$out/pitch.o"
compile_voidengine test.cpp "$out/pitch.o" -o "$out/test"
"$out/test"
compile_voidengine quality.cpp "$out/pitch.o" -o "$out/quality"
"$out/quality"
compile_voidengine pulse.cpp "$out/pitch.o" -o "$out/pulse"
"$out/pulse"
compile_voidengine vowels.cpp "$out/pitch.o" -o "$out/vowels"
"$out/vowels"
compile_voidengine compare.cpp "$out/pitch.o" m88.cpp \
    -L"$deps/lib" -Wl,-rpath-link,"$deps/lib" -lavfilter -lavutil -o "$out/compare"
compile_voidengine score.cpp -o "$out/score"
