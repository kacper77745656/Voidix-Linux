#!/bin/bash
# Broken input for Workshop's readers, with the memory checker, 4 at a time.   usage: bash tests/workshop/fuzz.sh [SECONDS]
# CF: other flags than the memory checker's. RT: a folder with libasan, if the system has none.
S=$(cd "$(dirname "$0")" && pwd); D=$S/../../desktop
T=$(mktemp -d /tmp/workshop-fuzz.XXXXXX); trap 'rm -rf "$T"' EXIT
cc -std=gnu11 -g ${CF:--O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined} ${RT:+-B$RT -L$RT} -I$D/vapps -I$D/vkit -I$D/vcomp -I$S/../../core/lib -o $T/fuzz $S/fuzz.c \
	$D/vapps/workshop_json.c $D/vapps/workshop_text.c $D/vkit/vk_{dmg,gfx,key,page,str,text}.c $D/vcomp/{text,ttf,draw}.c $S/../../core/lib/font_spleen16x32.c -x c - -x none -lm <<'C' || exit 1
#include <time.h>
long long vwin_now_ms(void) { return time(0) * 1000LL; }
C
for i in 1 2 3 4; do LD_LIBRARY_PATH=$RT $T/fuzz ${1:-20} $((RANDOM * 65536 + RANDOM + 1)) > $T/$i.txt 2>&1 || echo FAIL >> $T/$i.txt & done; wait
cat $T/*.txt | head -60; ! grep -q FAIL $T/*.txt
