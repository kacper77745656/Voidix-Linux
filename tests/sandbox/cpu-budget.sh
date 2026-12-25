#!/bin/bash
# How much of the processor vapp gives an app (2026-12-25): four cores, a game (`cpu = game`) all of them, and both two in Power Saver.
# An app that only claims `cpu = all` gets four. Runs the built core/vapp/vapp as root with its own home, /run/vapp and control group;
# nothing of the running system is changed. About 2 seconds.   usage: bash tests/sandbox/cpu-budget.sh      VAPP: the program to test
R=$(cd "$(dirname "$0")/../.." && pwd); VAPP=${VAPP:-$R/core/vapp/vapp}
[ -x "$VAPP" ] || { echo "build core first"; exit 1; }
T=$(mktemp -d /var/tmp/cpu-test.XXXXXX); chmod 755 "$T"; CG=/sys/fs/cgroup/cpu-test-$$
trap 'for g in $CG/*/; do echo 1 > $g/cgroup.kill; done 2>/dev/null; sleep 0.2; find $CG -depth -type d -exec rmdir {} \; 2>/dev/null; rm -rf "$T"' EXIT
mkdir -p "$T"/{home/Downloads,state,run,etc,none,apps} "$CG"; echo "+cpu +pids" > "$CG/cgroup.subtree_control"
for a in plain game claims; do mkdir -p "$T/apps/$a"; printf 'name = %s\ncommand = /usr/bin/sleep 5\n' $a > "$T/apps/$a.app"; done
echo "cpu = game" >> "$T/apps/game.app"; echo "cpu = all" >> "$T/apps/claims.app"
pass=0 fail=0
is() {   # WHAT APP EXPECTED
	unshare -m bash -c "mount --make-rprivate / && mount --bind '$T/run' /run/vapp && env -i PATH=/usr/bin VAPP_HOME='$T/home' VAPP_SAVER='$T/saver' \
		VAPP_STATE='$T/state' VAPP_ADDONS='$T/apps' VAPP_APPS='$T/none' VAPP_NET_ETC='$T/etc' VAPP_CGROUP='$CG' '$VAPP' $2"
	got=$(cat "$CG/$2/cpu.max")
	if [ "$got" = "$3" ]; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1: $got"; fi
	echo 1 > "$CG/$2/cgroup.kill"; sleep 0.2
}
is "an app has four cores" plain "400000 100000"
is "a game has all of them" game "max 100000"
is "an app that is not one of Voidix's own cannot claim all" claims "400000 100000"
touch "$T/saver"
is "two in Power Saver" plain "200000 100000"
is "a game too" game "200000 100000"
echo "$pass passed, $fail failed"; [ $fail = 0 ]
