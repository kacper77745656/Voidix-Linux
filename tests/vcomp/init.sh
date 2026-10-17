#!/bin/busybox sh
# vcomp bench: runs as /init in QEMU on the QEMU test kernel (standard VGA
# with its mode-setting driver, USB keyboard and mouse). Starts vcomp in
# its test mode; the host (bench.py) watches vcomp's messages on the serial
# line, moves the mouse, presses keys and compares screenshots.
/bin/busybox --install -s /bin
export PATH=/bin:/usr/bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev
mkdir -p /tmp /run
SCALE=$(cat /scale)
echo "==== devices"; ls /dev/dri /dev/input 2>&1
vcomp --test --trace --scale "$SCALE" --seconds 150 2>&1
echo "==== vcomp exited with $?"
echo "READY:done"
sync
poweroff -f
