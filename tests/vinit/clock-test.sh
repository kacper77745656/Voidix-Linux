#!/bin/sh
# Builds and runs clock-test.c (vinit's start-up clock) in its own mount namespace with a fresh /run and /var/lib.
# The build time is fixed at 2026-12-01 00:00 UTC. Needs root and a built core (make in core/ first).   sh tests/vinit/clock-test.sh
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CORE=$HERE/../../core
OUT=$(mktemp -d)
cc -O1 -Wall -Wno-unused-result -std=gnu11 -DBUILD_TIME=1796083200LL -I"$CORE/vinit" -I"$CORE/lib" \
	-o "$OUT/clock-test" "$HERE/clock-test.c" "$CORE/vinit/service.o" "$CORE/vinit/launch.o" "$CORE/vinit/stop.o" || exit 1
unshare -m sh -c "mount -t tmpfs t /run && mount -t tmpfs t /var/lib && mkdir /var/lib/vtime && exec '$OUT/clock-test'"
rc=$?
rm -rf "$OUT"
exit $rc
