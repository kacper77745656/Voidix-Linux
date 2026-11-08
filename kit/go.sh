#!/bin/sh
# Unpack the newest kit update from the stick and run its next.sh.
#   usage: sh /root/kit/go.sh
K=${KIT:-/root/kit}
mount | grep -q ' /boot ' || mount /dev/sda1 /boot || { echo "cannot mount /dev/sda1 on /boot"; exit 1; }
# Version order (sort -V), so build-kit-m10a comes after build-kit-m9z (plain sort would put m10 first).
t=$(ls /boot/tools/build-kit-*.tar 2>/dev/null | sort -V | tail -1)
[ -n "$t" ] || { echo "no build-kit-*.tar in /boot/tools"; exit 1; }
if [ "$(cat $K/.applied 2>/dev/null)" != "$t" ]; then
	tar -xf "$t" -C $K || { echo "cannot unpack $t"; exit 1; }
	echo "$t" > $K/.applied
	echo "unpacked $t"
else
	echo "$t is already unpacked"
fi
[ -f $K/next.sh ] || { echo "no next.sh in the kit"; exit 1; }
exec sh $K/next.sh
