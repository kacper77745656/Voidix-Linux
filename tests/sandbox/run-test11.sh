#!/bin/sh
# (review, 2026-11-10) vapp's hardening:
#  A: a link the app left where its Downloads folder is mounted is removed, never followed (the folder it pointed at keeps
#     its owner), and Downloads works.
#  B: what a sandboxed app prints goes through the sandbox's first process into /run/vapp/ID.log, which is started again
#     from empty at 4 MB (an app that prints for ever cannot fill the memory); its last line is there.
#  C: the app's group has a limit on processes and threads (pids.max 4096) next to its processor budget (only where the
#     pids controller is in cgroup v2: not in Claude's workspace, so it is a note there, not a check).
#  D: double quotes in a .app command keep spaces in one word (as in vinit).
#  E: the sandbox's memory file systems have sizes (/run 16 MB; /tmp, /dev/shm a quarter and /var a tenth of the memory).
#  F: a damaged line in the user-number file (an app "given" number 0) is ignored: the app gets a number of its own.
# Needs the test root of the other sandbox tests (README). Takes about 15 s.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
mkdir -p "$V/work/core/vapp" && rsync -a "$REPO/core/vapp/" "$V/work/core/vapp/"
T=$V/work/t11; rm -rf $T; mkdir -p $T/state $T/victim; chmod 755 $T/victim
rm -rf $V/root/.apps/ln11 $V/root/.apps/loud11 $V/root/.apps/quote11 $V/root/.apps/df11 $V/root/.apps/evil11
A=$V/usr/share/apps
printf 'name = Link test\ncommand = /usr/bin/sh -c "echo hello > /home/app/Downloads/ln11.txt; ls -ld /home/app/Downloads > /home/app/ls.txt; sleep 3"\n' > $A/ln11.app
cat > $V/usr/bin/loud11 <<'X'
#!/bin/sh
# prints about 6 MB, then one last line, then waits
i=0
while [ $i -lt 60000 ]; do echo "line $i ....................................................................................................."; i=$((i+1)); done
echo "the last line of loud11"
sleep 3
X
chmod +x $V/usr/bin/loud11
printf 'name = Loud\ncommand = /usr/bin/loud11\n' > $A/loud11.app
printf 'name = Quotes\ncommand = /usr/bin/sh -c "echo one two > /home/app/Downloads/q11.txt"\n' > $A/quote11.app
printf 'name = Sizes\ncommand = /usr/bin/sh -c "df -k /tmp /var /run /dev/shm > /home/app/Downloads/df11.txt; sleep 2"\n' > $A/df11.app
printf 'name = Evil\ncommand = /usr/bin/sh -c "id -u > /home/app/Downloads/evil11.txt"\n' > $A/evil11.app
echo "evil11 0" > $T/state/uids
OUT=/tmp/claude-0/t11; mkdir -p $OUT; rm -f $OUT/*
unshare -m sh -c "
mount --make-rprivate /
mount --rbind $V $V
mount --bind /dev $V/dev
mount -t proc proc $V/proc
mount --bind /sys $V/sys
mount -t cgroup2 none $V/sys/fs/cgroup
mount -t tmpfs run $V/run
mkdir -p $V/sys/fs/cgroup/vxtest/apps
chroot $V /usr/bin/sh -c 'cd /work && cc -O2 -Wall -Wextra -Wno-unused-result -Wno-missing-field-initializers -std=gnu11 -o /work/vapp /work/core/vapp/vapp.c' > $OUT/cc.log 2>&1
E='/usr/bin/env -i PATH=/usr/bin VAPP_CGROUP=/sys/fs/cgroup/vxtest/apps VAPP_HOME=/root VAPP_STATE=/work/t11/state'
rm -f $V/root/Downloads/ln11.txt $V/root/Downloads/q11.txt $V/root/Downloads/df11.txt $V/root/Downloads/evil11.txt
# A: plant the link where the Downloads mount point goes
mkdir -p $V/root/.apps/ln11 && ln -s /work/t11/victim $V/root/.apps/ln11/Downloads
chroot $V \$E /work/vapp ln11 || echo vapp-a-exit=\$?
sleep 1
stat -c '%u:%g %F' $T/victim > $OUT/victim.stat
stat -c '%F' $V/root/.apps/ln11/Downloads > $OUT/inner.stat
cat $V/sys/fs/cgroup/vxtest/apps/ln11/pids.max > $OUT/pids.max 2>&1
cat $V/sys/fs/cgroup/vxtest/apps/ln11/cpu.max > $OUT/cpu.max 2>&1
sleep 3
cp $V/root/Downloads/ln11.txt $OUT/ 2>/dev/null; cp $V/root/.apps/ln11/ls.txt $OUT/ 2>/dev/null
# B
chroot $V \$E /work/vapp loud11 || echo vapp-b-exit=\$?
sleep 6
stat -c %s $V/run/vapp/loud11.log > $OUT/loud.size
tail -c 300 $V/run/vapp/loud11.log > $OUT/loud.tail
grep -c 'started in a new sandbox' $V/run/vapp/loud11.log > $OUT/loud.vappline
# D E F
chroot $V \$E /work/vapp quote11 || echo vapp-d-exit=\$?
chroot $V \$E /work/vapp df11 || echo vapp-e-exit=\$?
chroot $V \$E /work/vapp evil11 || echo vapp-f-exit=\$?
sleep 3
cp $V/root/Downloads/q11.txt $V/root/Downloads/df11.txt $V/root/Downloads/evil11.txt $OUT/ 2>/dev/null
cp $T/state/uids $OUT/uids
for a in ln11 loud11 quote11 df11 evil11; do echo 1 > $V/sys/fs/cgroup/vxtest/apps/\$a/cgroup.kill 2>/dev/null; done
sleep 0.5
"
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
[ ! -s $OUT/cc.log ] && ok "vapp compiles without warnings" || bad "compile: $(head -5 $OUT/cc.log)"
[ "$(cat $OUT/victim.stat)" = "0:0 directory" ] && ok "A: the folder the planted link pointed at is still root's" || bad "A victim: $(cat $OUT/victim.stat)"
[ "$(cat $OUT/inner.stat)" = "directory" ] && ok "A: the link was replaced by a real folder" || bad "A inner: $(cat $OUT/inner.stat)"
[ "$(cat $OUT/ln11.txt 2>/dev/null)" = hello ] && [ -z "$(ls $V/work/t11/victim)" ] && ok "A: Downloads works for the app, and nothing was written into the other folder" || bad "A downloads: $(cat $OUT/ln11.txt 2>&1) victim: $(ls $V/work/t11/victim)"
sz=$(cat $OUT/loud.size)
[ "$sz" -gt 0 ] && [ "$sz" -le 4194304 ] && ok "B: after about 6 MB of output the log is $sz bytes (never over 4 MB)" || bad "B size: $sz"
grep -q "the last line of loud11" $OUT/loud.tail && ok "B: the app's last line is in the log" || bad "B tail: $(cat $OUT/loud.tail | tail -2)"
if grep -q "No such file" $OUT/pids.max; then echo "note C: not checkable here (the workspace has the pids and cpu controllers in cgroup v1, so the group has no pids.max / cpu.max files)"
else [ "$(cat $OUT/pids.max)" = 4096 ] && ok "C: the group has pids.max 4096" || bad "C: pids.max=$(cat $OUT/pids.max) cpu.max=$(cat $OUT/cpu.max)"; fi
[ "$(cat $OUT/q11.txt 2>/dev/null)" = "one two" ] && ok "D: a quoted part of the command stays one word" || bad "D: $(cat $OUT/q11.txt 2>&1)"
mem=$(awk '/MemTotal/{print $2}' /proc/meminfo)
python3 - $OUT/df11.txt $mem <<'PY' && ok "E: /run is 16 MB, /tmp and /dev/shm a quarter and /var a tenth of the memory" || bad "E: $(cat $OUT/df11.txt 2>&1)"
import sys
rows = {l.split()[5]: int(l.split()[1]) for l in open(sys.argv[1]).read().splitlines()[1:]}
mem = int(sys.argv[2])
near = lambda a, b: abs(a - b) <= b * 0.02 + 8
sys.exit(0 if rows["/run"] == 16384 and near(rows["/tmp"], mem // 4) and near(rows["/dev/shm"], mem // 4) and near(rows["/var"], mem // 10) else 1)
PY
u=$(cat $OUT/evil11.txt 2>/dev/null)
[ -n "$u" ] && [ "$u" -ge 20001 ] && ok "F: an app 'given' user number 0 by a damaged line runs as $u" || bad "F: uid '$u' uids: $(cat $OUT/uids | tr '\n' ' ')"
echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
