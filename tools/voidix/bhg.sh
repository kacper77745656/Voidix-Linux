#!/bin/sh
# Builds hg: the headless test compositor with vcomp's real GPU code, drawing off the screen (tests/vcomp-headless/gpu_real.c).
# Needs a GPU. Usage: sh tools/voidix/bhg.sh [plain|asan]   Result: $WORK/MODE/hg
D=$(cd "$(dirname "$0")" && pwd)
DEPS=${DEPS:-/usr}
MODE=${1:-plain}
sh "$D/bhh.sh" $MODE || exit 1
W=${WORK:-$HOME/vwork}/$MODE
if [ "$MODE" = asan ]; then CF="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"; else CF="-O2 -g"; fi
cd "$W/desktop" || exit 1
cc $CF -Wall -I$DEPS/include -I$DEPS/include/libdrm -Ivcomp -I../core/lib -c -o "$W/gpu_real.o" "$W/tests/vcomp-headless/gpu_real.c" || exit 1
O=$(ls vcomp/*.o | grep -vE '/(main|kms|input|link)\.o$')
cc $CF -Wl,--wrap=ioctl,--wrap=fopen -o "$W/hg" "$W/hh.o" "$W/gpu_real.o" $O -L"$DEPS/lib" $EXTRA_LDFLAGS \
  -lwayland-server -lEGL -lGLESv2 -lgbm -lxcb -lxcb-composite -lxcb-xfixes -lxcb-res -lpthread -lm && echo "built $W/hg"
