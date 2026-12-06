#!/bin/sh
# power-sample.sh [SECONDS]: what the laptop draws from its battery, and what keeps it awake, over SECONDS (default 60).
# Changes nothing; read-only. Run it on battery (it says so when the charger is in). Compare two runs made the same way
# (same screen brightness, same apps open, Claude Code idle or not in both).
#   watts      the battery's current x voltage, read every second, averaged
#   PC10       share of the time the whole processor package was in its deepest idle state (ACPI LPIT counter);
#              the screen, the USB controller, Thunderbolt and busy programs all keep it out
#   GPU sleep  share of the time the GPU's render and media parts were asleep (RC6)
#   awake      PCI devices allowed to sleep that never did in the window, and USB devices kept awake
#   processes  the ones that used the processor (100 = one core for one second)
T=${1:-60}
B=/sys/class/power_supply/BAT1
LP=/sys/devices/system/cpu/cpuidle/low_power_idle_cpu_residency_us
G=/sys/class/drm/card0/device/tile0
W=$(mktemp -d) || exit 1
trap 'rm -rf "$W"' EXIT

[ "$(cat $B/status 2>/dev/null)" = Discharging ] || echo "note: not on battery ($(cat $B/status 2>/dev/null)); watts are not the laptop's draw"

procs() { for p in /proc/[0-9]*; do awk -v p="${p#/proc/}" '{c=$0; sub(/^[^(]*\(/, "", c); sub(/\).*/, "", c); gsub(/ /, "_", c); n=split($0, f, ") "); split(f[n], g, " "); print p, g[12]+g[13], c}' "$p/stat" 2>/dev/null; done | sort -k1,1; }
devs() { for d in /sys/bus/pci/devices/*; do [ "$(cat $d/power/control)" = auto ] && echo "${d##*/} $(cat $d/power/runtime_suspended_time)"; done | sort; }
irqs() { awk 'NR>1{for(i=2;i<=NF && $i ~ /^[0-9]+$/;i++) s+=$i} END{print s+0}' /proc/interrupts; }

procs > "$W/p0"; devs > "$W/d0"; i0=$(irqs)
l0=$(cat $LP 2>/dev/null || echo 0); r0=$(cat $G/gt0/gtidle/idle_residency_ms 2>/dev/null || echo 0); m0=$(cat $G/gt1/gtidle/idle_residency_ms 2>/dev/null || echo 0)
t0=$(date +%s%N); sum=0; n=0
while [ $(( ($(date +%s%N) - t0) / 1000000000 )) -lt "$T" ]; do
	if [ -r $B/power_now ]; then uw=$(cat $B/power_now)
	else uw=$(( $(cat $B/current_now) / 1000 * ($(cat $B/voltage_now) / 1000) ))
	fi
	sum=$((sum + uw)); n=$((n + 1))
	sleep 1
done
ms=$(( ($(date +%s%N) - t0) / 1000000 ))
procs > "$W/p1"; devs > "$W/d1"; i1=$(irqs)
l1=$(cat $LP 2>/dev/null || echo 0); r1=$(cat $G/gt0/gtidle/idle_residency_ms 2>/dev/null || echo 0); m1=$(cat $G/gt1/gtidle/idle_residency_ms 2>/dev/null || echo 0)

awk -v s=$sum -v n=$n -v ms=$ms 'BEGIN{printf "watts %.2f (%d readings over %.0f s), ", s/n/1e6, n, ms/1000}'
awk -v a=$((l1 - l0)) -v ms=$ms 'BEGIN{printf "PC10 %.0f%%, ", a/ms/10}'
awk -v a=$((r1 - r0)) -v b=$((m1 - m0)) -v ms=$ms 'BEGIN{printf "GPU sleep render %.0f%% media %.0f%%, ", a/ms*100, b/ms*100}'
awk -v a=$((i1 - i0)) -v ms=$ms 'BEGIN{printf "interrupts %.0f/s\n", a/ms*1000}'
printf "awake all the time:"
join "$W/d0" "$W/d1" | awk '$2 == $3 {printf " %s", $1}'
for d in /sys/bus/usb/devices/[0-9]*; do
	[ -f $d/idVendor ] && [ "$(cat $d/power/runtime_status)" = active ] && printf " usb:%s(%s:%s,%s)" "${d##*/}" "$(cat $d/idVendor)" "$(cat $d/idProduct)" "$(cat $d/power/control)"
done
echo
echo "processes:"
join "$W/p0" "$W/p1" | awk '{d=$4-$2; if (d > 0) {c=$3; print d, $1, c}}' | sort -rn | head -8 | awk '{printf "  %4d  %s (%s)\n", $1, $3, $2}'
