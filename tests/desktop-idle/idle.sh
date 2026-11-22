#!/bin/sh
# (2026-11-22) How much the desktop does while nothing happens: the headless compositor hh (as on the laptop: 2880x1800 at
# scale 2, GPU-texture path), the shell and some of our apps, left alone. For each process, over 15 s: processor time (ticks,
# 100 = one core for a second) and wake-ups (voluntary context switches). Then the same with the pointer moving over a window
# for 3 s (60 moves a second, as a touchpad gives), to see the cost of one move.
# Usage: sh tests/desktop-idle/idle.sh [APP...]   (default apps: vterminal vfiles; after /home/claude/build/bd.sh plain and bhh.sh plain)
B=${B:-/home/claude/build/work-plain}
APPS=${*:-vterminal vfiles}
T=$(mktemp -d /tmp/claude-0/idle.XXXXXX); mkdir -p $T/sock $T/run $T/state $T/sys $T/apps $T/home; chmod 777 $T $T/sock
{ echo "1000 info"; i=0; while [ $i -lt 180 ]; do echo "$((26000 + i * 16)) move $((700 + i % 60 * 4)) $((450 + i % 30 * 3))"; i=$((i+1)); done; echo "33000 quit"; } > $T/script
HH_GPU_TEX=1 HH_SCALE=2 $B/hh $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
E="env -i PATH=/usr/bin:/bin HOME=$T/home XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0"
$E $B/desktop/vshell/vshell --test --fonts /usr/share/fonts/inter --apps $T/apps --state $T/state --run $T/run --sys $T/sys --power $T/nopower > $T/vshell.log 2>&1 &
PIDS="$HP:hh $!:vshell"
sleep 1
for a in $APPS; do $E VFILES_HOME=$T/home $B/desktop/vapps/$a > $T/$a.log 2>&1 & PIDS="$PIDS $!:$a"; sleep 0.5; done
snap() { for pn in $PIDS; do p=${pn%%:*}; n=${pn#*:}; [ -r /proc/$p/stat ] || continue
	t=$(awk '{print $14+$15}' /proc/$p/stat); w=$(awk '/^voluntary_ctxt_switches/{print $2}' /proc/$p/status); echo "$n $t $w"; done; }
sleep 8
snap > $T/a; sleep 15; snap > $T/b
sleep 1.5
snap > $T/c; sleep 3; snap > $T/d
echo "idle, 15 s:                 ticks  wake-ups"
join $T/a $T/b | awk '{printf "  %-12s %13d %9d\n", $1, $4-$2, $5-$3}'
echo "pointer moving, 3 s (180 moves):"
join $T/c $T/d | awk '{printf "  %-12s %13d %9d\n", $1, $4-$2, $5-$3}'
wait $HP 2>/dev/null
for pn in $PIDS; do kill ${pn%%:*} 2>/dev/null; done
echo "(files in $T)"
