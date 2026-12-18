#!/bin/sh
# Esc cancels an area capture and leaves idle windows alone. Ctrl+W closes.
set -eu
B=${B:-$HOME/vwork/plain}
T=$(mktemp -d /tmp/voidix-escape.XXXXXX)
echo "Logs in $T"
for app in vimage vpdf vsnip; do
	d=$T/$app
	mkdir -p "$d/sock" "$d/home" "$d/look"
	printf 'palette 4\nanim off\n' > "$d/look/look"
	: > "$d/script"
	if [ "$app" = vsnip ]; then
		cat >> "$d/script" <<SCRIPT
500 click 610 456
950 info
1050 key 1
SCRIPT
	fi
	cat >> "$d/script" <<SCRIPT
1400 info
1500 key 1
1750 info
1850 chord 29 17
2150 info
2300 quit
SCRIPT
	HH_LOOK="$d/look" "$B/hh" "$d/sock" /usr/share/fonts/inter "$d/script" 1440 900 > "$d/hh.log" 2>&1 &
	hp=$!
	for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$d/sock/wayland-0" ] && break; sleep 0.05; done
	XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$d/look" HOME="$d/home" \
		timeout 5 "$B/desktop/vapps/$app" > "$d/app.log" 2>&1 &
	ap=$!
	wait "$hp"
	wait "$ap"
	counts=$(awk '/^hh: [0-9]+ windows/ {printf "%s",$2}' "$d/hh.log")
	if [ "$app" = vsnip ]; then
		[ "$counts" = 1110 ]
		[ "$(grep -c '^hh: frame .* 1440x900$' "$d/hh.log")" = 1 ]
		[ -z "$(find "$d/home" -name '*.png')" ]
	else
		[ "$counts" = 110 ]
	fi
	echo "$app passed"
done
