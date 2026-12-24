#!/bin/sh
# (2026-12-24) vapp notes the first process of a sandbox in /run/vapp/ID.pid. A second start of the app and the compositor find the
# running sandbox through it. The first process moves the root of everything in its mount namespace (pivot_root), vapp's own too, so
# a note written after that lands inside the sandbox and is lost: the next start then ended a running app instead of joining it.
# A preloaded library holds vapp back for 0.3 s just before it writes the note, so that a wrong order shows every time.
#   1 the note is there and names the sandbox's first process, for an app without the internet and for one with it
#   2 a second start of an app with `join = yes` joins the running sandbox and the first copy lives on
#   3 the same without the delay, STARTS times in a row, with the processors busy
# Usage: sh tests/sandbox/pid-file.sh   (as root, on Voidix; about 30 s). VAPP=FILE tests another vapp (a control: an old one fails
# 1 and 2). STARTS (default 100).
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /var/tmp/pidfile.XXXXXX); CG=/sys/fs/cgroup/apps-pidfile; N=${STARTS:-100}; load=
finish() {
	[ -n "$load" ] && kill $load 2> /dev/null
	for i in piddeny pidallow; do [ -e $CG/$i ] && echo 1 > $CG/$i/cgroup.kill; done
	sleep 0.3
	for i in piddeny pidallow; do rmdir $CG/$i/net $CG/$i 2> /dev/null; rm -rf /run/vapp/$i.*; done
	rmdir $CG 2> /dev/null; rm -rf "$T"
}
trap finish EXIT
V=${VAPP:-$T/vapp}
[ -n "${VAPP:-}" ] || cc -O2 -Wall -std=gnu11 -o $T/vapp $REPO/core/vapp/vapp.c || { echo "FAIL: vapp does not build"; exit 1; }
cat > $T/late.c <<'C'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
int open(const char *p, int flags, ...)
{
	va_list a;
	va_start(a, flags);
	int mode = flags & O_CREAT ? va_arg(a, int) : 0;
	va_end(a);
	size_t n = strlen(p);
	if ((flags & O_CREAT) && n > 4 && !strcmp(p + n - 4, ".pid")) usleep(300000);
	return ((int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open"))(p, flags, mode);
}
C
cc -O2 -shared -fPIC -o $T/late.so $T/late.c || { echo "FAIL: the delay does not build"; exit 1; }
mkdir -p $T/state $T/apps $T/etc $T/home
printf 'piddeny deny\npidallow allow\n' > $T/etc/network
for i in piddeny pidallow; do printf 'name = Note\ncommand = /usr/bin/sleep 20\njoin = yes\n' > $T/apps/$i.app; done
start() { env ${LATE:+LD_PRELOAD=$LATE} VAPP_NET_ETC=$T/etc VAPP_STATE=$T/state VAPP_APPS=$T/apps VAPP_HOME=$T/home VAPP_CGROUP=$CG $V $1 2> /dev/null; }
end() { echo 1 > $CG/$1/cgroup.kill; while grep -q . $CG/$1/cgroup.procs; do sleep 0.02; done; }
noted() { p=$(cat /run/vapp/$1.pid 2> /dev/null) && [ "$(cat /proc/$p/comm 2> /dev/null)" = vapp-init ]; }
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }

apps=piddeny
if [ -c /dev/net/tun ] && [ -x /usr/bin/pasta ]; then apps="piddeny pidallow"; else echo "skip: no /dev/net/tun or pasta: only the app without the internet"; fi
for i in $apps; do
	LATE=$T/late.so
	rm -f /run/vapp/$i.pid /run/vapp/$i.log
	start $i || { bad "$i does not start: $(tail -2 /run/vapp/$i.log)"; continue; }
	sleep 0.5
	noted $i && ok "1 $i: the note names the sandbox's first process" || bad "1 $i: the note is $(cat /run/vapp/$i.pid 2>&1)"
	first=$(grep -l '^sleep$' $(sed 's|.*|/proc/&/comm|' $CG/$i/cgroup.procs) 2> /dev/null | head -1)
	start $i; sleep 0.5
	n=$(cat $(sed 's|.*|/proc/&/comm|' $CG/$i/cgroup.procs) 2> /dev/null | grep -c '^sleep$')
	[ -e "$first" ] && [ "$n" = 2 ] && ok "2 $i: the second start joined the first" || bad "2 $i: $(grep -a 'ended it' /run/vapp/$i.log || echo "$n copies run")"
	end $i
done

LATE=
for k in 1 2 3 4 5 6 7 8; do (while :; do :; done) & load="$load $!"; done
for i in $apps; do
	lost=0 k=0
	while [ $k -lt $N ]; do
		k=$((k+1)); rm -f /run/vapp/$i.pid; start $i
		[ -s /run/vapp/$i.pid ] || lost=$((lost+1))
		end $i
	done
	[ $lost = 0 ] && ok "3 $i: $N starts on a busy computer, every note there" || bad "3 $i: $lost of $N notes lost"
done
echo "$pass ok, $fail failed"
[ $fail = 0 ]
