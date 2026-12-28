#!/bin/sh
# (2026-12-28) A program in ~/.local/bin (where Claude Code installs itself) starts by its name in the Terminal app, without any
# ~/.bashrc; a program there with the name of a system command does not take its place. In the headless compositor (hh).
R=$(cd "$(dirname "$0")/../.." && pwd)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}
VT=${VT:-$B/desktop/vapps/vterminal}
T=$(mktemp -d "${TMPDIR:-/tmp}/path.XXXXXX") || exit 1
trap 'rm -rf "${T:?}"' EXIT
mkdir -p "$T/sock" "$T/home/.local/bin"
printf '#!/bin/sh\necho started > "$HOME/own"\n' > "$T/home/.local/bin/my-program"
printf '#!/bin/sh\necho hidden > "$HOME/hidden"\n' > "$T/home/.local/bin/touch"
chmod 755 "$T/home/.local/bin/"*
printf '%s\n' '1500 type my-program' '1600 key 28' '2200 type touch system' '2300 key 28' '3200 quit' > "$T/script"
VCOMP_APPS_DIR=$R/desktop/apps HH_SCALE=2 HH_NO_GRAB=1 $HH "$T/sock" /usr/share/fonts/inter "$T/script" 2880 1800 > "$T/hh.log" 2>&1 &
HP=$!
sleep 0.6
env -i PATH=/usr/bin HOME="$T/home" XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 LD_LIBRARY_PATH="${LD_LIBRARY_PATH:-}" timeout 8 $VT > "$T/vt.log" 2>&1 &
wait $HP
fail=0
ok() { if eval "$2"; then echo "ok   $1"; else fail=1; echo "FAIL $1"; fi; }
ok "a program in ~/.local/bin starts by its name" '[ -f "$T/home/own" ]'
ok "a system command stays the system's" '[ -f "$T/home/system" ] && [ ! -f "$T/home/hidden" ]'
exit $fail
