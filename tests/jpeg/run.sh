#!/bin/sh
# (2026-11-22) Our JPEG reader: builds tests/jpeg/jpegtool.c with desktop/vkit/vk_jpeg.c and the memory checker, then runs
# tests/jpeg/run.py (compared with Pillow's libjpeg; Exif orientations; refused kinds; 300 damaged files). Needs Pillow.
# Usage: sh tests/jpeg/run.sh
R=$(cd "$(dirname "$0")/../.." && pwd)
B=$(mktemp -d /tmp/claude-0/jpegbin.XXXXXX)
cc -O1 -g -fsanitize=address,undefined -I$R/desktop/vkit -o $B/jpegtool $R/tests/jpeg/jpegtool.c $R/desktop/vkit/vk_jpeg.c -lm || exit 1
ASAN_OPTIONS=detect_leaks=0 python3 -I $R/tests/jpeg/run.py $B/jpegtool
