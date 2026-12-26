#!/bin/bash
# A sandboxed app sees the keyboard layout (/etc/voidix/keyboard) and nothing of what other apps have in /etc/voidix (2026-12-26).
# Runs the built vapp as root with its own home, /run/vapp, control group and a made-up /etc/voidix in a private mount namespace:
# nothing of the running system is changed. About 2 seconds.   usage: bash tests/sandbox/keyboard.sh      VAPP: the program to test
R=$(cd "$(dirname "$0")/../.." && pwd); VAPP=${VAPP:-$R/core/vapp/vapp}
[ -x "$VAPP" ] || { echo "build core first"; exit 1; }
T=$(mktemp -d /var/tmp/keys-test.XXXXXX); chmod 755 "$T"; CG=/sys/fs/cgroup/keys-test-$$
trap 'for g in $CG/*/; do echo 1 > $g/cgroup.kill; done 2>/dev/null; sleep 0.2; find $CG -depth -type d -exec rmdir {} \; 2>/dev/null; rm -rf "$T"' EXIT
mkdir -p "$T"/{home/Downloads,state,run,etc,none,apps/keys} "$CG"; echo "+cpu +pids" > "$CG/cgroup.subtree_control"
printf 'name = Keys\ncommand = /usr/bin/sh -c "cat /etc/voidix/keyboard > /home/app/layout; ls /etc/voidix > /home/app/list"\n' > "$T/apps/keys.app"
pass=0 fail=0
is() { if [ "$2" = "$3" ]; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1: '$2'"; fi; }
run() {
	unshare -m bash -c "mount --make-rprivate / && mount --bind '$T/run' /run/vapp && mount --bind '$T/etc' /etc/voidix && env -i PATH=/usr/bin VAPP_HOME='$T/home' \
		VAPP_STATE='$T/state' VAPP_ADDONS='$T/apps' VAPP_APPS='$T/none' VAPP_NET_ETC='$T/etc' VAPP_CGROUP='$CG' '$VAPP' keys"
	sleep 0.7; echo 1 > "$CG/keys/cgroup.kill" 2>/dev/null; sleep 0.2
}
app() { cat "$(find "$T" -name "$1" -path '*keys*' | head -1)" 2>/dev/null | tr '\n' ' '; }
echo us > "$T/etc/keyboard"; echo x > "$T/etc/other-switch"; echo x > "$T/etc/keys-switch"; echo "keys deny" > "$T/etc/network"
run
is "US reaches the app" "$(app layout)" "us "
is "with the app's own switch and nothing else" "$(app list)" "keyboard keys-switch "
rm "$T/etc/keyboard"; find "$T" -name layout -delete; run
is "without a choice there is no file (UK)" "$(app list)" "keys-switch "
echo "$pass passed, $fail failed"; [ $fail = 0 ]
