#!/bin/busybox sh
# Wayland bench (milestone 7, step 4): runs as /init in QEMU on the QEMU test
# kernel. Starts vcomp (test mode, no status box) with its Wayland socket,
# then does what the host (bench.py) tells it on the second serial line:
# one shell command per line, for example starting the test client wltest.
# Everything the programs print goes to the first serial line, which the
# host reads.
/bin/busybox --install -s /bin
export PATH=/bin:/usr/bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev
mkdir -p /tmp /run/wl
export XDG_RUNTIME_DIR=/run/wl
SCALE=$(cat /scale)
ANIMMS=$(cat /animms)
echo "==== devices"; ls /dev/dri /dev/input /dev/ttyS* 2>&1
vcomp --test --no-box --trace --scale "$SCALE" --anim-ms "$ANIMMS" --ping-ms 1000 2500 --seconds 2300 --socket-dir /run/wl 2>&1 &
VPID=$!
i=0
while [ ! -S /run/wl/wayland-0 ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done
echo "READY:socket"
exec 3</dev/ttyS1
while IFS= read -r line <&3; do
	[ "$line" = "quit" ] && break
	eval "$line"
done
kill $VPID 2>/dev/null
wait $VPID 2>/dev/null
echo "READY:done"
sync
poweroff -f
