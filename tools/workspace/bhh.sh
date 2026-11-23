#!/bin/sh
# Build the headless test compositor hh with the host's libraries. Usage: bhh.sh [asan|plain]
MODE=${1:-asan}
/home/claude/build/bd.sh $MODE vcomp/vcomp >/dev/null 2>&1
H=/home/claude/build/host; W=/home/claude/build/work-$MODE
if [ "$MODE" = asan ]; then CF="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"; else CF="-O2 -g"; fi
cd $W/desktop || exit 1
INC="-I$H/include -I/usr/include/freetype2 -I/usr/include/harfbuzz -I/usr/include/libdrm -Ivcomp -I../core/lib"
cc $CF -Wall $INC -c -o $W/hh.o $W/tests/vcomp-headless/hh.c || exit 1
cc $CF -Wall $INC -c -o $W/gpu_stub.o $W/tests/vcomp-headless/gpu_stub.c || exit 1
cc $CF -o $W/hh $W/hh.o $W/gpu_stub.o vcomp/srv.o vcomp/xdg.o vcomp/seat.o vcomp/wm.o vcomp/anim.o vcomp/panel.o vcomp/sub.o vcomp/dmabuf.o vcomp/viewport.o vcomp/dbg.o vcomp/apps.o vcomp/capture.o vcomp/scroll.o vcomp/xwayland.o vcomp/keymap_gb.o vcomp/text.o vcomp/draw.o vcomp/spleen.o \
  vcomp/linux-dmabuf-v1-protocol.o vcomp/viewporter-protocol.o vcomp/xdg-shell-protocol.o vcomp/xdg-decoration-protocol.o vcomp/voidix-shell-v1-protocol.o vcomp/voidix-capture-v1-protocol.o vcomp/voidix-scroll-v1-protocol.o vcomp/xwayland-shell-v1-protocol.o \
  -L$H/lib/x86_64-linux-gnu -Wl,-rpath,$H/lib/x86_64-linux-gnu -lwayland-server -lharfbuzz -lfreetype -lxcb -lxcb-composite -lxcb-xfixes -lxcb-res -lpthread -lm && echo built $W/hh
