#!/bin/sh
# The scale chosen for a table of screens (scale.c), and the card and screen that are taken (scale-screens.c: the real kms.c on
# made-up cards). Needs only the compiler.   usage: sh tests/vcomp-headless/scale.sh
R=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d /var/tmp/scale.XXXXXX); trap 'rm -rf "$T"' EXIT
c() { ${CC:-cc} -Wall -Wextra -Wno-missing-field-initializers -O1 -I"$R/desktop/vcomp" -I"$R/core/lib" -o "$T/$1" "$R/tests/vcomp-headless/$1.c" -lm; }
c scale && "$T/scale" && c scale-screens && "$T/scale-screens" 2> "$T/log" || { cat "$T/log" 2>/dev/null; exit 1; }
