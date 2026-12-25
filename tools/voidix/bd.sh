#!/bin/sh
# Builds the desktop (vcomp, vshell, vapps, test windows) in a work copy. Port of tools/workspace/bd.sh for Voidix itself:
# libraries from /usr (or $DEPS), no rsync. Usage: sh tools/voidix/bd.sh [asan|trap|plain] [make-targets...]
# Work copy: $WORK (default ~/vwork); objects stay between runs, so a second run only builds what changed.
# `asan` needs gcc's libasan/libubsan; `check.sh` says whether they exist here. `trap` needs neither: a program stops (SIGILL)
# at the first undefined step, such as an index outside an array or a number that does not fit.
R=$(cd "$(dirname "$0")/../.." && pwd)
DEPS=${DEPS:-/usr}
MODE=${1:-plain}; shift 2>/dev/null
[ $# = 0 ] && set -- all test-progs
W=${WORK:-$HOME/vwork}/$MODE
mkdir -p "$W/core/lib" "$W/core/vterm" "$W/core/vaudio" "$W/desktop" "$W/tests"
cp_tree() { # SRC DST: copy the tree, keep modification times (so make rebuilds only what changed), skip build products
	tar -C "$1" --exclude='*.o' --exclude='*-protocol.[ch]' --exclude=vcomp/vcomp --exclude=vshell/vshell --exclude=vtestwin/vtestwin \
	    --exclude=vglwin/vglwin --exclude=vapps/vsettings --exclude=vapps/vfiles --exclude=vapps/vwriter \
	    --exclude=vapps/vsnip --exclude=vapps/vactivity --exclude=vapps/vterminal --exclude=vapps/vspreadsheet --exclude=vapps/vdatabase \
	    --exclude=vapps/vimage --exclude=vapps/vpdf --exclude=vapps/vmedia --exclude=vapps/vmusic --exclude=vapps/vstore -cf - . | tar -C "$2" -xf -
}
cp_tree "$R/desktop" "$W/desktop" || exit 1
tar -C "$R/core/lib" -cf - . | tar -C "$W/core/lib" -xf -
cp "$R/core/vterm/term.c" "$R/core/vterm/term.h" "$W/core/vterm/"
cp -p "$R/core/vaudio/proto.h" "$R/core/vaudio/limit.h" "$W/core/vaudio/"
tar -C "$R/tests" -cf - . | tar -C "$W/tests" -xf -
case $MODE in
asan) CF="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"; LF="-fsanitize=address,undefined" ;;
trap) CF="-O1 -g -fsanitize=undefined -fsanitize-trap=undefined -fno-omit-frame-pointer"; LF="" ;;
*) CF="-O2 -g"; LF="" ;;
esac
cd "$W/desktop" && make -j"${JOBS:-2}" DEPS="$DEPS" CFLAGS="$CF" LDFLAGS="$LF $EXTRA_LDFLAGS" "$@"
