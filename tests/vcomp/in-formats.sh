#!/bin/sh
# kms_in_formats on made-up IN_FORMATS blobs (see in-formats.c). Builds kms.c with the test (and draw.c, text.c, which it
# uses for the pointer pictures) under AddressSanitizer. Usage: sh tests/vcomp/in-formats.sh
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /tmp/claude-0/inf.XXXXXX)
H=/home/claude/build/host
cc -O1 -g -fsanitize=address,undefined -Wall -Wextra -I$R/desktop/vcomp -I$H/include -I/usr/include/freetype2 -I/usr/include/harfbuzz -I/usr/include/libdrm -I$R/core/lib \
	-o $T/t $R/tests/vcomp/in-formats.c $R/desktop/vcomp/kms.c $R/desktop/vcomp/draw.c $R/desktop/vcomp/text.c $R/core/lib/font_spleen16x32.c \
	-L$H/lib/x86_64-linux-gnu -Wl,-rpath,$H/lib/x86_64-linux-gnu -lharfbuzz -lfreetype -lm 2> $T/cc.log || { cat $T/cc.log; exit 1; }
$T/t
