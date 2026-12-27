#!/bin/sh
# (2026-12-27) Pictures made of parts (desktop/vkit/vk_page) are what the app draws on an empty window. Every app that draws this
# way runs in hh with VWIN_CHECK=2 while the pointer moves, clicks, scrolls and keys are typed: vwin then draws each picture a
# second time as a whole and compares every pixel. FAIL: one differs (WRONG), an app crashes, or fewer than 15 were compared.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/page.sh [app...]       (after bd.sh plain and bhh.sh plain; about 10 s)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VA=${VA:-$B/desktop/vapps}
T=$(mktemp -d /tmp/claude-0/page.XXXXXX) || exit 1
[ $# = 0 ] && set -- files settings writer spreadsheet database activity store music media snip
one() {
	a=$1 D=$T/$1; mkdir -p $D/sock $D/home/Documents $D/home/Downloads $D/home/Gallery
	i=0; while [ $i -lt 60 ]; do echo "file $i" > "$D/home/Documents/Report $i.txt"; i=$((i+1)); done
	awk 'BEGIN { t = 1500; srand(7)
		for (i = 0; i < 26; i++) { print t, "move", 60 + int(rand() * 1320), 60 + int(rand() * 780); t += 45 }
		for (i = 0; i < 12; i++) { print t, "click", 40 + int(rand() * 1300), 90 + int(rand() * 760); t += 90
			print t, "wheel", (i % 3 ? 3 : -2); t += 60; print t, "type ab"; t += 70 }
		print t + 200, "quit" }' > $D/script
	HH_SCALE=2 HH_OPENMAX=1 $HH $D/sock /usr/share/fonts/inter $D/script 2880 1800 > $D/hh.log 2>&1 & h=$!
	i=0; while [ ! -S $D/sock/wayland-0 ] && [ $i -lt 40 ]; do sleep 0.1; i=$((i+1)); done
	# (nothing of the real system: no settings, services, sound or Wi-Fi of the PC the test runs on)
	printf 'pcm.!default { type null }\n' > $D/alsa
	env -i PATH=/usr/bin:/bin HOME=$D/home XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0 ALSA_CONFIG_PATH=$D/alsa VSETTINGS_ROOT=$D/home \
		VSETTINGS_POWER=$D/none VSETTINGS_WIFI=$D/none VCOMP_APPS_CGROUP=$D/none VACTIVITY_APPS_CGROUP=$D/none VACTIVITY_STATUS=$D/none \
		VWIN_CHECK=2 timeout 30 $VA/v$a > $D/app.log 2>&1
	c=$?; kill $h 2> /dev/null; wait $h 2> /dev/null
	n=$(grep -c "boxes, " $D/app.log); w=$(grep -c WRONG $D/app.log)
	if [ $c -lt 124 ] && [ "$w" = 0 ] && [ "$n" -ge 15 ]; then echo "ok   $a: $n pictures compared"
	else echo "FAIL $a: ended with $c, $n pictures compared, $w wrong $(grep -m1 WRONG $D/app.log)"; fi
}
for a in "$@"; do one $a & done > $T/result
wait
sort $T/result
if grep -q FAIL $T/result; then echo "logs: $T"; exit 1; fi
rm -r "$T"
