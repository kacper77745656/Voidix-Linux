#!/bin/sh
# Builds hh inside a Voidix root (see README): sh build.sh   (run in the root, source tree in /work)
set -e
cd /work/desktop
make -s DEPS=/usr CC=cc CFLAGS="-O1 -g" vcomp/linux-dmabuf-v1-server-protocol.h vcomp/viewporter-server-protocol.h vcomp/xdg-shell-server-protocol.h vcomp/xdg-decoration-server-protocol.h vcomp/voidix-shell-v1-server-protocol.h vcomp/voidix-capture-v1-server-protocol.h vcomp/voidix-capture-v1-protocol.o \
  vcomp/linux-dmabuf-v1-protocol.o vcomp/viewporter-protocol.o vcomp/xdg-shell-protocol.o vcomp/xdg-decoration-protocol.o vcomp/voidix-shell-v1-protocol.o \
  vcomp/viewport.o vcomp/dbg.o vcomp/apps.o vcomp/srv.o vcomp/xdg.o vcomp/seat.o vcomp/wm.o vcomp/anim.o vcomp/panel.o vcomp/sub.o vcomp/dmabuf.o vcomp/viewport.o vcomp/dbg.o vcomp/apps.o vcomp/capture.o vcomp/keymap_gb.o vcomp/text.o vcomp/draw.o vcomp/spleen.o
cc -O1 -g -Wall -I/usr/include -I/usr/include/freetype2 -I/usr/include/harfbuzz -Ivcomp -I../core/lib -c -o /work/hh.o /work/tests/vcomp-headless/hh.c
cc -O1 -g -Wall -I/usr/include -Ivcomp -c -o /work/gpu_stub.o /work/tests/vcomp-headless/gpu_stub.c
cc -o /work/hh /work/hh.o /work/gpu_stub.o vcomp/srv.o vcomp/xdg.o vcomp/seat.o vcomp/wm.o vcomp/anim.o vcomp/panel.o vcomp/sub.o vcomp/dmabuf.o vcomp/viewport.o vcomp/dbg.o vcomp/apps.o vcomp/capture.o vcomp/keymap_gb.o vcomp/text.o vcomp/draw.o vcomp/spleen.o \
  vcomp/linux-dmabuf-v1-protocol.o vcomp/viewporter-protocol.o vcomp/xdg-shell-protocol.o vcomp/xdg-decoration-protocol.o vcomp/voidix-shell-v1-protocol.o vcomp/voidix-capture-v1-protocol.o -L/usr/lib -lwayland-server -lharfbuzz -lfreetype -lm
echo built /work/hh
