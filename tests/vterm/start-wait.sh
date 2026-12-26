#!/bin/sh
# Builds and runs start-wait.c (root). Usage: sh tests/vterm/start-wait.sh   ARGON2=DIR: where argon2's include and lib are (default /usr)
set -e
R=$(cd "$(dirname "$0")/../.." && pwd); A=${ARGON2:-/usr}
T=$(mktemp -d "${TMPDIR:-/tmp}/start-wait.XXXXXX"); trap 'rm -rf "$T"' EXIT
cd "$R/core"
cc -O1 -g -w -std=gnu11 -DBUILD_TIME=0LL -I"$A/include" -Ilib -Iluks -Ivterm -o "$T/t" ../tests/vterm/start-wait.c vterm/term.c vterm/render.c vterm/lock.c \
	lib/screen.c lib/kbd.c lib/font_spleen16x32.c luks/json.c luks/crypto.c luks/luks2.c \
	-Wl,--wrap=screen_open,--wrap=screen_flush,--wrap=screen_close,--wrap=kbd_open,--wrap=execl -L"$A/lib" -lutil -lm -l:libargon2.a -l:libtfpsacrypto.a -pthread
"$T/t"
