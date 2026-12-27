#!/bin/sh
# Activity's "fastest core" is the clock a core really runs at: with one core kept busy it is what the processor counted for that core,
# not the lowest clock there is (which it always showed with Linux 6.14 and later, until 2026-12-27).
# usage: sh tests/activity/clock.sh PATH-TO-vactivity [CPU]
V=$1 C=${2:-0} D=/sys/devices/system/cpu/cpu${2:-0}/cpufreq
[ -r $D/cpuinfo_avg_freq ] || { echo "SKIP  this processor or kernel does not count its clock"; exit 77; }
taskset -c "$C" sh -c 'while :; do :; done' & L=$!
trap 'kill $L' EXIT
sleep 0.5
says=$("$V" --print | sed -n 's/.*fastest core \([0-9.]*\) GHz.*/\1/p')
most=0; for i in 1 2 3 4 5; do f=$(cat $D/cpuinfo_avg_freq); [ "$f" -gt $most ] && most=$f; sleep 0.1; done
awk -v s="${says:-0}" -v f=$most -v min="$(cat $D/cpuinfo_min_freq)" 'BEGIN { f /= 1e6; min /= 1e6
	ok = s > 1.2 * min && s > 0.8 * f
	printf "%s  Activity says %.1f GHz, core %s runs at %.2f GHz, the lowest clock is %.1f GHz\n", ok ? "PASS" : "FAIL", s, '"$C"', f, min; exit !ok }'
