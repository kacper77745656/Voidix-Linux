#!/bin/sh
# Build the desktop from a copy of the tree with the host's libraries (tests only). Usage: bd.sh [asan|plain] [targets...]
H=/home/claude/build/host
R=/home/claude/voidix-linux
MODE=${1:-asan}; shift 2>/dev/null
[ $# = 0 ] && set -- all test-progs          # the test windows are no longer part of "all"
W=/home/claude/build/work-$MODE
mkdir -p $W/core/lib $W/desktop $W/tests
rsync -a --delete --exclude="*.o" --exclude="*-protocol.[ch]" --exclude=vcomp/vcomp --exclude=vshell/vshell --exclude=vtestwin --exclude=vglwin --exclude=vapps/vsettings --exclude=vapps/vfiles --exclude=vapps/vwriter --exclude=vapps/vsnip $R/desktop/ $W/desktop/
rsync -a $R/core/lib/ $W/core/lib/
mkdir -p $W/core/vterm; cp $R/core/vterm/term.c $R/core/vterm/term.h $W/core/vterm/
rsync -a $R/tests/ $W/tests/
if [ "$MODE" = asan ]; then CF="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"; LF="-fsanitize=address,undefined"; else CF="-O2 -g"; LF=""; fi
cd $W/desktop && CPPFLAGS="-I/usr/include/freetype2 -I/usr/include/harfbuzz -I/usr/include/libdrm" make -j2 DEPS=$H SCANNER=$H/bin/wayland-scanner CFLAGS="$CF" \
  LDFLAGS="$LF -L$H/lib/x86_64-linux-gnu -Wl,-rpath,$H/lib/x86_64-linux-gnu" "$@"
