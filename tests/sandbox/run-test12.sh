#!/bin/sh
# (2026-11-12, XWayland step 4) Who may reach the X server (maintainer: only apps whose .app file says x11 = yes).
#  vinit as process 1 (as in tests/vinit/socket-test.sh) with a service file like Xwayland's (a new user, groups, socket-group,
#  socket-link):
#   V1 the socket is root's, group x11 (19998), 0660; the link /tmp/.X11-unix/X0 points at it, in a folder of root's (0755)
#   V2 the service's user is made when vinit starts listening, before the first connection (vcomp looks for it at its start)
#   V3 the service runs as that user with the extra group gpu (19999) and nothing else
#   V4 a program of another user cannot connect, directly or through the link; with the group x11 it can
#  vapp (as in run-test11.sh), with a stand-in X server listening on /run/xwayland/X0 (root:x11 0660) and vinit's link:
#   A1 a sandboxed app with x11 = yes: DISPLAY=:0, groups apps gpu x11, the server at /tmp/.X11-unix/X0 (its only way to it)
#   A2 a sandboxed app without: no DISPLAY, groups apps gpu, no X socket anywhere in its sandbox
#   A3 a trusted app without x11: the socket is there, but connecting is refused (Permission denied), also through the link
#   A4 a trusted app with x11 = yes: DISPLAY=:0, connects through the link and directly
# Needs the test root of the other sandbox tests (README; the stand-in one works). Its /etc/passwd, /etc/group and
# /etc/voidix are replaced by copies for the test (vinit adds a user). Takes about 15 s.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
T=$V/work/t12; rm -rf $T; mkdir -p $T/state $T/etcv/services $T/h12; chmod 755 $T/h12
OUT=/tmp/claude-0/t12; mkdir -p $OUT; rm -f $OUT/*
mkdir -p "$V/work/core" /etc/voidix
rsync -a --delete "$REPO/core/vinit/" "$V/work/core/vinit/"
rsync -a --delete "$REPO/core/vapp/" "$V/work/core/vapp/"
cp "$REPO/tests/vinit/sockserv.c" $T/
chroot "$V" /usr/bin/env -i PATH=/usr/bin /bin/sh -c 'cd /work/t12 &&
  cc -O1 -g -Wall -Wextra -Wno-unused-result -Wno-missing-field-initializers -std=gnu11 -o vinit /work/core/vinit/main.c /work/core/vinit/service.c /work/core/vinit/launch.c &&
  cc -O2 -Wall -Wextra -Wno-unused-result -Wno-missing-field-initializers -std=gnu11 -o vapp /work/core/vapp/vapp.c &&
  cc -O1 -o sockserv sockserv.c' > $OUT/cc.log 2>&1
# A small user list of its own (the workspace's has a service user numbered 999, after which vinit finds no free number)
printf 'root:x:0:0:root:/root:/bin/sh\nnobody:x:65534:65534:nobody:/nonexistent:/usr/bin/false\n' > $T/passwd
printf 'root:x:0:\nnogroup:x:65534:\n' > $T/group
cat > $T/etcv/services/texw <<'X'
about = test 12: a service like Xwayland's
run = /work/t12/sockserv echo
user = vxtest12
groups = gpu
restart = no
socket = /run/xwayland/X0
socket-group = x11
socket-mode = 0660
socket-link = /tmp/.X11-unix/X0
X
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
[ ! -s $OUT/cc.log ] && ok "vinit and vapp compile without warnings" || bad "compile: $(head -5 $OUT/cc.log)"

# ---- vinit ----
LOG=$OUT/vinit.log
unshare -p -f -m -u sh -c "
	mount --make-rprivate /
	mount --bind $T/passwd $V/etc/passwd; mount --bind $T/group $V/etc/group; mount --bind $T/etcv $V/etc/voidix
	mount -t tmpfs dev $V/dev && for n in null zero urandom random full tty; do cp -a /dev/\$n $V/dev/; done; : > $V/dev/kmsg
	mount -t proc proc $V/proc
	exec chroot $V /work/t12/vinit" > $LOG 2>&1 &
sleep 1.5
PID1=$(pgrep -f "^/work/t12/vinit" | tail -1)
[ -z "$PID1" ] && PID1=$(pgrep -f "chroot $V /work/t12/vinit" | tail -1)
IN() { nsenter -t "$PID1" -m -p -r --wd=/ -u /usr/bin/env -C / -i PATH=/usr/bin "$@"; }
[ "$(IN stat -c '%u:%g %a' /run/xwayland/X0 2>&1)" = "0:19998 660" ] && ok "V1: the socket is root's, group x11, 0660" || bad "V1 socket: $(IN stat -c '%u:%g %a' /run/xwayland/X0 2>&1)"
[ "$(IN stat -c '%u %a %F' /tmp/.X11-unix 2>&1)" = "0 755 directory" ] && [ "$(IN readlink /tmp/.X11-unix/X0)" = /run/xwayland/X0 ] &&
	ok "V1: /tmp/.X11-unix/X0 links to it, in a folder of root's that only root can add to" || bad "V1 link: $(IN ls -la /tmp/.X11-unix 2>&1 | tr '\n' ' ')"
IN grep -q '^vxtest12:' /etc/passwd && IN /work/t12/vinit status | grep texw | grep -q "on demand" &&
	ok "V2: the service's user exists before the first connection (made when vinit started listening)" || bad "V2: $(IN grep vxtest12 /etc/passwd) $(IN /work/t12/vinit status | grep texw)"
a=$(IN /work/t12/sockserv client /run/xwayland/X0 2>&1)
spid=${a##* }
st=$(IN cat /proc/$spid/status 2>/dev/null | grep -E '^(Uid|Groups)' | tr -s '\t ' ' ' | tr '\n' '|')
uid=$(IN grep '^vxtest12:' /etc/passwd | cut -d: -f3)
case "$a" in "hello from"*) ;; *) bad "V3: no answer: $a";; esac
[ "$st" = "Uid: $uid $uid $uid $uid|Groups: 19999 |" ] && ok "V3: the service runs as its user ($uid) with the extra group gpu only" || bad "V3: '$st' (user $uid)"
r1=$(IN setpriv --reuid=20077 --regid=20077 --clear-groups /work/t12/sockserv client /run/xwayland/X0 2>&1)
r2=$(IN setpriv --reuid=20077 --regid=20077 --clear-groups /work/t12/sockserv client /tmp/.X11-unix/X0 2>&1)
r3=$(IN setpriv --reuid=20077 --regid=20077 --groups=19998 /work/t12/sockserv client /tmp/.X11-unix/X0 2>&1)
printf "%s\n%s\n" "$r1" "$r2" | grep -c "Permission denied" | grep -q '^2$' && ok "V4: another user cannot connect, directly or through the link" || bad "V4: '$r1' / '$r2'"
case "$r3" in "hello from"*) ok "V4: with the group x11 it can ($r3)";; *) bad "V4 with x11: $r3";; esac
IN cat /dev/kmsg > $OUT/kmsg.log 2>&1
kill -TERM "$PID1" 2>/dev/null; sleep 1

# ---- vapp ----
A=$V/usr/share/apps
PY=$(readlink -f /usr/bin/python3)              # (the host's python3 is a link through /etc/alternatives, which no sandbox has)
cat > $T/h12/x12.py <<'PY'
import os, socket, sys
r = ['display=' + os.environ.get('DISPLAY', '')]
st = open('/proc/self/status').read()
r.append('groups=' + ' '.join(sorted(st.split('Groups:')[1].split('\n')[0].split())))
for p in ['/tmp/.X11-unix/X0', '/run/xwayland/X0']:
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(3)
    try:
        s.connect(p)
        r.append(p + ' ' + s.recv(64).decode())
    except Exception as e:
        r.append(p + ' ' + type(e).__name__)
    s.close()
open(sys.argv[1], 'w').write('\n'.join(r) + '\n')
PY
printf "name = X11 sandboxed\ncommand = $PY -I /home/app/Downloads/x12.py /home/app/Downloads/x12s.txt\nx11 = yes\n" > $A/x12s.app
printf "name = Plain sandboxed\ncommand = $PY -I /home/app/Downloads/x12.py /home/app/Downloads/p12s.txt\n" > $A/p12s.app
printf "name = X11 trusted\ncommand = $PY -I /work/t12/h12/Downloads/x12.py /work/t12/h12/Downloads/x12t.txt\nx11 = yes\n" > $A/x12t.app
printf "name = Plain trusted\ncommand = $PY -I /work/t12/h12/Downloads/x12.py /work/t12/h12/Downloads/p12t.txt\n" > $A/p12t.app
printf 'x12t\np12t\n' > $T/etcv/trusted
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind $T/passwd $V/etc/passwd; mount --bind $T/group $V/etc/group; mount --bind $T/etcv $V/etc/voidix
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mount -t tmpfs tmp $V/tmp; chmod 1777 $V/tmp
mkdir -m 755 $V/tmp/.X11-unix; ln -s /run/xwayland/X0 $V/tmp/.X11-unix/X0
mkdir -p $V/sys/fs/cgroup/vxtest/apps
python3 -I - $V/run/xwayland/X0 <<'PY' &
import os, socket, sys
p = sys.argv[1]
os.makedirs(os.path.dirname(p), exist_ok=True)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.bind(p); os.chown(p, 0, 19998); os.chmod(p, 0o660); s.listen(8); s.settimeout(12)
while True:
    try:
        c, _ = s.accept()
    except Exception:
        break
    c.sendall(b'x-server'); c.close()
PY
XS=\$!
sleep 0.5
mkdir -p $T/h12/Downloads
E='/usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/work/t12/h12 VAPP_STATE=/work/t12/state'
cp $T/h12/x12.py $T/h12/Downloads/
chroot $V \$E /work/t12/vapp x12s || echo vapp-x12s-exit=\$?
chroot $V \$E /work/t12/vapp p12s || echo vapp-p12s-exit=\$?
chroot $V \$E /work/t12/vapp x12t || echo vapp-x12t-exit=\$?
chroot $V \$E /work/t12/vapp p12t || echo vapp-p12t-exit=\$?
sleep 3
for a in x12s p12s x12t p12t; do cp $T/h12/Downloads/\$a.txt $OUT/ 2>/dev/null; cp $V/run/vapp/\$a.log $OUT/ 2>/dev/null; echo 1 > $V/sys/fs/cgroup/vxtest/apps/\$a/cgroup.kill 2>/dev/null; done
kill \$XS 2>/dev/null
sleep 0.5
" > $OUT/vapp.log 2>&1
want() { [ "$(tr '\n' '|' < $OUT/$1.txt 2>/dev/null)" = "$2" ] && ok "$3" || bad "$3: '$(tr '\n' '|' < $OUT/$1.txt 2>&1)' $(tail -2 $OUT/$1.log 2>/dev/null | tr '\n' ' ')"; }
want x12s "display=:0|groups=19998 19999 20000|/tmp/.X11-unix/X0 x-server|/run/xwayland/X0 FileNotFoundError|" \
	"A1: a sandboxed app with x11 = yes: DISPLAY=:0, groups apps gpu x11, the X server at /tmp/.X11-unix/X0 only"
want p12s "display=|groups=19999 20000|/tmp/.X11-unix/X0 FileNotFoundError|/run/xwayland/X0 FileNotFoundError|" \
	"A2: a sandboxed app without: no DISPLAY, groups apps gpu, no X socket in its sandbox"
want p12t "display=|groups=19999 20000|/tmp/.X11-unix/X0 PermissionError|/run/xwayland/X0 PermissionError|" \
	"A3: a trusted app without x11: refused (Permission denied), directly and through the link"
want x12t "display=:0|groups=19998 19999 20000|/tmp/.X11-unix/X0 x-server|/run/xwayland/X0 x-server|" \
	"A4: a trusted app with x11 = yes: DISPLAY=:0, reaches the X server"
rm -f $A/x12s.app $A/p12s.app $A/x12t.app $A/p12t.app
echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
