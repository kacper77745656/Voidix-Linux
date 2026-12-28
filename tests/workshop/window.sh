#!/bin/bash
# Workshop's window on the hidden screen (tests/vcomp-headless/hh), with the stand-in for Claude Code. After bd.sh plain vapps/vworkshop
# and bhh.sh plain. Pictures are for looking at: OUT/NAME.png.
# KEEP=DIR: what was said, for clicks.sh.
# CLAUDE: another stand-in, or a file that is not there. AFTER: a command that runs beside it. AS: run as this user (vapp's sandbox).
# APP: another build of vworkshop (RT: the folder with its libasan).
#   usage: B=BUILD OUT=DIR bash tests/workshop/window.sh SIZE "HH LINES" STEP...     SIZE: 2880x1800 (the steps are drive.c's, done before the window opens)
S=$(cd "$(dirname "$0")" && pwd); V=$S/../../desktop/vapps
B=${B:-$HOME/vwork/workshop/build/plain}; OUT=${OUT:?}; SIZE=$1; LINES_=$2; shift 2
T=${DIR:-$(mktemp -d /tmp/workshop-window.XXXXXX)}; trap 'kill $HP 2>/dev/null; wait 2>/dev/null; rm -rf "$T"' EXIT
mkdir -p $T/sock $T/repo $OUT
[ $B/drive -nt $V/workshop_team.c ] && [ $B/drive -nt $S/drive.c ] || { cc -std=gnu11 -O1 -I$V -I$V/../vkit -o $T/drive $S/drive.c $V/workshop_team.c $V/workshop_json.c $V/workshop_mcp.c && mv $T/drive $B/drive; } || exit 1
export HOME=$T WORKSHOP_HOME=$T/ws WORKSHOP_WORK=$T/work WORKSHOP_SHARE=$V/workshop WORKSHOP_CLAUDE=${CLAUDE:-$S/claude.py} GIT_CONFIG_GLOBAL=/dev/null GIT_AUTHOR_NAME=t GIT_AUTHOR_EMAIL=t@t.invalid GIT_COMMITTER_NAME=t GIT_COMMITTER_EMAIL=t@t.invalid
git -C $T/repo init -q -b main; echo a > $T/repo/a; git -C $T/repo add a; git -C $T/repo commit -qm a
python3 -I $S/story.py $T/repo > $T/answers.json
[ $# = 0 ] || $B/drive "$@" > $T/drive.log 2>&1 || { head -c 3000 $T/drive.log; exit 1; }
echo "$LINES_" | sed "s#OUT#$OUT#" > $T/script
HH_GPU_TEX=1 HH_NO_GRAB=1 HH_SCALE=${SCALE:-2} $B/hh $T/sock /usr/share/fonts/inter $T/script ${SIZE%x*} ${SIZE#*x} > $T/hh.log 2>&1 & HP=$!
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
export T; [ -z "$AFTER" ] || { sleep 0.8; bash -c "$AFTER"; } &
[ -z "$AS" ] || { chmod 755 $T; chmod 777 $T/sock $T/sock/wayland-0; cp ${APP:-$B/desktop/vapps/vworkshop} $T/app; APP=$T/app; echo "import os, sys; os.setgroups([]); os.setgid($AS); os.setuid($AS); os.execv(sys.argv[1], sys.argv[1:])" > $T/as.py; as="python3 -I $T/as.py"; }
XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 VWIN_CHECK=${CHECK:-1} LD_LIBRARY_PATH=$RT timeout 60 $as ${APP:-$B/desktop/vapps/vworkshop} > $T/app.log 2>&1
r=$?; wait $HP
[ -z "$KEEP" ] || { mkdir -p $KEEP; cp $T/fake-sessions/log $KEEP/ 2>/dev/null; cat $T/ws/jobs/*/chat.jsonl > $KEEP/chat 2>/dev/null; cat $T/ws/jobs/*/job.json > $KEEP/job; ls $T/ws/jobs > $KEEP/jobs; echo $r > $KEEP/ended; cp $T/app.log $KEEP/app; }
 grep -v "^vwin check: ok" $T/app.log | head -${LOG:-12}; [ $r = 0 ] || echo "vworkshop ended with $r"
if pgrep -f "$T/ws" > /dev/null; then echo "somebody is still running"; fi
