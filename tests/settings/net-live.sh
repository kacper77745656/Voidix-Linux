#!/bin/sh
# (2026-11-25; On / Local / Off since 2026-11-27) Settings, Apps page: changing the Internet setting of an app that is open (per-app network permission, "live
# changes"; maintainer chose: ask first). The network is fixed when an app starts, so the card "X is open" offers "End now" (the
# app's control group gets cgroup.kill) or "Next start" (nothing is ended). Fake root with a running LibreWolf (a cgroup.procs
# with a process in it) and a Notes that is not running. Click coordinates are screen pixels read off a screenshot.
# Usage: sh tests/settings/net-live.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
HH=$B/hh; VS=$B/desktop/vapps/vsettings
HERE=$(cd "$(dirname "$0")" && pwd)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
run() {   # NAME SCRIPT-LINES
	T=$(mktemp -d /tmp/voidix-netlive.XXXXXX) || exit 1; R=$T/sroot
	mkdir -p $T/sock $R/etc/voidix $R/usr/share/apps $R/usr/share/voidix/trusted.d $R/sys/fs/cgroup/apps/librewolf $R/sys/class/power_supply/BAT0 $R/state
	for a in files settings snipping writer; do cp $HERE/../../desktop/apps/$a.app $R/usr/share/apps/; done
	cp $HERE/../../desktop/apps/trusted $R/usr/share/voidix/trusted.d/voidix-desktop
	printf 'name = LibreWolf\ncommand = /usr/bin/true\nicon = vk:browser\n' > $R/usr/share/apps/librewolf.app
	printf 'name = Notes\ncommand = /usr/bin/true\n' > $R/usr/share/apps/notes.app
	printf 'librewolf allow\nnotes allow\n' > $R/etc/voidix/network
	[ -n "${TRUST:-}" ] && echo $TRUST > $R/etc/voidix/trusted
	[ -n "${NONET:-}" ] && : > $R/etc/voidix/network
	echo 4242 > $R/sys/fs/cgroup/apps/librewolf/cgroup.procs; : > $R/sys/fs/cgroup/apps/librewolf/cgroup.kill
	echo 73 > $R/sys/class/power_supply/BAT0/capacity; echo Discharging > $R/sys/class/power_supply/BAT0/status; echo Battery > $R/sys/class/power_supply/BAT0/type
	printf '%s\n' "$2" > $T/script
	HH_SCALE=2 HH_NO_GRAB=1 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
	HP=$!
	sleep 0.6
	env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 VSETTINGS_ROOT=$R VSETTINGS_POWER=$T/none VSETTINGS_WIFI=$T/none $VS --page 0 > $T/vs.log 2>&1 &
	SP=$!
	wait $HP; kill $SP 2>/dev/null
	eval "$1=$T"
}
# LibreWolf (open) switched off, then End now / Next start; Notes (not open) switched off.
run endnow "1500 click 925 382
2300 click 677 716
3000 quit"
run later "1500 click 925 382
2300 click 564 716
3000 quit"
run closed "1500 click 925 446
2300 click 677 716
3000 quit"
grep -q "^librewolf deny" $endnow/sroot/etc/voidix/network && ok "the new setting is saved" || bad "network file: $(cat $endnow/sroot/etc/voidix/network)"
[ "$(cat $endnow/sroot/sys/fs/cgroup/apps/librewolf/cgroup.kill)" = 1 ] && ok "End now ends the open app (cgroup.kill)" || bad "End now: cgroup.kill is empty"
[ -z "$(cat $later/sroot/sys/fs/cgroup/apps/librewolf/cgroup.kill)" ] && grep -q "^librewolf deny" $later/sroot/etc/voidix/network && ok "Next start keeps it running and saves the setting" || bad "Next start: kill='$(cat $later/sroot/sys/fs/cgroup/apps/librewolf/cgroup.kill)'"
grep -q "^notes deny" $closed/sroot/etc/voidix/network && [ -z "$(cat $closed/sroot/sys/fs/cgroup/apps/librewolf/cgroup.kill)" ] && [ ! -e $closed/sroot/sys/fs/cgroup/apps/notes ] && ok "an app that is not open: saved, no question, nothing ended" || bad "closed app case"
# a trusted app (marked by the user) has a switch too: on without a line in the file; switching it off writes "deny"
TRUST=notes NONET=1 run tr1 "1500 click 869 446
3000 quit"
grep -q "^notes deny" $tr1/sroot/etc/voidix/network && [ ! -e $tr1/sroot/sys/fs/cgroup/apps/notes ] && ok "a trusted app without a line shows the switch on; clicking it saves deny" || bad "trusted switch: $(cat $tr1/sroot/etc/voidix/network)"
TRUST=notes run tr2 "1500 click 869 446
2300 click 869 446
3000 quit"
tail -1 $tr2/sroot/etc/voidix/network | grep -q "^notes allow" && ok "a trusted app switched back on saves allow" || bad "trusted back on: $(cat $tr2/sroot/etc/voidix/network)"
# (2026-11-27) On / Local / Off: "Local" on the open LibreWolf saves "local" and asks the same question
run local "1500 click 869 382
2300 click 564 716
3000 quit"
grep -q "^librewolf local" $local/sroot/etc/voidix/network && [ -z "$(cat $local/sroot/sys/fs/cgroup/apps/librewolf/cgroup.kill)" ] && ok "Local saves local (Next start: nothing ended)" || bad "local: $(cat $local/sroot/etc/voidix/network)"
run localon "1500 click 869 446
2300 click 813 446
3000 quit"
tail -1 $localon/sroot/etc/voidix/network | grep -q "^notes allow" && ok "Local then On saves allow" || bad "local then on: $(cat $localon/sroot/etc/voidix/network)"
grep -q "Sanitizer\|runtime error" $endnow/vs.log $later/vs.log $closed/vs.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
