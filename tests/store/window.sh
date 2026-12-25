#!/bin/bash
# The bin on the cards of the Apps window (desktop/vapps/store.c), with made-up apps in a root of its own (VSTORE_ROOT) on the
# headless compositor: nothing of the system is touched. As root, after `sh tools/voidix/bd.sh plain` and
# `sh tests/vcomp-headless/build.sh`. About 5 seconds.
#   usage: bash tests/store/window.sh [FOLDER-FOR-PICTURES]        (B = the build folder)
# Two columns of cards by name: One | Three (a part of Voidix), Two (not installed). The window is at 202,130.
B=${B:-$HOME/vwork/plain}; V=$B/desktop/vapps/vstore; HH=$B/hh; PIC=$1
[ -x "$V" ] && [ -x "$HH" ] || { echo "needs $V and $HH: build first"; exit 1; }
T=$(mktemp -d /var/tmp/vstore-window.XXXXXX); chmod 755 "$T"; CG=/sys/fs/cgroup/vstore-window-$$; HOMEDIR=$(getent passwd 0 | cut -d: -f6)
trap 'echo 1 > $CG/cgroup.kill; sleep 0.1; find $CG -depth -type d -exec rmdir {} \; 2>/dev/null; rm -rf "$T"' EXIT
mkdir -p "$CG/store" "$CG/apps"
pass=0 fail=0
ok() { if eval "$2"; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1   [$2]"; fi; }

# run NAME: a fresh root, the script on stdin, then $R is the root as it is afterwards
run() {
	D=$T/$1 R=$T/$1/root; C=$R/var/lib/voidix/store/catalog
	mkdir -p "$D/s" "$C"/{one,two,three} "$R/var/apps/one/bin" "$R/usr/share/apps" "$R$HOMEDIR/.apps/one" "$R/sys/fs" "$R/run" "$R/etc/voidix"
	ln -s "$CG" "$R/sys/fs/cgroup"; echo 1 > "$C/serial"; echo mine > "$R$HOMEDIR/.apps/one/file"
	printf 'name = One\nabout = The first\nversion = 158.0.8127.36\ndata = Its settings\nsource = voidix:one.tar.zst - one.tar.zst\n' > "$C/one/info"
	printf 'name = Two\nabout = The second\nversion = 1\nsource = voidix:two.tar.zst - two.tar.zst\n' > "$C/two/info"
	printf 'name = Three\nabout = The third\nversion = 1\nsystem = yes\n' > "$C/three/info"
	printf 'name = One\ncommand = /var/apps/one/bin/one\n' > "$R/var/apps/one.app"; echo "version = ${HAVE:-158.0.8127.36}" > "$R/var/apps/one/.store"
	printf 'name = Three\ncommand = /usr/bin/true\n' > "$R/usr/share/apps/three.app"
	sed "s,SHOT,$D/," > "$D/script"
	HH_SCALE=1 HH_ANIM=0 "$HH" "$D/s" /usr/share/fonts/inter "$D/script" 1440 900 > "$D/hh.log" 2>&1 & H=$!
	for k in 1 2 3 4 5 6 7 8 9 10; do [ -S "$D/s/wayland-0" ] && break; sleep 0.1; done
	VSTORE_ROOT=$R VSTORE_BASE=http://127.0.0.1:9/ XDG_RUNTIME_DIR=$D/s WAYLAND_DISPLAY=wayland-0 "$V" > "$D/app.log" 2>&1 & P=$!
	wait $H; kill $P 2>/dev/null; wait $P 2>/dev/null
	[ -z "$PIC" ] || for f in "$D"/*.ppm; do [ ! -f "$f" ] || cp "$f" "$PIC/$1-$(basename "$f")"; done
}
there() { [ -f "$R/var/apps/one.app" ] && [ -d "$R/var/apps/one" ]; }
same() { cmp -s "$T/$1.ppm" "$T/$2.ppm"; }

BIN="692 344" CANCEL="726 516" REMOVE="844 516" TOGGLE="878 446"
run look <<< "900 move 1300 800
1000 shot SHOTrest.ppm
1050 move $BIN
1200 shot SHOTover.ppm
1250 click $BIN
1450 shot SHOTask.ppm
1500 click $CANCEL
1700 move 1300 800
1800 shot SHOTcancelled.ppm
1900 quit"
ok "the bin lights up under the pointer" '! same look/rest look/over'
ok "a click on it asks" '! same look/over look/ask'
ok "Cancel goes back to the cards" 'same look/rest look/cancelled'
ok "and deletes nothing" there
run remove <<< "900 click $BIN
1200 click $REMOVE
2200 move 1300 800
2300 shot SHOTafter.ppm
2400 quit"
ok "Remove deletes the app" '[ ! -e $R/var/apps/one.app ] && [ ! -e $R/var/apps/one ]'
ok "what the user made in it stays" '[ "$(cat $R$HOMEDIR/.apps/one/file)" = mine ]'
run data <<< "900 click $BIN
1100 click $TOGGLE
1300 click $REMOVE
2300 quit"
ok "with Also delete it goes too" '[ ! -e $R/var/apps/one ] && [ ! -e $R$HOMEDIR/.apps/one ]'
run others <<< "900 move 1300 800
1000 shot SHOTrest.ppm
1100 click 1074 344
1300 click $REMOVE
1500 quit"
ok "nothing to delete on a part of Voidix" '[ -f $R/usr/share/apps/three.app ] && there'
HAVE=157.0.1000.10 run update <<< "900 move 1300 800
1000 shot SHOTrest.ppm
1100 click $BIN
1300 shot SHOTask.ppm
1400 quit"
ok "it is there when an update is, too" '! same update/rest update/ask && there'
echo "$pass passed, $fail failed"; [ $fail = 0 ]
