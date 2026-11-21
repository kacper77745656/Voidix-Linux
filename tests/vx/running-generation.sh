#!/bin/sh
# (2026-11-21) vx finds the running generation by itself: with no VOIDIX_GENERATION in the environment (a shell started from the
# terminal has none) the folder mounted at /usr is the running one, and `vx gen list` says "running now" for it, so the cleanup
# after an update can never delete it. Builds gen.c with a one-line main and runs it in a throwaway root in a mount namespace.
# Needs root. Checks: 1 the mounted version is found, 2 the environment variable still wins, 3 nothing mounted: none is "running".
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /tmp/vx-running.XXXXXX)
printf '#include "vx.h"\nint main(void) { return gen_list(""); }\n' > $T/main.c
gcc -O1 -static -std=gnu11 -I$REPO/vx/src -o $T/gentest $T/main.c $REPO/vx/src/gen.c $REPO/vx/src/util.c || exit 1
R=$T/root
mkdir -p $R/var/lib/vx/generations/1 $R/var/lib/vx/generations/2 $R/var/lib/vx/generations/3 $R/usr $R/bin
printf 'current = 3\nprevious = 2\ntries = 0\nfailed = 0\n' > $R/var/lib/vx/boot
cp $T/gentest $R/bin/
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
a=$(unshare -m sh -c "mount --bind $R/var/lib/vx/generations/2 $R/usr && chroot $R /bin/gentest")
b=$(unshare -m sh -c "mount --bind $R/var/lib/vx/generations/2 $R/usr && env VOIDIX_GENERATION=1 chroot $R /bin/gentest")
c=$(chroot $R /bin/gentest)
echo "$a" | grep -q '^ *2 .*running now' && ! echo "$a" | grep -q '^ *[13] .*running now' && ok "the version mounted at /usr is the running one" || bad "mounted: $a"
echo "$b" | grep -q '^ *1 .*running now' && ! echo "$b" | grep -q '^ *2 .*running now' && ok "VOIDIX_GENERATION still wins" || bad "env: $b"
echo "$c" | grep -q 'running now' && bad "nothing mounted: $c" || ok "nothing mounted: no version is called running"
echo "$pass passed, $fail failed"
echo "(the throwaway root $T is left in /tmp; delete it by hand)"
[ $fail = 0 ]
