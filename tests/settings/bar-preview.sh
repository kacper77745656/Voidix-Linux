#!/bin/sh
# Run after sh tools/voidix/bd.sh plain. This study has no settings writer.
set -eu
cd "$(dirname "$0")/../.."
D=${B:-$HOME/vwork/plain}/desktop
out=$(mktemp -d /tmp/voidix-bar-preview.XXXXXX)
set -- "$D"/vapps/vwin.o "$D"/vapps/vui.o "$D"/vapps/xdg-shell-protocol.o "$D"/vapps/xdg-decoration-protocol.o \
       "$D"/vapps/voidix-scroll-v1-protocol.o "$D"/vapps/voidix-drop-v1-protocol.o "$D"/vapps/pointer-gestures-unstable-v1-protocol.o
for obj in vk_gfx vk_icon vk_png vk_jpeg vk_text vk_key vk_z vk_str vk_dmg; do set -- "$@" "$D/vkit/$obj.o"; done
for obj in look text ttf draw spleen; do set -- "$@" "$D/vcomp/$obj.o"; done
cc -Wall -Wextra -O2 -Idesktop/vapps -Idesktop/vcomp -Idesktop/vkit tests/settings/bar-preview.c "$@" -lm -lwayland-client -o "$out/preview"
printf 'palette 4\nopenmax 0\n' > "$out/look"
VWIN_LOOK_DIR="$out" exec "$out/preview"
