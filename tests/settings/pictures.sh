#!/bin/sh
# (2026-12-06) Settings' list of pictures for the wallpaper (Personalisation page): every picture in Gallery (3 folders deep)
# and Downloads (1 deep), newest first, with no limit (maintainer chose "all of them"; before, the first 60 found in folder order).
# A home with 76 pictures that belong in the list (70 in Gallery at every depth, 6 in Downloads), each a minute newer than the
# one before, and files that do not belong: too deep, hidden, not a picture, and one whose path is too long for the look file
# (511 bytes). The pictures are not real ones: --pick N makes Settings try picture N of the list, and its log names the file
# ("vsettings: ... (PATH)"), which is all this needs. Picks 0, 60 and 75 must be the newest, the 61st and the oldest; 76 must
# find nothing.
# Usage: sh tests/settings/pictures.sh   (B = the build folder, after bd.sh and bhh.sh; default ~/vwork/plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VSET=${VSET:-$B/desktop/vapps/vsettings}
T=$(mktemp -d /tmp/claude-0/pictures.XXXXXX); mkdir -p $T/sock $T/root/var/lib/voidix/look; chmod 777 $T $T/sock
H=$T/home
mkdir -p $H/Gallery/a/b/c/d $H/Downloads/sub/sub2
i=0
pic() {   # FILE: one more picture, one minute newer than the last; its path goes in order.txt
	echo x > "$1"
	touch -d "2026-01-01 00:00:00 UTC + $i minutes" "$1"
	echo "$1" >> $T/order.txt
	i=$((i + 1))
}
for k in $(seq 0 69); do
	case $((k % 4)) in 0) d=$H/Gallery;; 1) d=$H/Gallery/a;; 2) d=$H/Gallery/a/b;; 3) d=$H/Gallery/a/b/c;; esac
	case $((k % 3)) in 0) x=png;; 1) x=jpg;; 2) x=JPEG;; esac
	pic $d/g$k.$x
done
for k in $(seq 0 4); do pic $H/Downloads/d$k.png; done
pic $H/Downloads/sub/s.jpg
echo x > $H/Gallery/a/b/c/d/too-deep.png
echo x > $H/Downloads/sub/sub2/too-deep.png
echo x > $H/Gallery/.hidden.png
echo x > $H/Gallery/notes.txt
long=$(printf 'L%.0s' $(seq 1 200))
mkdir -p $H/Gallery/$long/$long
echo x > $H/Gallery/$long/$long/$(printf 'n%.0s' $(seq 1 120)).png
touch -d "2027-01-01 UTC" $H/Gallery/a/b/c/d/too-deep.png $H/Downloads/sub/sub2/too-deep.png $H/Gallery/.hidden.png $H/Gallery/notes.txt $H/Gallery/$long/$long/*.png

printf '30000 quit\n' > $T/script
HH_SCALE=1 $HH $T/sock /usr/share/fonts/inter $T/script 1440 900 > $T/hh.log 2>&1 &
HP=$!
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
for n in 0 60 75 76; do
	env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 VSETTINGS_ROOT=$T/root VSETTINGS_HOME=$H \
		$VSET --page 4 --pick $n --secs 3 > $T/pick$n.log 2>&1
done
kill $HP 2>/dev/null; wait 2>/dev/null

pass=0; fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
picked() { grep -a '^vsettings: .* (/' $T/pick$1.log | sed 's/.* (\(\/.*\))$/\1/' | head -n 1; }
want() { tac $T/order.txt | sed -n "$(($1 + 1))p"; }
[ "$(wc -l < $T/order.txt)" = 76 ] && ok "76 pictures belong in the list" || bad "made $(wc -l < $T/order.txt)"
[ "$(picked 0)" = "$(want 0)" ] && ok "picture 0 is the newest ($(basename "$(want 0)"))" || bad "0: $(picked 0), wanted $(want 0)"
[ "$(picked 60)" = "$(want 60)" ] && ok "picture 60 is the 61st newest ($(basename "$(want 60)"): more than 60 are listed)" || bad "60: '$(picked 60)', wanted $(want 60)"
[ "$(picked 75)" = "$(want 75)" ] && ok "picture 75 is the oldest ($(basename "$(want 75)"))" || bad "75: '$(picked 75)', wanted $(want 75)"
[ -z "$(picked 76)" ] && ok "there is no picture 76: too deep, hidden, not a picture and a path too long are left out" || bad "76: $(picked 76)"
! grep -a -q 'runtime error\|ERROR: ' $T/pick*.log && ok "nothing from a checker in the logs" || bad "$(grep -a -h 'runtime error\|ERROR: ' $T/pick*.log | head -n 2)"
echo "pictures: $pass passed, $fail failed (files in $T)"
[ "$fail" = 0 ]
