#!/bin/sh
# (2026-11-09) A trusted app that is not one of the packages' root apps sees the user's home folder as its own (an idmapped
# mount in its own mount namespace, vapp's home_view): it can read, write, create and delete the user's (root's) files, its own
# private folder works, the group apps' Downloads works, other apps' private folders stay closed, and what it creates is stored
# as root's. Needs the test root of the other sandbox tests (README).
# User namespaces are refused inside a chroot (the kernel's rule), so the main case runs in a root made with pivot_root.
# Controls: the old vapp (HEAD before this change) cannot reach the files; the new vapp inside a plain chroot cannot make the view
# and says so in the app's log, and the app still runs.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
OUT=/tmp/claude-0/t9; mkdir -p $OUT; rm -rf $OUT/*
mkdir -p "$V/work"
cp "$REPO/core/vapp/vapp.c" "$V/work/vapp9-new.c"
git -C "$REPO" show HEAD:core/vapp/vapp.c > "$V/work/vapp9-old.c" 2>/dev/null
# the old control must be the vapp from before the home view: use the commit that has no home_view
for c in $(git -C "$REPO" log --format=%H -n 8 -- core/vapp/vapp.c); do
	if ! git -C "$REPO" show $c:core/vapp/vapp.c | grep -q home_view; then git -C "$REPO" show $c:core/vapp/vapp.c > "$V/work/vapp9-old.c"; break; fi
done
cat > "$V/usr/share/apps/viewer.app" <<'X'
name = Viewer
command = /usr/bin/viewer9.sh
windows = many
X
cat > "$V/usr/bin/viewer9.sh" <<'X'
#!/bin/sh
R=/work/h9
echo "uid=$(id -u) home=$HOME"
echo "read-doc=$(cat $R/Documents/a.txt 2>&1)"
echo new > $R/Documents/b.txt 2>/dev/null && echo "write-doc=ok" || echo "write-doc=FAILED"
mkdir $R/Documents/sub 2>/dev/null && echo "mkdir=ok" || echo "mkdir=FAILED"
cat $R/.apps/other/secret > /dev/null 2>&1 && echo "other-private=OPEN" || echo "other-private=closed"
echo mine > $HOME/mine.txt 2>/dev/null && echo "own-folder=ok" || echo "own-folder=FAILED"
echo "read-downloads=$(cat $R/Downloads/lw.txt 2>&1)"
echo x > $R/Downloads/tw.txt 2>/dev/null && echo "write-downloads=ok" || echo "write-downloads=FAILED"
rm $R/Documents/a.txt 2>/dev/null && echo "delete=ok" || echo "delete=FAILED"
X
chmod +x "$V/usr/bin/viewer9.sh"
cat > "$V/work/t9inner.sh" <<'X'
#!/bin/sh
# runs inside the test root: $1 = vapp binary, $2 = case name
H=/work/h9
rm -rf $H /work/state9; mkdir -p $H/Documents $H/.apps/other $H/Downloads /work/state9
chmod 0700 $H
echo "doc contents" > $H/Documents/a.txt; chmod 600 $H/Documents/a.txt
echo secret > $H/.apps/other/secret; chown -R 20099:20099 $H/.apps/other; chmod 700 $H/.apps/other
chown 0:20000 $H/Downloads; chmod 2775 $H/Downloads
echo from-another-app > $H/Downloads/lw.txt; chown 20050:20000 $H/Downloads/lw.txt; chmod 660 $H/Downloads/lw.txt
mkdir -p /etc/voidix; echo viewer > /etc/voidix/trusted
mkdir -p /sys/fs/cgroup/vxtest/apps
env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=$H VAPP_STATE=/work/state9 $1 viewer
echo "vapp-exit=$?"
cp /run/vapp/viewer.log /work/t9-$2.log 2>/dev/null
{
	echo "b.txt $(stat -c '%u:%g' $H/Documents/b.txt 2>&1)"
	echo "sub $(stat -c '%u:%g' $H/Documents/sub 2>&1)"
	echo "a.txt $(ls $H/Documents/a.txt 2>&1 | head -1)"
	echo "mine $(stat -c '%u' $H/.apps/viewer/mine.txt 2>&1)"
	echo "tw $(stat -c '%u:%g' $H/Downloads/tw.txt 2>&1)"
	echo "mounts $(grep -c ' /work/h9' /proc/self/mountinfo)"
} > /work/t9-$2.host
rm -f /etc/voidix/trusted
X
run_case() {   # NAME SRC MODE
	name=$1; src=$2; mode=$3
	cp "$V/work/$src" "$V/work/vapp9.c"
	if [ $mode = pivot ]; then
		unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'cd /work && cc -O1 -Wall -Wextra -o vapp9 vapp9.c' || exit 1
cd $V && mkdir -p .old && pivot_root . .old && umount -l /.old
exec /usr/bin/sh /work/t9inner.sh /work/vapp9 $name" > $OUT/$name.out 2>&1
	else
		unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'cd /work && cc -O1 -Wall -Wextra -o vapp9 vapp9.c' || exit 1
chroot $V /usr/bin/sh /work/t9inner.sh /work/vapp9 $name" > $OUT/$name.out 2>&1
	fi
	cp "$V/work/t9-$name.log" $OUT/$name.log 2>/dev/null; cp "$V/work/t9-$name.host" $OUT/$name.host 2>/dev/null
}
run_case new vapp9-new.c pivot
run_case old vapp9-old.c pivot
run_case chroot vapp9-new.c chroot
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
has() { grep -q -- "$2" $OUT/$1.$3 2>/dev/null; }
grep -q "warning" $OUT/new.out && bad "the new vapp compiles with warnings: $(grep warning $OUT/new.out | head -2)" || ok "the new vapp compiles without warnings"
has new "no view of the home folder" log && bad "the view could not be made: $(grep 'no view' $OUT/new.log)" || ok "the view is made in a pivot_root'ed root (no 'no view' message)"
has new "^read-doc=doc contents" log && ok "NEW: the trusted app reads a file that is root's (mode 600, in a home folder that is 700)" || bad "NEW read-doc: $(grep read-doc $OUT/new.log)"
has new "^write-doc=ok" log && has new "^mkdir=ok" log && has new "^delete=ok" log && ok "NEW: it writes, creates a folder and deletes there" || bad "NEW write/mkdir/delete: $(grep -e write-doc -e mkdir -e delete $OUT/new.log | tr '\n' ' ')"
has new "^b.txt 0:0" host && has new "^sub 0:0" host && ok "NEW: what it created is stored as root's (0:0)" || bad "NEW ownership: $(cat $OUT/new.host | head -2 | tr '\n' ' ')"
has new "^a.txt .*No such file" host && ok "NEW: the file it deleted is really gone" || bad "NEW a.txt: $(grep '^a.txt' $OUT/new.host)"
has new "^other-private=closed" log && ok "NEW: another app's private folder stays closed" || bad "NEW other-private: $(grep other-private $OUT/new.log)"
has new "^own-folder=ok" log && has new "^mine [0-9]" host && ok "NEW: its own private folder works and its files there belong to its own user" || bad "NEW own folder: $(grep own-folder $OUT/new.log) / $(grep '^mine' $OUT/new.host)"
has new "^read-downloads=from-another-app" log && has new "^write-downloads=ok" log && ok "NEW: Downloads works (a file another app left there is readable through the group apps; writing works)" || bad "NEW Downloads: $(grep -e downloads $OUT/new.log | tr '\n' ' ')"
has new "^mounts 0" host && ok "the view is only in the app's own mount namespace (nothing left over in the system's)" || bad "NEW mounts: $(grep '^mounts' $OUT/new.host)"
has old "^read-doc=doc contents" log && bad "CONTROL: the old vapp could read the file too (test proves nothing)" || ok "CONTROL: the old vapp's trusted app cannot read the user's file ($(grep '^read-doc' $OUT/old.log | cut -c1-70))"
has chroot "no view of the home folder (user namespace" log && has chroot "^uid=2000" log && ok "FALLBACK: where a user namespace is refused (inside a chroot) the app still starts, and the log says why" || bad "FALLBACK: $(head -5 $OUT/chroot.log | tr '\n' '|')"
echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
