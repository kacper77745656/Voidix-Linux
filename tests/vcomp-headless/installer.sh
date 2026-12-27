#!/bin/bash
# The installer app (desktop/vapps/installer.c) on the headless compositor with a stand-in for vinstall (installer-vinstall.sh):
# no disk is touched. After `sh tools/voidix/bd.sh plain live-progs` and `sh tools/voidix/bhh.sh plain`. About 15 seconds, up to 30
# on a busy computer; the runs go side by side.
#   usage: bash tests/vcomp-headless/installer.sh [FOLDER-FOR-PICTURES]        (B = the build folder)
B=${B:-$HOME/vwork/plain}; V=$B/desktop/vapps/vinstaller; HH=$B/hh; PIC=$1; HERE=$(cd "$(dirname "$0")" && pwd)
[ -x "$V" ] && [ -x "$HH" ] || { echo "needs $V and $HH: build first"; exit 1; }
T=$(mktemp -d /var/tmp/installer.XXXXXX); chmod 755 "$T"
trap 'rm -rf "$T"' EXIT
pass=0 fail=0
ok() { if eval "$2"; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1   [$2]"; fi; }
PW=correcthorse7
# The times in the scripts are for an idle computer: they are stretched when others are using it (SLOW=1.5 sets it by hand).
SLOW=${SLOW:-$(awk -v n="$(nproc)" '{ s = 1 + $1 / n; if (s > 3) s = 3; print s }' /proc/loadavg)}

running() { local s=; read -r _ _ s _ < "/proc/$1/stat" && [ "$s" != Z ]; } 2>/dev/null

# run NAME SCALE W H MODE: the script on stdin (SHOT = its folder; W and H in physical pixels, places in logical ones). WIFI=1: a network is saved. LOOKIN=1:
# while vinstall works, the app's memory and every command line are searched for the password; then vinstall may end.
run() {
	local D=$T/$1; mkdir -p "$D/s" "$D/fake" "$D/wifi" "$D/look" "$D/bin"
	echo "$5" > "$D/fake/mode"; echo "$SLOW" > "$D/fake/slow"
	[ -z "$WIFI" ] || printf '# networks\n486f6d65204e6574 %s\n' "$(printf secretwifi | od -An -tx1 | tr -d ' \n')" > "$D/wifi/networks"
	sed "s,SHOT,$D/," | awk -v s="$SLOW" '{ $1 = int($1 * s); print }' > "$D/script"
	printf '#!/bin/sh\necho "reboot $*" >> "$FAKE/calls"\n' > "$D/bin/reboot"; chmod 755 "$D/bin/reboot"
	VOIDIX_KEYBOARD=$D/keyboard HH_SCALE=$2 HH_ANIM=0 HH_OPENMAX=1 "$HH" "$D/s" /usr/share/fonts/inter "$D/script" "$3" "$4" > "$D/hh.log" 2>&1 & local H=$!
	for k in 1 2 3 4 5 6 7 8 9 10; do [ -S "$D/s/wayland-0" ] && break; sleep 0.1; done
	PATH=$D/bin:$PATH FAKE=$D/fake VOIDIX_KEYBOARD=$D/keyboard VINSTALL=$HERE/installer-vinstall.sh INSTALLER_WIFI=$D/wifi XDG_RUNTIME_DIR=$D/s \
		WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR=$D/look "$V" > "$D/app.log" 2>&1 & local P=$!
	if [ -n "$LOOKIN" ]; then
		sleep "$(awk -v s="$SLOW" 'BEGIN { print 6.5 * s }')"
		echo "$PW" > "$D/word"                             # (from a file: not on this command line either)
		cat /proc/[0-9]*/cmdline 2>/dev/null | tr '\0' '\n' | grep -cFf "$D/word" > "$D/argv"
		python3 -I "$HERE/installer-memory.py" $P "$PW" secretwifi "Samsung SSD 980" > "$D/memory"
		touch "$D/fake/go"
	fi
	# Was the app still there when the display ended? Without a display it ends by itself, so only what is seen before that counts.
	local seen=no last=no
	while :; do
		if running $P; then seen=yes; else seen=no; fi
		running $H || break
		last=$seen; sleep 0.05
	done
	wait $H; [ $last = no ] || echo yes > "$D/alive"
	kill $P 2>/dev/null; wait $P 2>/dev/null; echo $? > "$D/exit"
	[ -z "$PIC" ] || for f in "$D"/*.ppm; do [ ! -f "$f" ] || cp "$f" "$PIC/$(basename "$D")-$(basename "$f")"; done
}
same() { cmp -s "$T/$1.ppm" "$T/$2.ppm"; }
calls() { tr '\n' ' ' < "$T/$1/fake/calls"; }
told() { cat "$T/$1/fake/input" 2>/dev/null; }

# Keyboard only, scale 2: Enter through Welcome and Your PC, the first disk with Tab and Enter, the password (Enter goes to the
# second field), the time zone by its country, Wi-Fi off with the space bar, ERASE; the window is asked to close while it installs.
WIFI=1 LOOKIN=1 run keys 2 2880 1800 slow <<E &
900 key 28
1400 key 28
1800 key 15
1950 key 28
2100 key 28
2400 type $PW
2600 key 28
2700 type $PW
2900 shot SHOTpassword.ppm
2950 key 15
3050 key 28
3300 type pol
3550 shot SHOTzones.ppm
3600 key 28
3850 key 15
3950 key 57
4050 shot SHOTsettings.ppm
4100 key 15
4200 key 15
4300 key 28
4600 type eras
4750 key 28
4900 shot SHOTnotyet.ppm
4950 type e
5050 shot SHOTconfirm.ppm
5100 key 28
5700 shot SHOTrun.ppm
5750 key 28
6000 shot SHOTdetails.ppm
6050 chord 56 62
6300 shot SHOTstays.ppm
8300 shot SHOTdone.ppm
8400 key 28
8800 quit
E
# Mouse only (but for the words), scale 1: disks that cannot be chosen, Back, Show, the list of zones closed by a click beside it.
WIFI=1 run mouse 1 1920 1080 ok <<E &
900 click 1365 1045
1400 click 765 1045
1900 shot SHOTrescanned.ppm
1950 click 1370 1045
2300 move 300 900
2400 shot SHOTdisks.ppm
2450 click 1068 417
2550 click 1068 495
2650 click 1068 573
2750 move 300 900
2850 shot SHOTnone.ppm
2900 click 1373 1045
2950 move 300 900
3000 shot SHOTnone2.ppm
3050 click 1068 339
3150 click 1068 261
3250 click 1373 1045
3500 click 904 234
3600 type $PW
3750 click 904 280
3850 type $PW
4000 shot SHOThidden.ppm
4050 click 1132 234
4200 shot SHOTshown.ppm
4250 click 1362 447
4500 shot SHOTzones.ppm
4550 click 300 900
4750 click 1373 1045
5000 click 1300 1045
5100 shot SHOTred.ppm
5150 click 828 453
5250 type erase
5400 shot SHOTconfirm.ppm
5450 click 1365 1045
6700 shot SHOTdone.ppm
6800 click 1373 1045
7100 quit
E
run failing 1 800 600 fail <<E &
900 key 28
1400 key 28
1800 key 15
1950 key 28
2100 key 28
2400 type $PW
2600 key 28
2700 type $PW
2900 key 28
3200 type erase
3400 key 28
4400 shot SHOTfailed.ppm
4500 key 28
4900 shot SHOTagain.ppm
5000 quit
E
run crash 1 1024 768 crash <<E &
900 key 28
1400 key 28
1800 key 15
1950 key 28
2100 key 28
2400 type $PW
2600 key 28
2700 type $PW
2900 key 28
3200 type erase
3400 key 28
4400 shot SHOTfailed.ppm
4500 key 15
4600 key 28
5000 quit
E
# Passwords that are too short or not the same, letters typed right before Enter, Esc goes back and nothing is started.
run wrong 1 1024 768 ok <<E &
900 key 28
1400 key 28
1800 key 15
1950 key 28
2100 key 28
2400 type short
2401 key 28
2402 type short
2550 shot SHOTshort.ppm
2600 key 28
2700 shot SHOTshort2.ppm
2750 type er1
2950 shot SHOTdiffer.ppm
3000 key 28
3200 key 1
3400 key 1
3600 key 1
3800 key 1
4000 shot SHOTwelcome.ppm
4100 key 1
4200 shot SHOTwelcome2.ppm
4300 quit
E
run noscan 1 1024 768 noscan <<E &
900 key 28
1400 shot SHOTpc.ppm
1450 key 28
1700 shot SHOTstill.ppm
1800 quit
E
for m in dark ok; do run pc-$m 1 1024 768 $m <<E & done
900 key 28
1400 shot SHOTpc.ppm
1500 quit
E
for m in none raid; do run disk-$m 1 800 600 $m <<E & done
900 key 28
1400 key 28
1900 shot SHOTdisk.ppm
2000 click 500 262
2200 key 28
2400 quit
E
run odd 1 1024 768 odd <<E &
900 key 28
1400 key 109
1600 shot SHOTpc.ppm
1700 key 28
2100 shot SHOTdisk.ppm
2200 quit
E
# US is chosen with the keyboard (Shift and Tab twice from Continue); Shift and 2 is then an @. The PC went off last time.
run hot 1 1024 768 hot <<E &
800 shot SHOTuk.ppm
900 chord 42 15
1000 chord 42 15
1100 key 28
1500 shot SHOTus.ppm
2200 key 15
2300 key 15
2400 key 28
2900 key 28
3300 key 15
3450 key 28
3600 key 28
3900 type abcdefg
4100 chord 42 3
4300 key 28
4400 type abcdefg
4600 chord 42 3
4800 shot SHOTpassword.ppm
4900 key 28
5200 type erase
5400 key 28
6300 shot SHOTwarm.ppm
7400 shot SHOTpaused.ppm
7500 quit
E
run try 1 1024 768 ok <<E &
900 click 330 733
1500 quit
E
wait

ok "keyboard: the whole way" '[ "$(calls keys)" = "hardware disks install reboot  " ]'
ok "vinstall gets the disk, its size and model, and the settings" '[ "$(told keys)" = "disk=/dev/nvme0n1
size=1000204886016
model=Samsung SSD 980 PRO 1TB
password=$PW
timezone=Europe/Warsaw
wifi=no
keyboard=gb" ]'
ok "ERAS is not enough, also not with Enter" '! same keys/notyet keys/confirm && [ "$(grep -c install "$T/keys/fake/calls")" = 1 ]'
# The bar in a picture, in percent: two long pieces of a row, each of one colour, with the same colour before and behind them. Step 5 of 6 has begun, but vinstall said 55.
bar() {
	python3 -I - "$T/$1.ppm" <<'P'
import collections, sys
d = open(sys.argv[1], "rb").read().split(b"\n", 3); w, h = map(int, d[1].split()); px = d[3]; found = collections.Counter()
for y in range(h):
    row = px[y * w * 3:(y + 1) * w * 3]; runs = []; at = 0
    while at < w:
        c = row[at * 3:at * 3 + 3]; end = at + 1
        while end < w and row[end * 3:end * 3 + 3] == c: end += 1
        if end - at >= w // 20: runs.append((at, end))
        at = end
    for (a, b), (c, e) in zip(runs, runs[1:]):
        if a > w // 20 and e < w - w // 20 and c - b < w // 60 and row[a * 3 - 30:a * 3 - 27] == row[e * 3 + 30:e * 3 + 33]: found[round(100 * (b - a) / (e - a))] += 1
print(found.most_common(1)[0][0] if found else "none")
P
}
ok "the bar shows how far vinstall is, not which step it is" 'b=$(bar keys/run) && [ "$b" -ge 53 ] && [ "$b" -le 57 ]'
ok "Details opens the log" '! same keys/run keys/details'
ok "the window stays open while it installs" '! same keys/details keys/stays && ! same keys/stays keys/done && [ -f "$T/keys/alive" ]'
ok "the password is not on a command line" '[ "$(cat "$T/keys/argv")" = 0 ] && ! grep -q "$PW" "$T/keys/fake/calls"'
ok "nor left in the app's memory, nor is the Wi-Fi one (the search itself finds a disk's name)" 'read a b c < "$T/keys/memory" && [ "$a $b" = "0 0" ] && [ "$c" -gt 0 ]'
ok "nor in a log" '! grep -rqs "$PW" "$T"/*/app.log "$T"/*/hh.log'
ok "mouse: the whole way, with a new scan" '[ "$(calls mouse)" = "hardware rescan hardware disks install reboot  " ]'
ok "no disk is chosen at first; the stick, small and read-only ones cannot be" 'same mouse/disks mouse/none'
ok "Continue does nothing without a disk" 'same mouse/none mouse/none2'
ok "the last disk clicked is the one, London and the Wi-Fi are kept" '[ "$(told mouse | grep -v password)" = "disk=/dev/nvme0n1
size=1000204886016
model=Samsung SSD 980 PRO 1TB
timezone=Europe/London
wifi=keep
keyboard=gb" ]'
ok "Show shows the password" '! same mouse/hidden mouse/shown'
ok "the red button needs the word" '! same mouse/red mouse/confirm'
ok "failed: its page, then the disks again" '! same failing/failed failing/again && [ "$(calls failing)" = "hardware disks install disks " ]'
ok "vinstall ends without a word: failed, and Close closes" '! same crash/failed failing/failed && [ "$(cat "$T/crash/exit")" = 0 ] && [ ! -f "$T/crash/alive" ]'
ok "a short password does not go on" 'same wrong/short wrong/short2 && ! same wrong/short2 wrong/differ'
ok "Esc goes back to Welcome and stays there" 'same wrong/welcome wrong/welcome2 && [ "$(calls wrong)" = "hardware disks " ] && [ -f "$T/wrong/alive" ]'
ok "a scan that fails does not go on" 'same noscan/pc noscan/still && [ "$(calls noscan)" = "hardware " ]'
ok "a disk that the firmware hides is shown, but nothing can be done with it" '! same disk-none/disk disk-raid/disk && [ "$(calls disk-raid)" = "hardware disks " ] && [ -f "$T/disk-raid/alive" ]'
ok "broken output of a scan is left out" '[ -f "$T/odd/alive" ] && [ "$(calls odd)" = "hardware disks " ]'
ok "US: saved for the other programs, Shift and 2 types @, and vinstall gets it" '[ "$(cat "$T/hot/keyboard")" = us ] && [ "$(told hot | grep -E "password|keyboard")" = "password=abcdefg@
keyboard=us" ] && ! same hot/uk hot/us'
ok "UK is not saved when nobody chose" '[ ! -e "$T/keys/keyboard" ]'
ok "no driver for the graphics card: it warns" '[ -s "$T/pc-dark/pc.ppm" ] && ! same pc-dark/pc pc-ok/pc'
ok "too hot: it says so" '! same hot/warm hot/paused'
ok "Try Voidix first closes it" '[ ! -f "$T/try/alive" ] && [ "$(cat "$T/try/exit")" = 0 ] && [ ! -f "$T/try/fake/calls" ]'
echo "$pass passed, $fail failed"; [ $fail = 0 ]
