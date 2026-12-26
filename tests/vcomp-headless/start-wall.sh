#!/bin/sh
# Builds and runs start-wall.c with the objects tools/voidix/bd.sh made. Usage: [WORK=DIR] sh tests/vcomp-headless/start-wall.sh [plain]
R=$(cd "$(dirname "$0")/../.." && pwd); MODE=${1:-plain}; W=${WORK:-$HOME/vwork}/$MODE
sh "$R/tools/voidix/bd.sh" $MODE vcomp/vcomp >/dev/null 2>&1 || { echo "bd.sh $MODE vcomp/vcomp failed"; exit 1; }
cd "$W/desktop" || exit 1
cc -O2 -g -w -I/usr/include/libdrm -Ivcomp -I../core/lib -c -o "$W/start-wall.o" "$W/tests/vcomp-headless/start-wall.c" || exit 1
cc -Wl,--wrap=ioctl,--wrap=fopen -o "$W/start-wall" "$W/start-wall.o" $(ls vcomp/*.o | grep -v '/main\.o$') \
  -lwayland-server -linput -lEGL -lGLESv2 -lgbm -lxcb -lxcb-composite -lxcb-xfixes -lxcb-res -lpthread -lm || exit 1
exec "$W/start-wall"
