#!/bin/busybox sh
# Display bench: runs as /init in QEMU on the QEMU test kernel (emulated
# standard VGA card with its real display driver, USB keyboard and mouse).
# The host side (bench.py) takes the screenshot and sends the keys and mouse
# movements when this script prints READY lines. This script only starts the
# test program and prints what it sees; bench.py decides pass or fail.
/bin/busybox --install -s /bin
export PATH=/bin:/usr/bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev
mkdir -p /tmp
SIZE=$(cat /size)   # written by run.sh (the kernel's command line is fixed)

echo "==== devices"; ls /dev/dri /dev/input 2>&1
drm-test pattern $SIZE > /tmp/pattern.log 2>&1 &
for i in $(seq 100); do grep -q '^PATTERN\|drm-test:' /tmp/pattern.log && break; sleep 0.2; done
cat /tmp/pattern.log
echo "READY:shot"
sleep 4

drm-test events 40 > /tmp/events.log &
EV=$!
for i in $(seq 50); do grep -q '^EVENTS' /tmp/events.log && break; sleep 0.2; done
cat /tmp/events.log
echo "READY:events"
wait $EV
cat /tmp/events.log
echo "READY:done"
sync
poweroff -f
