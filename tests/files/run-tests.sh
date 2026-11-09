#!/bin/sh
# Tests of the files app's file operations. Usage: tests/files/run-tests.sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${TMPDIR:-/tmp}/voidix-fops-test-bin
cc -Wall -Wextra -Wno-unused-result -Wno-format-truncation -std=gnu11 -O1 -fsanitize=address,undefined -o "$OUT" "$HERE/fops-tests.c" "$HERE/../../desktop/vapps/fops.c"
exec "$OUT"
