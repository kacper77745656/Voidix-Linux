#!/bin/sh
# Check client damage across rotating GPU buffers and a resize.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
B=${B:-$HOME/vwork/plain}
T=$(mktemp -d /tmp/dmabuf-damage.XXXXXX)
trap 'if [ -n "${HP:-}" ]; then kill "$HP" 2>/dev/null || true; fi; if [ -n "${AP:-}" ]; then kill "$AP" 2>/dev/null || true; fi; rm -rf "$T"' EXIT
mkdir -p "$T/sock" "$T/home" "$T/cg" "$T/uid"
wayland-scanner client-header "$R/desktop/protocol/xdg-shell.xml" "$T/xdg-client.h"
wayland-scanner private-code "$R/desktop/protocol/xdg-shell.xml" "$T/xdg.c"
wayland-scanner client-header "$R/desktop/protocol/linux-dmabuf-v1.xml" "$T/dmabuf-client.h"
wayland-scanner private-code "$R/desktop/protocol/linux-dmabuf-v1.xml" "$T/dmabuf.c"
wayland-scanner client-header "$R/desktop/protocol/viewporter.xml" "$T/viewport-client.h"
wayland-scanner private-code "$R/desktop/protocol/viewporter.xml" "$T/viewport.c"
cc -O2 -I"$T" "$R/tests/vcomp-headless/dmabuf-damage.c" "$T/xdg.c" "$T/dmabuf.c" "$T/viewport.c" -lwayland-client -o "$T/client"
cat > "$T/script" <<'SCRIPT'
800 dmg before
1700 dmg first
2700 dmg second
3700 dmg resize
4700 dmg viewport
5700 dmg scaled
6700 shot viewport.ppm
7700 quit
SCRIPT
cd "$T"
export HOME="$T/home" XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0
export HH_NO_DEBUG=1 HH_GPU_TEX=1 HH_FAKE_DMABUF=1 HH_TEST_DMABUF_IMPORT=1
export VCOMP_APPS_CGROUP="$T/cg" VCOMP_APPS_UIDS="$T/uid" VCOMP_BACKGROUND="$T/absent"
"$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" 1280 800 >"$T/hh.log" 2>&1 &
HP=$!
i=0
while [ ! -S "$T/sock/wayland-0" ]; do
	i=$((i + 1))
	[ "$i" -lt 100 ] || { cat "$T/hh.log"; exit 1; }
	sleep 0.02
done
"$T/client" >"$T/client.log" 2>&1 &
AP=$!
wait "$AP" || { cat "$T/client.log"; exit 1; }
AP=
wait "$HP"
HP=
awk '
/hh: dmg first / { first = ($7 == 256) }
/hh: dmg second / { second = ($7 == 96) }
/hh: dmg resize / { resized = ($7 >= 120000) }
/hh: dmg viewport / { viewport = ($7 >= 80000) }
/hh: dmg scaled / { scaled = ($7 == 1444) }
END { if (!first || !second || !resized || !viewport || !scaled) exit 1 }
' "$T/hh.log" || { cat "$T/hh.log"; exit 1; }
echo 'PASS: rotating and scaled DMA-BUF damage stays small and geometry changes redraw the surface'
python3 - <<'PY'
from pathlib import Path
pixels = Path("viewport.ppm").read_bytes().split(b"\n", 3)[3]
updated = pixels.count(bytes.fromhex("3ac481"))
assert updated == 400 * 200, f"only {updated} pixels updated through the viewport"
print("PASS: scaled shared-memory damage updates the entire destination")
PY
