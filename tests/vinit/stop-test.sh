#!/bin/sh
# (2026-11-22) vinit's waiting at power off (core/vinit/stop.c): stop-test.c as process 1 of a new PID namespace.
# Usage: sh tests/vinit/stop-test.sh   (as root: unshare needs it)
R=$(cd "$(dirname "$0")/../.." && pwd)
B=$(mktemp -d /tmp/claude-0/stopt.XXXXXX)
SAN=-fsanitize=address,undefined
echo 'int main(void){return 0;}' > $B/san.c; cc $SAN -o $B/san $B/san.c 2>/dev/null || SAN=        # (Voidix has no sanitizer libraries)
cc -O1 -g -Wall -Wextra $SAN -I $R/core/vinit -I $R/core/lib -o $B/stop-test $R/tests/vinit/stop-test.c $R/core/vinit/stop.c || exit 1
ASAN_OPTIONS=detect_leaks=0 unshare --pid --fork --mount-proc $B/stop-test
