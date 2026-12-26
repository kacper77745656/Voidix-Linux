# Building a PC's kernel without making it too hot. Sourced by vinstall (the stick) and update-kernel.sh (updates).
# The caller has SYS, KIT, W (work folder), PROFILE, and the functions tell LINE and progress PERCENT.
HWMON=${HWMON:-$SYS/class/hwmon}
CPUS=${CPUS:-$SYS/devices/system/cpu}
HOT=${HOT:-88} COOL=${COOL:-75}                   # degrees: the build pauses at HOT and goes on at COOL
heat= heat_told= BOOST= PAUSED= BUILDER=

# The hottest sensor of the drivers named in $1, in degrees, into `heat`; empty if there is none. Starts no other program.
read_heat() {
	heat=
	for h in "$HWMON"/hwmon*; do
		n=; read -r n 2>/dev/null < "$h/name"
		case " $1 " in *" $n "*) ;; *) continue ;; esac
		one=
		for i in "$h"/temp*_input; do
			v=; read -r v 2>/dev/null < "$i" || continue
			l=; read -r l 2>/dev/null < "${i%_input}_label"
			case $v in ''|*[!0-9]*) continue ;; esac
			[ "$l" = Tdie ] && { one=$v; break; }     # some Ryzens add 10 to 27 degrees to Tctl; Tdie is the real one
			[ "$v" -gt "${one:-0}" ] && one=$v
		done
		[ -n "$one" ] && [ $((one / 1000)) -gt "${heat:-0}" ] && heat=$((one / 1000))
	done
}
read_cpu_heat() {
	read_heat "k10temp zenpower coretemp"
	[ -z "$heat" ] || return 0
	for z in "$SYS"/class/thermal/thermal_zone*; do      # Intel processors that coretemp does not know
		t=; read -r t 2>/dev/null < "$z/type"
		if [ "$t" = x86_pkg_temp ]; then v=; read -r v 2>/dev/null < "$z/temp"; case $v in ''|*[!0-9]*) ;; *) heat=$((v / 1000)) ;; esac; fi
	done
}

tell_heat() {                                     # to the app, when it changed
	[ "$heat$PAUSED" = "$heat_told" ] && return 0
	heat_told=$heat$PAUSED
	[ -z "$heat" ] || tell "heat $heat$PAUSED"
}

# No turbo while the kernel is built: it is what makes a processor hottest and hungriest.
calm() {
	for f in cpufreq/boost:0 intel_pstate/no_turbo:1; do
		p=$CPUS/${f%:*}
		[ -w "$p" ] || continue
		was=$(cat "$p")
		echo "${f#*:}" 2>/dev/null > "$p" && BOOST="$BOOST $p:$was" && echo "turbo off ($p, was $was)"
	done
	[ -n "$BOOST" ] || echo "turbo: this processor has no switch for it"
}
uncalm() { for f in $BOOST; do echo "${f##*:}" 2>/dev/null > "${f%:*}"; done; BOOST=; }

# How many files the compiler will make, to show how far it is: measured on 7.3.5 (AMD 4101, NVIDIA 3828). Only the display matters much.
expected_objects() {
	n=3000
	while read -r option add; do
		grep -q "^CONFIG_$option=y" "$PROFILE/kernel.config" && n=$((n + add))
	done <<-EOF
		DRM_AMDGPU 1080
		DRM_NOUVEAU 760
		DRM_I915 440
		DRM_XE 370
		DRM_RADEON 110
	EOF
	echo $n
}

# Stops the compilers for as long as the processor is too hot. After three minutes they go on below HOT, for a PC that never
# gets as cool as COOL.
keep_cool() {
	read_cpu_heat
	if [ -z "$heat" ]; then :
	elif [ -z "$PAUSED" ] && [ "$heat" -ge "$HOT" ]; then
		kill -STOP -- "-$BUILDER" 2>/dev/null && PAUSED=" paused" && paused_at=$(date +%s) && echo "$heat degrees: paused ($(date +%T))"
	elif [ -n "$PAUSED" ] && { [ "$heat" -le "$COOL" ] || { [ "$heat" -lt "$HOT" ] && [ $(($(date +%s) - paused_at)) -ge 180 ]; }; }; then
		kill -CONT -- "-$BUILDER" 2>/dev/null; PAUSED=; echo "$heat degrees: going on ($(date +%T))"
	fi
	tell_heat
}

# Builds $W/out/BOOTX64.EFI from $PROFILE while the progress goes from $1 to $2 percent. $3 vunlock, $4 the encrypted partition,
# $5 the volume id of the boot partition. Fails if there is no kernel at the end.
build_cool() {
	from=$1 span=$(($2 - $1)) log=$W/out/kernel-build.log
	want=$(expected_objects)
	# Half of the processor's threads (four at least), so that it stays cool and does not draw all it can: PCs have gone off
	# at full load. And not more than fit in the memory (the AMD display driver needs 700 MB for one file). kernel/build.sh
	# asks nproc, which follows OMP_THREAD_LIMIT.
	all=$(nproc) fit=$(($(sed -n 's/^MemAvailable: *\([0-9]*\).*/\1/p' /proc/meminfo) / 700000))
	cpus=$(((all + 1) / 2))
	[ $cpus -lt 4 ] && cpus=4
	[ $cpus -gt "$all" ] && cpus=$all
	[ $fit -lt 1 ] && fit=1
	[ $cpus -gt $fit ] && cpus=$fit
	calm
	echo "about $want objects, $cpus at a time"
	WORK=$W OMP_THREAD_LIMIT=$cpus setsid sh "$KIT/repo/install/build-kernel.sh" "$PROFILE" "$3" "$4" "$W/out/BOOTX64.EFI" "$5" &
	BUILDER=$!
	while kill -0 $BUILDER 2>/dev/null; do
		n=0
		[ -f "$log" ] && n=$(grep -E -c '^  (CC|AS|LD|AR) ' "$log")
		# Up to 90% in proportion, then ever slower: the number wanted is an estimate.
		if [ $((n * 10)) -lt $((want * 9)) ]; then p=$((n * 100 / want))
		else over=$((n - want * 9 / 10)); p=$((90 + 10 * over / (over + want / 5))); fi
		progress $((from + p * span / 100))
		keep_cool
		sleep 1
	done
	uncalm
	wait $BUILDER; rc=$?
	BUILDER=
	[ $rc = 0 ] && [ -s "$W/out/BOOTX64.EFI" ]
}

# Every firmware file that was kept for this PC has to be inside the kernel: the drivers start before the disk is open.
firmware_inside() {
	(cd "$W/firmware/$(basename "$PROFILE")" && find . -type f ! -path './*-ucode/*') | while read -r f; do
		grep -q -F "file /usr/lib/firmware/${f#./} " "$W/out/initramfs/initramfs.list" || { echo "not in the kernel: $f"; exit 1; }
	done
}
