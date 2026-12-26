#!/bin/sh
# Builds the headless test compositor hh (tests/vcomp-headless) from the objects tools/voidix/bd.sh made.
# Port of tools/workspace/bhh.sh. Usage: sh tools/voidix/bhh.sh [asan|plain]   Result: $WORK/MODE/hh (default ~/vwork/MODE/hh)
D=$(cd "$(dirname "$0")" && pwd)
DEPS=${DEPS:-/usr}
MODE=${1:-plain}
sh "$D/bd.sh" $MODE vcomp/vcomp >/dev/null 2>&1 || { echo "bd.sh $MODE vcomp/vcomp failed; run it alone to see why"; exit 1; }
W=${WORK:-$HOME/vwork}/$MODE
if [ "$MODE" = asan ]; then CF="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"; else CF="-O2 -g"; fi
cd "$W/desktop" || exit 1
INC="-I$DEPS/include -I$DEPS/include/libdrm -Ivcomp -I../core/lib"
cc $CF -Wall $INC -c -o "$W/hh.o" "$W/tests/vcomp-headless/hh.c" || exit 1
cc $CF -Wall $INC -c -o "$W/gpu_stub.o" "$W/tests/vcomp-headless/gpu_stub.c" || exit 1
P=vcomp
cc $CF -Wl,--wrap=text_layout -o "$W/hh" "$W/hh.o" "$W/gpu_stub.o" $P/srv.o $P/xdg.o $P/seat.o $P/wm.o $P/anim.o $P/panel.o $P/sub.o $P/dmabuf.o $P/viewport.o $P/dbg.o $P/apps.o $P/capture.o $P/scroll.o $P/gesture.o $P/hold.o $P/drop.o $P/xwayland.o $P/keymap_gb.o $P/keymap_us.o $P/text.o $P/ttf.o $P/draw.o $P/look.o $P/spleen.o \
  $P/linux-dmabuf-v1-protocol.o $P/viewporter-protocol.o $P/xdg-shell-protocol.o $P/xdg-decoration-protocol.o $P/voidix-shell-v1-protocol.o $P/voidix-capture-v1-protocol.o $P/voidix-scroll-v1-protocol.o $P/voidix-drop-v1-protocol.o $P/pointer-gestures-unstable-v1-protocol.o $P/relative-pointer-unstable-v1-protocol.o $P/pointer-constraints-unstable-v1-protocol.o $P/xwayland-shell-v1-protocol.o \
  -L"$DEPS/lib" $EXTRA_LDFLAGS -lwayland-server -lxcb -lxcb-composite -lxcb-xfixes -lxcb-res -lpthread -lm && echo "built $W/hh"
