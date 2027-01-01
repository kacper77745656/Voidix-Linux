#!/bin/bash
# How fast Workshop's window is with a big job (big.py, 1400 entries; or JOB=DIR: a copy of a job's folder), on the hidden screen and
# with the stand-in for Claude Code: writing, scrolling, moving the pointer, opening the other chats, and a manager that writes.
# Fails if half of the drawings take longer than LIMIT microseconds (2000) or one of them, or a time away, longer than WORST (40000).
# (A chat that is opened for the first time is laid out once.) A picture is two or three drawings. Before 2027-01-01 one took 214 ms.
# About 15 seconds. After bd.sh plain vapps/vworkshop and bhh.sh plain.
S=$(cd "$(dirname "$0")" && pwd); V=$S/../../desktop/vapps; export B=${B:-$HOME/vwork/workshop/build/plain} OUT=$(mktemp -d /tmp/workshop-speed.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
D=$B/desktop
cc -std=gnu11 -O2 -g -I$D/vapps -I$D/vkit -I$D/vcomp -I$V -c -o $OUT/speed.o $S/speed.c || exit 1
cc -o $OUT/vworkshop $OUT/speed.o $(cd $D; for o in $(make -n -W vapps/workshop.o vapps/vworkshop DEPS=/usr 2>/dev/null | grep -- '-o vapps/vworkshop ' | tr ' ' '\n' | grep '\.o$' | grep -v '^vapps/workshop\.o$'); do echo $PWD/$o; done) -L/usr/lib -lwayland-client $(cd $D; make -n -W vapps/workshop.o vapps/vworkshop DEPS=/usr 2>/dev/null | grep -- '-o vapps/vworkshop ' | tr ' ' '\n' | grep '^-l' | sort -u) || exit 1
mkdir -p $OUT/w/ws
if [ -n "$JOB" ]; then mkdir -p $OUT/w/ws/jobs; cp -r "$JOB" $OUT/w/ws/jobs/; else mkdir -p $OUT/w; HOME=$OUT/w python3 -I $S/big.py $OUT/w/ws $OUT/w/work; fi
{ echo "1500 type tell me everything about it, how is it going with all of them"
  for i in $(seq 40); do echo "$((3500 + i * 20)) wheel $((i < 25 ? -3 : 3))"; done
  for i in $(seq 40); do echo "$((4600 + i * 16)) move $((300 + i * 15)) $((200 + i * 10))"; done
  for i in 0 1 2 3; do echo "$((5500 + i * 400)) click 240 $((264 + i * 62))"; done
  echo "7100 click 240 170"; echo "7400 key 28"; echo "11500 quit"; } > $OUT/script
TIMES=$OUT/times CHECK=0 DIR=$OUT/w APP=$OUT/vworkshop LOG=5 bash $S/window.sh 2880x1800 "$(cat $OUT/script)"
[ -z "$KEEP_TIMES" ] || cp $OUT/times "$KEEP_TIMES"
python3 -I - $OUT/times ${LIMIT:-2000} ${WORST:-40000} <<'P'
import sys
rows = [l.split() for l in open(sys.argv[1])]; limit, worst = int(sys.argv[2]), int(sys.argv[3]); bad = 0
for l in rows:
    if l[0] == "open": print("the job was opened in %d ms" % (int(l[2]) / 1000))
for name, a, b in (("the first pictures", 0, 1400), ("writing", 1400, 3500), ("scrolling", 3500, 4500), ("the pointer", 4500, 5450), ("other chats", 5450, 7300), ("the manager writes", 7300, 99999)):
    for what in "draw", "team":
        t = sorted(int(x[2]) for x in rows if x[0] == what and a <= int(x[1]) < b)
        if not t: continue
        slow = (what == "draw" and name != "other chats" and t[len(t) // 2] > limit) or (a and t[-1] > worst)
        print("%-20s %s  %4d times, half under %7.2f ms, longest %7.2f ms, all %6d ms%s" % (name, what, len(t), t[len(t) // 2] / 1000, t[-1] / 1000, sum(t) / 1000, "  SLOW" if slow else ""))
        bad |= slow
sys.exit(bad)
P
