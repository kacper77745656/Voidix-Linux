#!/bin/sh
# Build and run the tests of the Writer document (desktop/vapps/wdoc.c) with the address and undefined-behaviour checkers.
set -e
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../../desktop/vapps
out=${TMPDIR:-/tmp}/wdoc-tests
gcc -std=gnu11 -g -O1 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$src" -I"$src/../vkit" -o "$out" "$here/wdoc-tests.c" "$src/wdoc.c" "$src/steps.c"
"$out"
