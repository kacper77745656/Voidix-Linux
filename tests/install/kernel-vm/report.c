/* The first program of the virtual PC in kernel-vm.sh, instead of vunlock: writes what the kernel says about itself onto a disk that the
 * kernel has a driver for, and switches the PC off. Lines: "NAME<tab>TEXT". */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/klog.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>

static char out[4 << 20];
static size_t n;

static void add(const char *name, const char *text)
{
	int r = snprintf(out + n, sizeof out - n, "%s\t%s\n", name, text);
	if (r > 0 && (size_t)r < sizeof out - n) n += (size_t)r;
}

static void file(const char *name, const char *path)       /* its first line */
{
	char b[4096] = "-";
	int f = open(path, O_RDONLY);
	if (f >= 0) {
		ssize_t r = read(f, b, sizeof b - 1);
		b[r > 0 ? r : 0] = 0;
		b[strcspn(b, "\n")] = 0;
		close(f);
	}
	add(name, b);
}

/* every entry of a folder: PREFIX and its name, and the file SUB in it (or itself) */
static void folder(const char *prefix, const char *dir, const char *sub)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char name[600], path[600];
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		snprintf(name, sizeof name, "%s%s", prefix, e->d_name);
		snprintf(path, sizeof path, "%s/%s%s", dir, e->d_name, sub);
		file(name, path);
	}
	if (d) closedir(d);
}

int main(void)
{
	static char log[2 << 20];
	int disk = -1;
	mkdir("/proc", 0755); mkdir("/sys", 0755); mkdir("/dev", 0755);
	mount("proc", "/proc", "proc", 0, NULL); mount("sysfs", "/sys", "sysfs", 0, NULL); mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	for (int i = 0; i < 300 && disk < 0; i++) {
		disk = open("/dev/nvme0n1", O_RDWR);
		if (disk < 0) disk = open("/dev/sda", O_RDWR);
		if (disk < 0) usleep(100000);
	}
	sleep(1);                                             /* the other disk */
	add("REPORT", "1");
	file("version", "/proc/version"); file("cmdline", "/proc/cmdline"); file("uptime", "/proc/uptime");
	folder("bug ", "/sys/devices/system/cpu/vulnerabilities", "");
	folder("scheduler ", "/sys/block", "/queue/scheduler");
	file("compaction", "/proc/sys/vm/compaction_proactiveness");
	int r = klogctl(3, log, sizeof log - 1);
	for (char *l = strtok(r > 0 ? log : NULL, "\n"); l; l = strtok(NULL, "\n")) add("log", l);
	add("END", "1");
	if (disk >= 0) { ssize_t w = write(disk, out, (n + 4095) & ~4095ul); (void)w; fsync(disk); }
	reboot(RB_POWER_OFF);
	for (;;) pause();
}
