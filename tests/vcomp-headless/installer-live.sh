#!/bin/bash
# The desktop on the live stick and on a PC (headless compositor, the real vshell, stand-ins for vpower and vinit): the installer
# opens by itself once, nothing locks or sleeps from the stick, and a screen without a backlight has no brightness to set.
# After `sh tools/voidix/bd.sh plain` and `sh tools/voidix/bhh.sh plain`. About 8 seconds, the runs go side by side.
#   usage: bash tests/vcomp-headless/installer-live.sh [FOLDER-FOR-PICTURES]        (B = the build folder)
B=${B:-$HOME/vwork/plain}; HH=$B/hh; SH=$B/desktop/vshell/vshell; PIC=$1; HERE=$(cd "$(dirname "$0")" && pwd); R=$HERE/../..
[ -x "$SH" ] && [ -x "$HH" ] || { echo "needs $SH and $HH: build first"; exit 1; }
T=$(mktemp -d /var/tmp/installer-live.XXXXXX); chmod 755 "$T"
trap 'rm -rf "$T"' EXIT
pass=0 fail=0
ok() { if eval "$2"; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1   [$2]"; fi; }
PC="volume 40 0|airplane 0|idle 0 0 120|powersaver 0|mic 0|wifi idle"

# run NAME LIVE(--live or -) WHAT-VPOWER-SAYS: the script on stdin, on 1920 x 1080 at scale 1; the shell is started again at 3 s
run() {
	local D=$T/$1 live=$2; mkdir -p "$D"/{s,run,sys,state,look,apps}
	cp "$R"/desktop/apps/*.app "$D/apps"; [ "$live" = - ] && live= || cp "$R/desktop/apps-live/installer.app" "$D/apps"
	sed "s,SHOT,$D/," > "$D/script"
	local IFS='|'; python3 -I "$HERE/installer-asked.py" "$D" $3 & local A=$!; unset IFS
	HH_SCALE=1 HH_ANIM=0 HH_LOOK=$D/look VCOMP_APPS_DIR=$D/apps "$HH" "$D/s" /usr/share/fonts/inter "$D/script" 1920 1080 > "$D/hh.log" 2>&1 & local H=$!
	for k in 1 2 3 4 5 6 7 8 9 10; do [ -S "$D/s/wayland-0" ] && [ -S "$D/launch" ] && break; sleep 0.1; done
	for turn in 1 2; do
		XDG_RUNTIME_DIR=$D/s WAYLAND_DISPLAY=wayland-0 "$SH" $live --fonts /usr/share/fonts/inter --apps "$D/apps" --state "$D/state" --look "$D/look" \
			--run "$D/run" --sys "$D/sys" --power "$D/power" --launch "$D/launch" >> "$D/shell.log" 2>&1 & local P=$!
		[ $turn = 1 ] && { sleep 3; kill $P; wait $P 2>/dev/null; echo again >> "$D/asked"; }
	done
	wait $H; kill $P $A 2>/dev/null; wait $P $A 2>/dev/null
	[ -z "$PIC" ] || for f in "$D"/*.ppm; do [ ! -f "$f" ] || cp "$f" "$PIC/$(basename "$D")-$(basename "$f")"; done
}
asked() { grep -c "$2" "$T/$1/asked"; }

# Home (the Windows key) has Lock at 835, 966 and Sleep at 918, 966. Quick Settings opens from the icons at 1790, 1052; its sliders
# are at y 894 (brightness), 934 (keyboard light) and 974 (volume).
S="900 key 125
1200 shot SHOThome.ppm
1300 click 818 971
1600 key 125
1900 click 901 971
2200 key 1
2300 click 1790 1052
2600 shot SHOTquick.ppm
2700 click 1700 894
2850 click 1700 974
4500 shot SHOTagain.ppm
4600 quit"
run stick --live "$PC" <<< "$S" &
run pc - "$PC" <<< "$S" &
run laptop - "$PC|brightness 68 100|kbdlight 1 3" <<< "$S" &
wait
ok "from the stick the installer opens by itself" '[ "$(sed "/^again/,\$d" "$T/stick/asked" | grep -c "launch: launch installer")" = 1 ]'
ok "once: not when the shell starts again" '[ "$(asked stick "launch installer")" = 1 ]'
ok "an installed system opens nothing" '[ "$(asked pc "^launch:")" = 0 ]'
ok "Lock and Sleep do nothing from the stick" '[ "$(asked stick "^power: \(lock\|sleep\)$")" = 0 ]'
ok "and what they say on an installed system" '[ "$(asked pc "^power: lock$")" = 1 ] && [ "$(asked pc "^power: sleep$")" = 1 ]'
ok "no backlight: its slider asks for nothing" '[ "$(asked pc "^power: brightness")" = 0 ]'
ok "a laptop: it does" '[ "$(asked laptop "^power: brightness")" = 1 ]'
ok "the volume works on both" '[ "$(asked pc "^power: volume")" = 1 ] && [ "$(asked laptop "^power: volume")" = 1 ]'
echo "$pass passed, $fail failed"; [ $fail = 0 ]
