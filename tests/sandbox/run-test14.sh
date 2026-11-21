#!/bin/sh
# (2026-11-21) An app's own /etc files: Chromium reads its locked settings only from /etc/chromium/policies/managed, and
# packages never write /etc, so the package puts them in /usr/share/voidix/app-etc/ID and vapp copies that folder into the
# sandbox's /etc (voidix-core 0.26). Checks: the app finds its file in /etc with the package's content, read-only; another
# app does not get it; a link in the package's folder is not followed (its target is not copied); with the old vapp (HEAD)
# the file is missing.
# Needs the test root of the other sandbox tests (README). Runs in a root made with pivot_root, as run-test13.sh.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
OUT=/tmp/claude-0/t14; mkdir -p $OUT; rm -rf $OUT/*
mkdir -p "$V/work"
cp "$REPO/core/vapp/vapp.c" "$V/work/vapp14-new.c"
git -C "$REPO" show HEAD:core/vapp/vapp.c > "$V/work/vapp14-old.c"
A="$V/usr/share/voidix/app-etc"
rm -rf "$A/etc14" "$A/other14"
mkdir -p "$A/etc14/chromium/policies/managed" "$A/etc14/deep/a/b"
printf '{ "SavingBrowserHistoryDisabled": true }\n' > "$A/etc14/chromium/policies/managed/voidix.json"
printf 'deep\n' > "$A/etc14/deep/a/b/file"
ln -s /etc/shadow "$A/etc14/shadow-link"
for app in etc14 other14; do
	printf 'name = Etc test %s\ncommand = /usr/bin/etc14.sh\n' $app > "$V/usr/share/apps/$app.app"
done
cat > "$V/usr/bin/etc14.sh" <<'X'
#!/bin/sh
{
	cat /etc/chromium/policies/managed/voidix.json 2>&1
	cat /etc/deep/a/b/file 2>&1
	[ -e /etc/shadow-link ] && echo "link-copied" || echo "no-link"
	[ -e /etc/shadow ] && echo "shadow-visible" || echo "no-shadow"
	echo x > /etc/chromium/policies/managed/voidix.json 2>/dev/null && echo "writable" || echo "read-only"
	echo done
} > $HOME/etc14.txt 2>&1
X
chmod +x "$V/usr/bin/etc14.sh"
cat > "$V/work/t14inner.sh" <<'X'
#!/bin/sh
# runs inside the test root: $1 = vapp binary, $2 = case name, $3 = app id
H=/work/h14
rm -rf $H /work/state14; mkdir -p $H/Downloads /work/state14
mkdir -p /sys/fs/cgroup/vxtest/apps
env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=$H VAPP_STATE=/work/state14 $1 $3
echo "vapp-exit=$?"
sleep 2
cp $H/.apps/$3/etc14.txt /work/t14-$2.txt 2>/dev/null
cp /run/vapp/$3.log /work/t14-$2.log 2>/dev/null
echo 1 > /sys/fs/cgroup/vxtest/apps/$3/cgroup.kill 2>/dev/null
X
run_case() {   # NAME SRC APP
	cp "$V/work/$2" "$V/work/vapp14.c"
	unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
chroot $V /usr/bin/sh -c 'cd /work && cc -O1 -Wall -Wextra -Wno-unused-result -Wno-missing-field-initializers -std=gnu11 -o vapp14 vapp14.c' || exit 1
cd $V && mkdir -p .old && pivot_root . .old && umount -l /.old
exec /usr/bin/sh /work/t14inner.sh /work/vapp14 $1 $3" > $OUT/$1.out 2>&1
	cp "$V/work/t14-$1.txt" $OUT/$1.txt 2>/dev/null; cp "$V/work/t14-$1.log" $OUT/$1.log 2>/dev/null
}
run_case new vapp14-new.c etc14
run_case other vapp14-new.c other14
run_case old vapp14-old.c etc14
rm -rf "$A/etc14" "$A/other14" "$V/usr/share/apps/etc14.app" "$V/usr/share/apps/other14.app" "$V/usr/bin/etc14.sh"
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
grep -q "warning" $OUT/new.out && bad "the new vapp compiles with warnings: $(grep warning $OUT/new.out | head -2)" || ok "the new vapp compiles without warnings"
grep -q "started in a new sandbox" $OUT/new.log 2>/dev/null && ok "the app runs in vapp's sandbox" || bad "not in a sandbox: $(cat $OUT/new.out $OUT/new.log 2>&1 | tail -3)"
grep -q '"SavingBrowserHistoryDisabled": true' $OUT/new.txt 2>/dev/null && ok "the app reads its file in /etc/chromium/policies/managed" || bad "new: $(head -3 $OUT/new.txt 2>&1)"
grep -q "^deep$" $OUT/new.txt 2>/dev/null && ok "folders several levels deep are copied" || bad "deep: $(cat $OUT/new.txt 2>&1)"
grep -q "^no-link$" $OUT/new.txt && grep -q "^no-shadow$" $OUT/new.txt && ok "a link in the package's folder is not copied or followed" || bad "link: $(cat $OUT/new.txt 2>&1)"
grep -q "^read-only$" $OUT/new.txt && ok "the copied file is read-only for the app" || bad "writable: $(cat $OUT/new.txt 2>&1)"
grep -q "^done$" $OUT/other.txt && grep -q "No such file" $OUT/other.txt && ok "another app does not get it" || bad "other: $(cat $OUT/other.txt 2>&1)"
grep -q "^done$" $OUT/old.txt && grep -q "No such file" $OUT/old.txt && ok "control: with the old vapp the file is missing" || bad "control: $(cat $OUT/old.txt 2>&1)"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
