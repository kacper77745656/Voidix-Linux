#!/bin/sh
# (2026-12-27) A megabyte is pasted into the Terminal app while a program that copies its input to the screen runs in it, and
# into one that never reads: every byte arrives in the first, and with both the window goes on (a second tab opens and answers).
# Until then the window waited for the program, and the program for the window. In the headless compositor (hh, built by bhh.sh).
R=$(cd "$(dirname "$0")/../.." && pwd)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}
VT=${VT:-$B/desktop/vapps/vterminal}
T=$(mktemp -d "${TMPDIR:-/tmp}/paste.XXXXXX") || exit 1
trap 'rm -rf "${T:?}"' EXIT
one() {                                          # NAME COMMAND
	d=$T/$1; mkdir -p "$d/sock" "$d/look"; echo "palette 4" > "$d/look/look"
	seq -f "line %.0f of a long text that is pasted into the terminal" 1 20000 > "$d/big"
	cat > "$d/script" <<S
1200 clipfile $d/big
2000 chord 29 42 47
4500 click 545 196
5500 type touch second-tab
6500 key 28
7500 quit
S
	export HOME="$d" XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$d/look"
	HH_SCALE=2 HH_NO_DEBUG=1 HH_LOOK="$d/look" VCOMP_APPS_DIR="$R/desktop/apps" "$HH" "$d/sock" /usr/share/fonts/inter "$d/script" 2880 1800 > "$d/hh.log" 2>&1 & h=$!
	while [ ! -e "$d/sock/wayland-0" ] && kill -0 $h 2>/dev/null; do sleep 0.02; done
	"$VT" --cmd "cd '$d'; stty raw -echo; $2" > "$d/vt.log" 2>&1 & v=$!
	wait $h
	sleep 0.3; kill -9 $v 2>/dev/null; wait $v 2>/dev/null
}
(one reads "tee got") & (one never "sleep 30") & wait
fail=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fail=1; }
want=$(wc -c < "$T/reads/big") got=$(cat "$T/reads/got" 2>/dev/null | wc -c)
[ "$want" = "$got" ] && ok "every byte of a long paste arrives ($got)" || bad "a long paste: $got of $want bytes arrived"
for n in reads never; do [ -e "$T/$n/second-tab" ] && ok "$n: the window goes on" || bad "$n: the window hangs"; done
exit $fail
