#!/bin/bash
# V-Media as Apps installs it, in /var/apps/vmedia, finds the sound bank and Print FX of the system package vmedia-local.
#   usage: bash tests/store/moved-vmedia.sh STAGING-FOLDER [HH-FOLDER]     (as root, with vmedia-local installed; 10 seconds)
# STAGING-FOLDER is what tools/voidix/stage-kit.sh left. /var is a private, empty one, so nothing of the system is touched.
W=$(readlink -f "$1") B=${2:-$W/bin-layout}
[ -x "$W/apps/vmedia/bin/vmedia" ] && [ -s /usr/share/vmedia-sounds/index ] || { sed -n '3,4s/^# *//p' "$0"; exit 1; }
exec unshare -m bash -c '
	mount --make-rprivate / && mkdir -p /tmp/moved.$$ && mount --bind "$1/apps" /tmp/moved.$$ && mount --bind "$2" /mnt || exit 1
	export LD_LIBRARY_PATH=/tmp/lib.$$; mkdir -p $LD_LIBRARY_PATH; cp -a "$1"/stage/usr/lib/*.so* $LD_LIBRARY_PATH/ 2>/dev/null
	cp -L /mnt/hh /tmp/moved-hh.$$; umount /mnt; mkdir -p /tmp/b.$$; mv /tmp/moved-hh.$$ /tmp/b.$$/hh
	mount -t tmpfs tmpfs /var && mkdir /var/apps && mount --move /tmp/moved.$$ /var/apps && rmdir /tmp/moved.$$
	fail=0
	for t in vmedia-bank vmedia-print; do
		B=/tmp/b.$$ APP=/var/apps/vmedia/bin/vmedia SYSTEM_BANK=/usr/share/vmedia-sounds sh tests/vcomp-headless/$t.sh > /tmp/b.$$/log 2>&1 &&
			echo "ok   $t: $(tail -1 /tmp/b.$$/log)" || { echo "FAIL $t: $(tail -1 /tmp/b.$$/log)"; fail=1; }
	done
	rm -r /tmp/b.$$ $LD_LIBRARY_PATH; exit $fail' _ "$W" "$B"
