#!/bin/bash
# The Updates page of Settings on the headless compositor, with a stand-in for vupdate: nothing is downloaded or changed. 10 seconds.
#   usage: bash tests/vcomp-headless/settings-updates.sh [FOLDER-FOR-PICTURES]        (B = the build folder)
B=${B:-$HOME/vwork/plain}; PIC=$1
T=$(mktemp -d /var/tmp/updates.XXXXXX); trap 'rm -rf "$T"' EXIT
pass=0 fail=0
ok() { if eval "$2"; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1   [$2]"; fi; }
cat > "$T/vupdate" <<'V'
#!/bin/bash
# `vupdate start check|install`: writes what the file MODE says. A status is "state" and the lines that belong to it.
D=$(dirname "$0")/$NAME; S=$D/root/run/vupdate/status; echo "$*" >> "$D/calls"
put() { printf '%s\n' "$@" > "$S.new"; mv "$S.new" "$S"; }
N=("name m105" "date 2026-12-27" "size 14300000" "programs 5" "news The desktop starts faster." "news Wi-Fi finds networks again after sleep, also when the computer slept for a long time and the network has moved to another channel in between.")
P=("name m105" "date 2026-12-27" "size 281000000" "programs 1" "kernel 7.3.11" "fits NVIDIA graphics card" "only-fits yes")
[ $NAME != parts ] || N=("${P[@]}")
( exec < /dev/null > /dev/null 2>&1
if [ "$2" = check ]; then put "state checking" "pid $BASHPID"; sleep 0.2
	case $NAME in
	uptodate) put "state uptodate" "name m104" ;;
	failed) put "state failed" "error The internet could not be reached, or there is no list of updates there. Try again later." ;;
	parts) put "state available" "${P[@]}" ;;
	*) put "state available" "${N[@]}" "kernel 7.3.11" ;;
	esac
else
	put "state working" "pid $BASHPID" "${N[@]}" "kernel 7.3.11" "step Building the kernel for this computer" "progress 42" "heat 71"; sleep 1.2
	[ $NAME = died ] || put "state restart" "${N[@]}" "kernel 7.3.11"
fi ) &
V
chmod 755 "$T/vupdate"
run() {          # NAME W H: the script on the input
	local D=$T/$1; mkdir -p "$D/s" "$D/look" "$D/root/run/vupdate" "$D/root/usr/share/apps" "$D/root/etc/voidix" "$D/home"
	printf 'palette 4\nanim off\nmaxgap 0\n' > "$D/look/look"
	sed "s,SHOT,$D/," > "$D/script"
	python3 -I - "$D/power" > "$D/power.log" <<'P' &
import socket, sys
s = socket.socket(socket.AF_UNIX); s.settimeout(6); s.bind(sys.argv[1]); s.listen(1); c, _ = s.accept(); c.settimeout(8)
c.sendall(b"brightness 68 100\nvolume 42 0\n")
while True:
    d = c.recv(256)
    if not d: break
    print(d.decode(errors="replace"), flush=True)
P
	local pp=$!
	HH_OPENMAX=1 HH_LOOK="$D/look" "$B/hh" "$D/s" /usr/share/fonts/inter "$D/script" "$2" "$3" > "$D/hh.log" 2>&1 & local h=$!
	for _ in $(seq 20); do [ -S "$D/s/wayland-0" ] && [ -S "$D/power" ] && break; sleep 0.05; done
	NAME=$1 XDG_RUNTIME_DIR=$D/s WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR=$D/look VSETTINGS_ROOT=$D/root VSETTINGS_HOME=$D/home VSETTINGS_POWER=$D/power VSETTINGS_WIFI=$T/none \
		VSETTINGS_VUPDATE=$T/vupdate "$B/desktop/vapps/vsettings" --page 6 > "$D/app.log" 2>&1 & local a=$!
	wait $h; kill $a $pp 2>/dev/null; wait $a 2>/dev/null; echo $? > "$D/exit"
	[ -z "$PIC" ] || for f in "$D"/*.ppm; do cp "$f" "$PIC/$1-$(basename "$f")"; done
}
same() { cmp -s "$T/$1.ppm" "$T/$2.ppm"; }
calls() { tr '\n' ',' < "$T/$1/calls"; }
# Looks when it is opened; the button installs; the window is redrawn while it works; the last button asks for the restart.
run all 1036 640 <<E &
300 move 5 5
900 shot SHOTready.ppm
1000 click 930 132
1500 move 5 5
1700 shot SHOTworking.ppm
2900 shot SHOTrestart.ppm
3000 click 930 132
3300 quit
E
for m in uptodate failed; do run $m 1036 640 <<E & done
300 move 5 5
900 shot SHOTpage.ppm
1000 click 930 132
1600 quit
E
run parts 1036 640 <<E &
300 move 5 5
900 shot SHOTready.ppm
1000 click 930 132
1500 move 5 5
1700 shot SHOTworking.ppm
2900 shot SHOTrestart.ppm
3300 quit
E
run died 640 420 <<E &
300 move 5 5
900 shot SHOTready.ppm
1000 click 535 132
1500 move 5 5
1700 shot SHOTworking.ppm
2900 shot SHOTdied.ppm
3000 quit
E
wait
ok "it looks when the page is opened, installs with the button" '[ "$(calls all)" = "start check,start install," ]'
ok "new, working and done look different" '! same all/ready all/working && ! same all/working all/restart'
ok "Restart asks for the restart" 'grep -q "ask reboot" "$T/all/power.log"'
ok "new parts: offered, fitted, done, and it looks different from an update" '[ "$(calls parts)" = "start check,start install," ] && ! same parts/ready all/ready && ! same parts/working all/working && ! same parts/restart all/restart'
ok "up to date: Look again" '[ "$(calls uptodate)" = "start check,start check," ]'
ok "failed: Try again" '[ "$(calls failed)" = "start check,start check," ] && ! same failed/page uptodate/page'
ok "a vupdate that was stopped is noticed (small window)" '[ "$(calls died)" = "start check,start install," ] && ! same died/working died/died'
echo "$pass passed, $fail failed"; [ $fail = 0 ]
