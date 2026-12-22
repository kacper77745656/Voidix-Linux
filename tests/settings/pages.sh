#!/bin/sh
# Settings' pages against stand-ins for vpower, vwifi and vdiskpw (fakes.py): what each control sends or writes. Replaces the
# scripts of clicks that only took pictures. Clicks are on a 1036x640 window. Pictures stay in the printed folder.
# Usage: B=BUILD sh tests/settings/pages.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vsettings}
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d /tmp/voidix-pages.XXXXXX) || exit 1
echo "Pictures in $T"
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
run() {   # NAME PAGE-ROW SCRIPT-LINES: the page is opened by its row in the sidebar; "end" quits
	d=$T/$1; mkdir -p "$d/sock" "$d/socks" "$d/look" "$d/home"
	sh "$HERE/setup.sh" "$d" > /dev/null 2>&1
	printf 'palette 4\nanim off\n' > "$d/look/look"
	# the stand-in for the disk password's program: wants "oldpass", takes a moment
	cat > "$d/vdiskpw" <<FAKE
#!/bin/sh
read old; read new
echo "\$old|\$new" >> "$d/diskpw.txt"
sleep .3
[ "\$old" = oldpass ] || { echo "The current password is wrong."; exit 1; }
FAKE
	chmod 755 "$d/vdiskpw"
	{ echo "500 click 90 $2"; printf '%s\n' "$3"; } > "$d/script"
	python3 -I "$HERE/fakes.py" "$d/socks" > "$d/fakes.log" 2>&1 & f=$!
	HH_OPENMAX=1 HH_NO_GRAB=1 HH_LOOK="$d/look" "$B/hh" "$d/sock" /usr/share/fonts/inter "$d/script" 1036 640 > "$d/hh.log" 2>&1 & h=$!
	for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$d/sock/wayland-0" ] && [ -S "$d/socks/wifi" ] && break; sleep .05; done
	env -i PATH=/usr/bin:/bin LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-}" XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$d/look" HOME="$d/home" \
		VSETTINGS_ROOT="$d/work/sroot" VSETTINGS_POWER="$d/socks/power" VSETTINGS_WIFI="$d/socks/wifi" VSETTINGS_DISKPW="$d/vdiskpw" \
		timeout 12 "$APP" > "$d/app.log" 2>&1 & a=$!
	wait $h; wait $a; kill $f 2>/dev/null; wait $f 2>/dev/null
}
sent() { grep -qx "$2" "$T/$1/socks/log.txt" && ok "$3" || bad "$3: $(tr '\n' ';' < "$T/$1/socks/log.txt" | tail -c 300)"; }

(run display 145 "800 click 522 286
1100 click 962 464
1400 click 962 524
1700 shot $T/display.ppm
1800 quit") &
(run power 225 "800 click 962 300
1100 click 580 540
1400 click 580 624
1700 shot $T/power.ppm
1800 quit") &
(run wifi 185 "800 click 944 361
1200 click 320 402
2100 shot $T/scan.ppm
2200 click 600 460
2600 type password1
3300 shot $T/join.ppm
3400 key 28
3900 shot $T/joined.ppm
4000 quit") &
(run apps 501 "800 click 822 284
1200 click 942 284
1600 shot $T/trust.ppm
1700 click 423 538
2100 shot $T/trusted.ppm
2200 quit") &
wait
# the disk password: not the current one, two different new ones, then right
form() { echo "800 click 600 200
900 type $1
1500 click 600 244
1600 type $2
2300 click 600 288
2400 type $3
3100 click 356 340
4100 shot $T/$4.ppm
4200 quit"; }
(run wrong 541 "$(form wrongold newpass12 newpass12 wrong)") &
(run differ 541 "$(form oldpass newpass12 newpass13 differ)") &
(run right 541 "$(form oldpass newpass12 newpass12 right)") &
(run short 541 "$(form oldpass new new short)") &
wait
sent display "power< idle dim 60" "dim after 1 min"
sent display "power< mute 1" "mute"
sent display "power< mic 1" "microphone on"
sent power "power< powersaver 1" "power saver on"
sent power "power< idle lock 300" "lock after 5 min"
sent power "power< idle sleep 300" "sleep after 5 min"
sent wifi "wifi< forget 436166652057694669" "forget a saved network"
sent wifi "wifi< scan" "look for networks"
grep -q "^wifi< add 4e65696768626f75722d32 .*" "$T/wifi/socks/log.txt" && ok "join the second network with its password" || bad "join: $(tr '\n' ';' < "$T/wifi/socks/log.txt")"
R=work/sroot/etc/voidix
grep -qx librewolf "$T/apps/$R/background" && ok "an app may stay open in the background" || bad "background: $(cat "$T/apps/$R/background")"
grep -qx librewolf "$T/apps/$R/trusted" && ok "an app is trusted after the question" || bad "trusted: $(cat "$T/apps/$R/trusted")"
[ "$(cat "$T/wrong/diskpw.txt" 2>/dev/null)" = "wrongold|newpass12" ] && ok "disk password: a wrong current one is passed on and refused" || bad "wrong: $(cat "$T/wrong/diskpw.txt")"
[ ! -e "$T/differ/diskpw.txt" ] && ok "two different new passwords change nothing" || bad "differ: $(cat "$T/differ/diskpw.txt")"
[ ! -e "$T/short/diskpw.txt" ] && ok "a new password under 8 characters changes nothing" || bad "short: $(cat "$T/short/diskpw.txt")"
[ "$(cat "$T/right/diskpw.txt" 2>/dev/null)" = "oldpass|newpass12" ] && ok "the right ones are passed on once" || bad "right: $(cat "$T/right/diskpw.txt")"
cmp -s "$T/wrong.ppm" "$T/right.ppm" && bad "a refused and an accepted password look the same" || ok "a refused and an accepted password look different"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
