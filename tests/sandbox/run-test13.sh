#!/bin/sh
# (2026-11-20) WebKit's own sandbox inside Voidix's app sandbox: a sandboxed app (Mistral) runs bubblewrap with the arguments
# WebKit 2.54 gives it for a web page (BubblewrapLauncher.cpp: the same mounts, without the seccomp filter and the D-Bus parts).
# Mistral's first run on the laptop stopped there: "bwrap: Can't open source /dev/tty" (bwrap's --dev passes null, zero, full,
# random, urandom and tty from the sandbox's /dev into its own, and vapp gave apps no tty). Checks: with the new vapp bwrap
# starts the page's process and it sees its own /dev with tty; with the old vapp (HEAD) it fails the way the laptop showed.
# Needs the test root of the other sandbox tests (README) with bwrap in it (the workspace's own: apt install bubblewrap).
# User namespaces are refused inside a chroot, so this runs in a root made with pivot_root (as run-test9.sh).
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
OUT=/tmp/claude-0/t13; mkdir -p $OUT; rm -rf $OUT/*
[ -x "$V/usr/bin/bwrap" ] || { echo "FAIL no bwrap in the test root"; exit 1; }
mkdir -p "$V/work"
cp "$REPO/core/vapp/vapp.c" "$V/work/vapp13-new.c"
git -C "$REPO" show HEAD:core/vapp/vapp.c > "$V/work/vapp13-old.c"
cat > "$V/usr/share/apps/bw13.app" <<'X'
name = Page sandbox test
command = /usr/bin/bw13.sh
X
cat > "$V/usr/bin/bw13.sh" <<'X'
#!/bin/sh
# what WebKit's UI process does for a web page (its bwrap arguments, in order)
R=${XDG_RUNTIME_DIR:-$HOME/.cache}
/usr/bin/bwrap --unshare-uts --ro-bind /etc /etc --dev /dev --proc /proc --tmpfs /tmp --unsetenv TMPDIR \
	--dir "$R" --setenv XDG_RUNTIME_DIR "$R" --symlink ../run /var/run --symlink ../tmp /var/tmp \
	--ro-bind /sys/block /sys/block --ro-bind /sys/bus /sys/bus --ro-bind /sys/class /sys/class \
	--ro-bind /sys/dev /sys/dev --ro-bind /sys/devices /sys/devices \
	--ro-bind-try /usr/share /usr/share --ro-bind-try /usr/local/share /usr/local/share \
	--ro-bind-try /lib /lib --ro-bind-try /usr/lib /usr/lib --ro-bind-try /usr/local/lib /usr/local/lib \
	--ro-bind-try /lib64 /lib64 --ro-bind-try /usr/lib64 /usr/lib64 --ro-bind-try /usr/lib/wpe-webkit-2.0 /usr/lib/wpe-webkit-2.0 \
	--unshare-pid --unshare-net --dev-bind-try /dev/dri /dev/dri --dev-bind-try /dev/udmabuf /dev/udmabuf \
	--ro-bind /usr/bin /usr/bin \
	-- /usr/bin/sh -c 'echo "inner pid=$$ uid=$(id -u)"; ls /dev | tr "\n" " "; echo; [ -c /dev/tty ] && echo tty-ok; echo inner-done' > $HOME/bw13.txt 2>&1
echo "bwrap-exit=$?" >> $HOME/bw13.txt
X
chmod +x "$V/usr/bin/bw13.sh"
cat > "$V/work/t13inner.sh" <<'X'
#!/bin/sh
# runs inside the test root: $1 = vapp binary, $2 = case name
H=/work/h13
rm -rf $H /work/state13; mkdir -p $H/Downloads /work/state13
mkdir -p /sys/fs/cgroup/vxtest/apps
env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=$H VAPP_STATE=/work/state13 $1 bw13
echo "vapp-exit=$?"
sleep 3
cp $H/.apps/bw13/bw13.txt /work/t13-$2.txt 2>/dev/null
cp /run/vapp/bw13.log /work/t13-$2.log 2>/dev/null
echo 1 > /sys/fs/cgroup/vxtest/apps/bw13/cgroup.kill 2>/dev/null
X
run_case() {   # NAME SRC
	cp "$V/work/$2" "$V/work/vapp13.c"
	unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'cd /work && cc -O1 -Wall -Wextra -Wno-unused-result -Wno-missing-field-initializers -std=gnu11 -o vapp13 vapp13.c' || exit 1
cd $V && mkdir -p .old && pivot_root . .old && umount -l /.old
exec /usr/bin/sh /work/t13inner.sh /work/vapp13 $1" > $OUT/$1.out 2>&1
	cp "$V/work/t13-$1.txt" $OUT/$1.txt 2>/dev/null; cp "$V/work/t13-$1.log" $OUT/$1.log 2>/dev/null
}
run_case new vapp13-new.c
run_case old vapp13-old.c
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
grep -q "warning" $OUT/new.out && bad "the new vapp compiles with warnings: $(grep warning $OUT/new.out | head -2)" || ok "the new vapp compiles without warnings"
grep -q "started in a new sandbox" $OUT/new.log 2>/dev/null && ok "the app runs in vapp's sandbox" || bad "not in a sandbox: $(cat $OUT/new.out $OUT/new.log 2>&1 | tail -3)"
grep -q "inner-done" $OUT/new.txt 2>/dev/null && ok "bwrap starts the page's process inside the app's sandbox" || bad "new: $(cat $OUT/new.txt 2>&1 | tail -3)"
grep -q "tty-ok" $OUT/new.txt 2>/dev/null && ok "the page's /dev has tty (bwrap's own)" || bad "no tty inside: $(cat $OUT/new.txt 2>&1 | head -3)"
grep -q "inner pid=2 " $OUT/new.txt 2>/dev/null && ok "the page's process has its own process numbers (--unshare-pid: bwrap's own first process is 1)" || bad "pid: $(head -1 $OUT/new.txt 2>&1)"
grep -q "bwrap: Can't .*dev/tty" $OUT/old.txt 2>/dev/null && ok "control: the old vapp fails as on the laptop (bwrap: Can't ... /dev/tty; 0.13 words it 'open source', the workspace's 0.9 'bind mount')" || bad "control: $(cat $OUT/old.txt 2>&1 | tail -2)"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
