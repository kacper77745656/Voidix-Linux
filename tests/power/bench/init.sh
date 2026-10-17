#!/bin/busybox sh
# vpower bench: runs as /init in QEMU on the sound test kernel (emulated
# HD-audio card, PS/2 keyboard, ACPI power button). The host side
# (run.sh) presses keys and the power button through the QEMU monitor when
# this script prints READY lines. Results: "RESULT PASS|FAIL name" lines.
/bin/busybox --install -s /bin
export PATH=/bin:/usr/bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev
mkdir -p /tmp /run /var/lib/voidix/power /run/vpower
pass=0 fail=0
ok()  { pass=$((pass + 1)); echo "RESULT PASS $1"; }
bad() { fail=$((fail + 1)); echo "RESULT FAIL $1"; }
check() { if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }
raw() { amixer cget name='Master Playback Volume' | sed -n 's/^  : values=\([0-9]*\).*/\1/p'; }

# What the machine does when vpower asks init to power off (this script is init).
trap 'echo "RESULT PASS power button: vpower asked init to power off (SIGUSR2)"; POWEROFF=1' USR2

# Start state: microphone switched on, volume high; vsound-style cleanup is not run,
# so vpower's own start-up has to switch the microphone off.
amixer -q set Capture cap 2>/dev/null
amixer -q set Master 100% unmute 2>/dev/null
check "before: microphone recording switch on" "amixer get Capture | grep -q '\[on\]'"
amixer -q set Master 40% unmute
V40=$(raw)

vpower 2>/tmp/vpower.log &
VP=$!
for i in $(seq 40); do grep -q 'volume .*brightness' /tmp/vpower.log && break; sleep 0.25; done
check "vpower found the keyboard" "grep -q 'input: .*[Kk]eyboard' /tmp/vpower.log"
check "vpower found the power button" "grep -q 'input: .*Power Button' /tmp/vpower.log"
check "vpower found the sound card (master volume and mute)" "grep -q 'sound card 0: master volume and mute' /tmp/vpower.log"
check "vpower: microphone off after start" "amixer get Capture | grep -q '\[off\]'"
check "vpower: keeps the volume it found (40%)" "[ \$(raw) = '$V40' ]"
check "vpower has no capabilities left" "grep -q '^CapEff:.0000000000000000' /proc/$VP/status && grep -q '^CapBnd:.0000000000000000' /proc/$VP/status"
check "vpower has no-new-privileges set" "grep -q '^NoNewPrivs:.1' /proc/$VP/status"
amixer -q set Master 50%; V50=$(raw)
amixer -q set Master 45%; V45=$(raw)
amixer -q set Master 40%

# Keys through the monitor: volume up twice, then mute.
echo "READY:keys"
sleep 8
check "volume up twice: 50% (same raw value as amixer 50%)" "[ \$(raw) = '$V50' ]"
check "mute: Master switched off" "amixer get Master | grep -q '\[off\]'"
sleep 3
check "volume saved for the next start" "grep -q '^volume 50' /var/lib/voidix/power/state"
echo "READY:keys2"
sleep 5
check "mute again: Master back on" "amixer get Master | grep -q '\[on\]'"
check "volume down once: 45%" "[ \$(raw) = '$V45' ]"

# The power button (ACPI event from QEMU).
echo "READY:power"
for i in $(seq 40); do [ -n "${POWEROFF:-}" ] && break; sleep 0.25; done
check "power button: vpower logged it" "grep -q 'power button: powering off' /tmp/vpower.log"

echo "RESULT SUMMARY pass=$pass fail=$fail"
echo "==== vpower log"; sed 's/^/vpower: /' /tmp/vpower.log
[ $fail -gt 0 ] && { dmesg | tail -30; cat /proc/bus/input/devices; }
sync
poweroff -f
