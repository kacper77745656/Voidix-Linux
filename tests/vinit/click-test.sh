#!/bin/sh
# A clicked power off or restart counts as a good start (click-test.c), as process 1 of its own PID and mount namespace, where /var/lib and
# the control groups are empty: nothing of this computer is reached. As root; about 5 seconds.   sh tests/vinit/click-test.sh
set -u
R=$(cd "$(dirname "$0")/../.." && pwd)
B=$(mktemp -d /tmp/click-test.XXXXXX); trap 'rm -rf "$B"' EXIT
cc -O1 -g -Wall -Wextra -Wno-unused-result -Wno-clobbered -std=gnu11 ${CFLAGS:-} -DBUILD_TIME=1796083200LL -DAGAIN_S=2 -I"$R/core/vinit" -I"$R/core/lib" -o "$B/click-test" \
	"$R/tests/vinit/click-test.c" "$R/core/vinit/service.c" "$R/core/vinit/launch.c" "$R/core/vinit/stop.c" || exit 1
unshare --pid --mount --fork --mount-proc sh -c "mount --make-rprivate / && mount -t tmpfs t /sys/fs/cgroup && mount -t tmpfs t /run && mount -t tmpfs t /var/lib && exec '$B/click-test'"
