/* Starting from the installer stick (boot option voidix.live=UUID of the stick's ext4 partition): no password. The stick is
   only read. A memory layer lies over it, so the running system can write everywhere and everything is gone at power off.
   The stick holds system/ (the tree the installer copies) and live/ (what only the stick needs: modules, all firmware). */
#define _GNU_SOURCE
#include "live.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

/* The ext4 partition with this UUID (hex digits with dashes): /dev/... in path. 0 when found. */
int live_find(const char *uuid, char *path, size_t n)
{
	uint8_t want[16];
	int k = 0;
	for (const char *p = uuid; *p && k < 32; p++) {
		int v = *p >= '0' && *p <= '9' ? *p - '0' : (*p | 32) >= 'a' && (*p | 32) <= 'f' ? (*p | 32) - 'a' + 10 : -1;
		if (v < 0) continue;
		if (k & 1) want[k / 2] |= (uint8_t)v;
		else want[k / 2] = (uint8_t)(v << 4);
		k++;
	}
	if (k != 32) return -1;
	DIR *d = opendir("/sys/class/block");
	if (!d) return -1;
	int found = -1;
	struct dirent *e;
	while (found && (e = readdir(d))) {
		if (e->d_name[0] == '.' || !strncmp(e->d_name, "loop", 4) || !strncmp(e->d_name, "ram", 3)) continue;
		char dev[280];
		uint8_t sb[256];
		snprintf(dev, sizeof dev, "/dev/%s", e->d_name);
		int fd = open(dev, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		if (pread(fd, sb, sizeof sb, 1024) == (ssize_t)sizeof sb && sb[56] == 0x53 && sb[57] == 0xef && !memcmp(sb + 104, want, 16)) {
			snprintf(path, n, "%s", dev);
			found = 0;
		}
		close(fd);
	}
	closedir(d);
	return found;
}

/* Put the system together at root. 0, or -1 with the reason in err. */
int live_mount(const char *dev, const char *root, char *err, size_t n)
{
	char to[200], opt[300];
#define FAIL(what) do { snprintf(err, n, "%s: %s", what, strerror(errno)); return -1; } while (0)
	mkdir("/stick", 0755);
	mkdir("/layer", 0755);
	if (mount(dev, "/stick", "ext4", MS_RDONLY | MS_NOATIME, "noload")) FAIL("The stick could not be read");
	if (mount("layer", "/layer", "tmpfs", MS_NOATIME, "mode=0755,size=70%")) FAIL("No memory for the live system");
	mkdir("/layer/up", 0755);
	mkdir("/layer/work", 0755);
	snprintf(opt, sizeof opt, "lowerdir=/stick/live:/stick/system,upperdir=/layer/up,workdir=/layer/work");
	if (mount("voidix", root, "overlay", MS_NOATIME, opt)) FAIL("The live system could not be put together");
	/* vinit leaves /run alone when run/live is there. */
	snprintf(to, sizeof to, "%s/run", root);
	if (mount("run", to, "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755")) FAIL("/run");
	snprintf(to, sizeof to, "%s/run/live", root);
	mkdir(to, 0755);
	snprintf(to, sizeof to, "%s/run/live/boot", root);
	mkdir(to, 0755);
	snprintf(to, sizeof to, "%s/run/live/stick", root);
	mkdir(to, 0755);
	/* The layer keeps its own hold on /stick; the installer reads it here. */
	if (mount("/stick", to, NULL, MS_BIND, NULL) || mount(NULL, to, NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NODEV | MS_NOSUID, NULL))
		FAIL("The stick could not be shown to the installer");
	snprintf(to, sizeof to, "%s/run/live/device", root);
	int fd = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd >= 0) { dprintf(fd, "%s\n", dev); close(fd); }
	return 0;
}
