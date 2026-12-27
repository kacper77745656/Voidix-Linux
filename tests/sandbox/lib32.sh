#!/bin/bash
# 32-bit programs (2026-12-25): an app that brings lib32/ can start them, any other app cannot, and the limit of open files may be
# raised as games do. A game sees /dev/ntsync (Windows games), another app does not. Runs the built core/vapp/vapp as root with its own home, /run/vapp and control group; nothing of the running
# system is changed. About 3 seconds.
#   usage: bash tests/sandbox/lib32.sh      USR: a /usr of voidix-core 0.55 or later (default /usr); LIB32: a folder with 32-bit
#                                           libraries (default /var/apps/steam/lib32); VAPP: the program to test
R=$(cd "$(dirname "$0")/../.." && pwd); USR=${USR:-/usr} LIB32=${LIB32:-/var/apps/steam/lib32} VAPP=${VAPP:-$R/core/vapp/vapp}
[ -x "$VAPP" ] || { echo "build core first"; exit 1; }
[ -d "$USR/lib32" ] || { echo "$USR has no lib32 folder: it is older than voidix-core 0.55"; exit 1; }
[ -f "$LIB32/ld-linux.so.2" ] || { echo "no 32-bit libraries in $LIB32"; exit 1; }
T=$(mktemp -d /var/tmp/lib32-test.XXXXXX); chmod 755 "$T"; CG=/sys/fs/cgroup/lib32-test-$$
trap 'for g in $CG/*/; do echo 1 > $g/cgroup.kill; done 2>/dev/null; sleep 0.2; find $CG -depth -type d -exec rmdir {} \; 2>/dev/null; rm -rf "$T"' EXIT
mkdir -p "$T"/{home/Downloads,state,run,etc,none} "$CG"
for a in with32 without32; do
	mkdir -p "$T/apps/$a/bin"
	cat > "$T/apps/$a/bin/run" <<'X'
#!/bin/bash
{ /lib/ld-linux.so.2 --version | head -1; echo "soft $(ulimit -Sn)"; ulimit -n 500000 && echo "raised to $(ulimit -n)"
touch /usr/lib32/x && echo writable; [ -e /dev/ntsync ] && echo ntsync; echo end; } > ~/out 2>&1
X
	chmod 755 "$T/apps/$a/bin/run"; printf 'name = %s\ncommand = /var/apps/%s/bin/run\n' $a $a > "$T/apps/$a.app"
done
cp -r "$LIB32" "$T/apps/with32/lib32"; echo 'cpu = game' >> "$T/apps/with32.app"
mkdir "$T/dev"          # (a /dev of its own for the test: this kernel may not have the device)
pass=0 fail=0
ok() { if eval "$2"; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1"; sed 's/^/     /' "$T"/home/.apps/*/out; fi; }
for a in with32 without32; do
	unshare -m bash -c "mount --make-rprivate / && mount --bind '$USR' /usr && mount --bind '$T/run' /run/vapp &&
		mount -t tmpfs -o dev none '$T/dev' && cp -a /dev/null /dev/zero /dev/full /dev/random /dev/urandom /dev/tty /dev/dri '$T/dev/' && touch '$T/dev/ntsync' && mount --bind '$T/dev' /dev && env -i PATH=/usr/bin VAPP_HOME='$T/home' \
		VAPP_STATE='$T/state' VAPP_ADDONS='$T/apps' VAPP_APPS='$T/none' VAPP_NET_ETC='$T/etc' VAPP_CGROUP='$CG' '$VAPP' $a"
	for _ in $(seq 30); do grep -q '^end' "$T/home/.apps/$a/out" 2>/dev/null && break; sleep 0.1; done
done
W=$T/home/.apps/with32/out N=$T/home/.apps/without32/out
ok "an app with lib32 starts a 32-bit program" 'grep -q "^ld.so (GNU libc)" $W'
ok "it cannot change those libraries" '! grep -q writable $W && [ ! -e $T/apps/with32/lib32/x ]'
ok "an app without lib32 cannot start one" 'grep -q "No such file" $N && ! grep -q "GNU libc" $N && grep -q "^end" $N'
ok "1024 open files to begin with, and more when it asks" 'grep -q "^soft 1024" $W && grep -q "^raised to 500000" $W'
ok "only a game sees /dev/ntsync" 'grep -q "^ntsync" $W && ! grep -q "^ntsync" $N'
echo "$pass passed, $fail failed"; [ $fail = 0 ]
