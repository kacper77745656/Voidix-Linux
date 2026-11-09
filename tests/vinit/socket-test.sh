#!/bin/sh
# vinit's socket activation, with the real vinit as process 1 of a private process and mount namespace inside the dev
# root: a service with `socket =` is not started at boot, starts on the first connection (the socket arrives as
# descriptor 3), is waited for again when it ends, and a service that fails at once is not restarted in a tight loop.
# Also the whole sound path: an app's ALSA plug-in -> vinit starts vaudio -> mixed sound in a file.
#   usage: tests/vinit/socket-test.sh
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
W=$V/work/vi
mkdir -p "$W" "$V/work/core" "$V/etc/voidix/services"
rsync -a --delete "$REPO/core/vinit/" "$V/work/core/vinit/"
cp "$REPO/tests/vinit/sockserv.c" "$W/"
chroot "$V" /usr/bin/env -i PATH=/usr/bin /bin/sh -c 'cd /work/vi && cc -O1 -g -o vinit /work/core/vinit/main.c /work/core/vinit/service.c /work/core/vinit/launch.c 2>&1 | grep -v "warning\|note:\|~\|^ *[0-9]* |\|^In \|inlined\|\.\.\.\.\.\." ; cc -O1 -g -o sockserv sockserv.c' || exit 1
# the test services (in /etc/voidix/services, which replaces the package's files of the same name)
S=$V/etc/voidix/services
rm -f $S/tecoh $S/tecrash $S/testuck $S/vaudio
cat > $S/tecoh <<'X'
about = test: answers on its socket
run = /work/vi/sockserv echo
socket = /run/tecoh/sock
restart = no
X
cat > $S/tecrash <<'X'
about = test: fails at once
run = /work/vi/sockserv crash
socket = /run/tecrash/sock
restart = no
X
cat > $S/testuck <<'X'
about = test: ignores SIGTERM
run = /work/vi/sockserv stuck
restart = no
X
cat > $S/vaudio <<'X'
about = sound mixer (test: sound goes to a file)
run = /work/va/vaudio --sink /tmp/out.raw --playing /run/vaudio/playing --idle-ms 2500 --linger-ms 300
socket = /run/vaudio/sock
socket-type = seqpacket
socket-mode = 0666
restart = no
X
mkdir -p "$V/tmp/vi" && rm -f "$V/tmp/out.raw"
LOG=$V/tmp/vi.log
rm -f $LOG
# vinit as process 1 (new process, mount and host-name namespaces; a private /dev whose /dev/kmsg is a plain file, so its log can be read)
unshare -p -f -m -u sh -c "
	mount --make-rprivate /
	mount -t tmpfs dev $V/dev && for n in null zero urandom random full tty; do cp -a /dev/\$n $V/dev/; done; : > $V/dev/kmsg
	mount -t proc proc $V/proc
	exec chroot $V /work/vi/vinit" > $LOG 2>&1 &
sleep 1.5
PID1=$(pgrep -f "chroot $V /work/vi/vinit|^/work/vi/vinit" | tail -1)
[ -z "$PID1" ] && PID1=$(pgrep -f "/work/vi/vinit" | tail -1)
IN() { nsenter -t "$PID1" -m -p -r --wd=/ -u /usr/bin/env -C / -i PATH=/usr/bin VAUDIO_SOCKET=/run/vaudio/sock "$@"; }
count() { IN /bin/sh -c "n=0; for c in /proc/[0-9]*/comm; do [ \"\$(cat \$c 2>/dev/null)\" = '$1' ] && n=\$((n+1)); done; echo \$n"; }
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }

IN /work/vi/vinit status | grep -E "tecoh|vaudio|tecrash" | tr -s ' ' | grep -c "on demand" | grep -q '^3$' && ok "the three socket services wait 'on demand' after boot" || { bad "status: $(IN /work/vi/vinit status)"; }
[ "$(count sockserv)" = 1 ] && [ "$(count vaudio)" = 0 ] && ok "none of them runs yet (only the plain test service does)" || bad "processes running at boot"
a=$(IN /work/vi/sockserv client /run/tecoh/sock)
echo "$a" | grep -q "^hello from" && ok "the first connection starts the service and it answers ($a)" || bad "first connection: $a"
IN /work/vi/vinit status | grep tecoh | grep -q running && ok "status shows it running" || bad "status after connect: $(IN /work/vi/vinit status | grep tecoh)"
b=$(IN /work/vi/sockserv client /run/tecoh/sock)
[ "$a" = "$b" ] && ok "a second connection while it runs goes to the same process" || bad "second connection: $a / $b"
sleep 2.5
IN /work/vi/vinit status | grep tecoh | grep -q "on demand" && ok "when it ends, vinit listens again (on demand)" || bad "after end: $(IN /work/vi/vinit status | grep tecoh)"
c=$(IN /work/vi/sockserv client /run/tecoh/sock)
echo "$c" | grep -q "^hello from" && [ "$c" != "$a" ] && ok "the next connection starts it again as a new process ($c)" || bad "restart: $c"

# a service that fails at once: connection stays pending; starts are spaced out (1 s, 2 s, ...), not a tight loop
IN /bin/sh -c '/work/vi/sockserv client /run/tecrash/sock >/dev/null 2>&1 &'
sleep 6
n=$(IN cat /dev/kmsg | grep -c "started tecrash")
[ "$n" -ge 2 ] && [ "$n" -le 4 ] && ok "a service that fails at once is started $n times in 6 s (backed off, not a loop)" || bad "tecrash started $n times"

# the sound path through the real plug-in
IN /work/va/client -l 1000 -t 1 > $V/tmp/vi/c1.log 2>&1
grep -q "^played 48000 frames" $V/tmp/vi/c1.log && ok "an app's sound: plug-in -> vinit starts vaudio -> played ($(grep played $V/tmp/vi/c1.log))" || bad "sound path: $(cat $V/tmp/vi/c1.log)"
sleep 4.5
IN /work/vi/vinit status | grep vaudio | grep -q "on demand" && ok "vaudio ended by itself and vinit waits for the next app" || bad "vaudio after idle: $(IN /work/vi/vinit status | grep vaudio)"
IN /work/va/client -l 2000 -t 0.5 > $V/tmp/vi/c2.log 2>&1
grep -q "^played 24000 frames" $V/tmp/vi/c2.log && ok "a second app later: vaudio is started again" || bad "second sound: $(cat $V/tmp/vi/c2.log)"
sleep 4
IN cat /tmp/out.raw > $V/tmp/vi/out.raw
r=$(python3 "$REPO/tests/audio/analyze.py" $V/tmp/vi/out.raw | tr '\n' ' ')
[ "$r" = "1000 48000 0 14400 2000 24000 0 14400 " ] && ok "the mixed sound of both apps is in the file, exactly" || bad "sound file: $r"

# stop / start by hand
IN /work/vi/vinit stop tecoh; sleep 0.5
IN /work/vi/vinit status | grep tecoh | grep -q stopped && ok "vinit stop holds an idle socket service" || bad "stop: $(IN /work/vi/vinit status | grep tecoh)"
IN /work/vi/vinit start tecoh; sleep 0.5
IN /work/vi/vinit status | grep tecoh | grep -q "on demand" && [ "$(count sockserv)" = 1 ] && ok "vinit start puts it back to 'on demand' without starting it" || bad "start: $(IN /work/vi/vinit status | grep tecoh) sockserv=$(count sockserv)"
IN /work/vi/sockserv client /run/tecoh/sock | grep -q "^hello from" && ok "and the next connection starts it" || bad "start"

# a service that ignores SIGTERM is ended the hard way 5 s after `vinit stop`
IN /work/vi/vinit status | grep testuck | grep -q running && ok "the stuck test service runs" || bad "testuck: $(IN /work/vi/vinit status | grep testuck)"
IN /work/vi/vinit stop testuck; sleep 2
IN /work/vi/vinit status | grep testuck | grep -q running && ok "2 s after vinit stop it is still there (it ignores the request)" || bad "testuck after 2 s: $(IN /work/vi/vinit status | grep testuck)"
sleep 4
IN /work/vi/vinit status | grep testuck | grep -q stopped && IN cat /dev/kmsg | grep -q "testuck did not end when asked" && ok "after 5 s vinit ends it, and says so in the log" || bad "testuck after 6 s: $(IN /work/vi/vinit status | grep testuck)"

kill -TERM "$PID1" 2>/dev/null; sleep 1
rm -f $S/tecoh $S/tecrash $S/testuck $S/vaudio
echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
