#!/bin/busybox sh
# Sound bench: runs as /init in QEMU on the test kernel with QEMU's
# emulated HD-audio card (speakers out, microphone in, no real audio).
# Checks vsound (microphone switched off, volume 40%) and the ALSA
# packages (amixer, speaker-test, arecord) from Voidix's own builds.
/bin/busybox --install -s /bin
export PATH=/bin:/usr/bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev
mkdir -p /tmp /run
pass=0 fail=0
ok()  { pass=$((pass + 1)); echo "RESULT PASS $1"; }
bad() { fail=$((fail + 1)); echo "RESULT FAIL $1"; }
check() { if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }

check "sound card present" "grep -q 'HDA' /proc/asound/cards && aplay -l | grep -q '^card 0'"
check "MAX98390 amplifier driver is in the kernel" "[ -d /sys/bus/i2c/drivers/max98390-hda ]"
check "serial-multi-instantiate is in the kernel" "[ -d '/sys/bus/platform/drivers/Serial bus multi instantiate pseudo device driver' ]"

# Switch the microphone on and the volume to full first, so vsound has
# something to undo.
amixer -q set Capture cap 2>/tmp/amixer.log
amixer -q set Master 100% unmute 2>>/tmp/amixer.log
check "before: microphone recording switch on" "amixer get Capture | grep -q '\[on\]'"

vsound --wait 10 2>/tmp/vsound.log
check "vsound finishes without errors" "[ $? -eq 0 ]"
check "vsound reports the card" "grep -q 'recording switch' /tmp/vsound.log"
check "after: every recording switch is off" "! amixer contents | grep -A3 \"Capture Switch'\" | grep -q 'values=on'"
# vsound counts percent the way amixer does: compare with amixer's own 40%.
raw() { amixer cget name='Master Playback Volume' | sed -n 's/^  : values=\([0-9]*\).*/\1/p'; }
V1=$(raw); amixer -q set Master 40%; V2=$(raw)
echo "Master after vsound: $V1, after amixer 40%: $V2" >>/tmp/vsound.log
check "after: Master volume 40% (same raw value as amixer set Master 40%)" "[ -n '$V1' ] && [ '$V1' = '$V2' ]"
check "after: Master unmuted" "amixer get Master | grep -q '\[on\]'"
amixer -q set Master 100%
check "vsound runs again (volume back to 40%)" "vsound --wait 1 2>/dev/null && [ \$(raw) = '$V2' ]"
amixer -q set Master 25%; V25=$(raw); amixer -q set Master 100%
check "vsound --volume 25" "vsound --wait 1 --volume 25 2>/dev/null && [ \$(raw) = '$V25' ]"
check "vsound refuses a volume over 100" "! vsound --volume 101 2>/dev/null"
check "vsound without a sound card gives up and says so" "! vsound --wait 1 --dev /tmp 2>/tmp/nocard.log && grep -q 'no sound card' /tmp/nocard.log"

# The user turns the microphone on again himself.
amixer -q set Capture cap
check "the microphone can be switched back on by the user" "amixer get Capture | grep -q '\[on\]'"
check "recording works when switched on" "arecord -q -D hw:0,0 -f S16_LE -r 48000 -c 2 -d 1 /tmp/rec.wav && [ \$(stat -c %s /tmp/rec.wav) -gt 100000 ]"
check "playback through the default device (alsa-lib config)" "speaker-test -c 2 -l 1 -t sine -D default >/tmp/st.log 2>&1"
check "alsamixer starts (ncurses)" "TERM=vt100 timeout -s INT 2 alsamixer </dev/null >/dev/null 2>&1; [ \$? -ne 127 ]"

echo "RESULT SUMMARY pass=$pass fail=$fail"
echo "==== vsound log"; sed 's/^/vsound: /' /tmp/vsound.log
[ $fail -gt 0 ] && { cat /tmp/amixer.log /tmp/st.log; amixer contents; dmesg | tail -30; }
sync
poweroff -f
