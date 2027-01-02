#!/bin/bash
# Every V-Music test, seven at a time, in about a minute: one line each, and the end of what a failed one said.
#   usage: bash tests/vcomp-headless/vmusic-all.sh [NAME...]       (names as they are printed; results in $LOGS, default a new folder in /tmp)
# B: a plain build (default ~/vwork/plain). TRAP: a trap build, for a second round that stops at the first mistake (default ~/vwork/trap;
# build it first: sh tools/voidix/bd.sh trap vapps/vmusic). APP: another V-Music for all of them, such as the packaged one.
cd "$(dirname "$0")/../.." || exit 1
export B=${B:-$HOME/vwork/plain} LOGS=${LOGS:-$(mktemp -d /tmp/vmusic-all.XXXXXX)}
strict=${APP:-${TRAP:-$HOME/vwork/trap}/desktop/vapps/vmusic}
V=tests/vcomp-headless
list() {
	echo "random APP=$strict python3 $V/vmusic-random.py"      # (the longest)
	for h in 1 2; do for t in "" -library -albums -listening -vinyl; do echo "vmusic$t-${h}x HH_SCALE=$h python3 $V/vmusic$t.py"; done; done
	for t in "" -library -albums -listening; do echo "vmusic$t-strict APP=$strict python3 $V/vmusic$t.py"; done
	echo "mixer sh $V/vmusic-mixer.sh"
	echo "level sh $V/vmusic-level.sh"
	echo "page sh $V/page.sh music"
	echo "eq sh tests/audio/eq.sh"
	echo "sound sh tests/audio/eq.sh music"
}
one() {
	local n=$1 s c; shift; s=$(date +%s)
	timeout 110 env "$@" > "$LOGS/$n.txt" 2>&1; c=$?
	echo "$n: $([ $c = 0 ] && echo passed || echo "FAILED ($c)") after $(($(date +%s) - s)) s"
	[ $c = 0 ] || { tail -n 4 "$LOGS/$n.txt"; return 1; }
}
export -f one
list | while read -r n rest; do [ $# = 0 ] || [[ " $* " = *" $n "* ]] || continue; echo "$n $rest"; done |
	xargs -P 7 -d '\n' -I{} bash -c 'one {}' && echo "all passed" || { echo "see $LOGS"; exit 1; }
