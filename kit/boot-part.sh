# Sourced by the kit scripts: mount this system's boot partition on /boot.
# The boot file names it on the kernel command line (voidix.esp=FAT volume id, since the SSD install of 2026-11-13);
# older boot files (the stick) have none, and then it is the stick's first partition, /dev/sda1.
boot_part() {
	esp=$(tr ' ' '\n' < /proc/cmdline | sed -n 's/^voidix\.esp=//p')
	if [ -n "$esp" ]; then
		BOOTDEV=$(findfs "UUID=$esp" 2>/dev/null) || { echo "cannot find the boot partition (voidix.esp=$esp)"; return 1; }
	else
		BOOTDEV=/dev/sda1
	fi
	mount | grep -q ' /boot ' && return 0
	mount "$BOOTDEV" /boot || { echo "cannot mount $BOOTDEV on /boot"; return 1; }
}
