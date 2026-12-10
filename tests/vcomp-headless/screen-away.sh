#!/bin/sh
# A pending callback must not force an expired deadline while the display is away.
set -eu
B=${B:-$HOME/vwork/plain}
T=$(mktemp -d /tmp/vcomp-away.XXXXXX)
trap 'if [ -n "${HP:-}" ]; then kill "$HP" 2>/dev/null || true; fi; if [ -n "${AP:-}" ]; then kill "$AP" 2>/dev/null || true; fi; rm -rf "$T"' EXIT
mkdir -p "$T/sock" "$T/home" "$T/cg" "$T/uid"
cat > "$T/script" <<'SCRIPT'
900 noframes 1
1000 screen 0
3600 deadline
3900 screen 1
4000 deadline
4200 noframes 0
5000 quit
SCRIPT
export HOME="$T/home" XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0
export HH_NO_DEBUG=1 VCOMP_APPS_CGROUP="$T/cg" VCOMP_APPS_UIDS="$T/uid" VCOMP_BACKGROUND="$T/absent"
"$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" 1280 800 > "$T/hh.log" 2>&1 &
HP=$!
i=0
while [ ! -S "$T/sock/wayland-0" ]; do
	i=$((i + 1))
	[ "$i" -lt 100 ] || { cat "$T/hh.log"; exit 1; }
	sleep 0.02
done
"$B/desktop/vtestwin/vtestwin" win frame-test 600 400 2a6a8a --secs 6 --anim-on > "$T/app.log" 2>&1 &
AP=$!
wait "$HP"
HP=
wait "$AP" || true
AP=
awk '
/hh: deadlines/ {
	n++
	if (n == 1 && $3 != 0 && $4 == 0) away = 1
	if (n == 2 && $4 > 0) returned = 1
}
END {
	if (n != 2 || !away || !returned) exit 1
}' "$T/hh.log" || { cat "$T/hh.log"; exit 1; }
if grep -q 'frame watch:' "$T/hh.log"; then cat "$T/hh.log"; exit 1; fi
grep -q 'FRAMES' "$T/app.log" || { cat "$T/app.log"; exit 1; }
echo 'PASS: pending frame sleeps while screen is away and its deadline restarts on return'
