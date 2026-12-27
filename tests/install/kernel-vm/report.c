/* The first program of the virtual PC in kernel-vm.sh, instead of vunlock: writes what the kernel says about itself onto a disk that the
 * kernel has a driver for, and switches the PC off. Lines: "NAME<tab>TEXT". kernel-vm/pc.py makes folders like /sys and /proc of them. */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/klog.h>
#include <sys/mount.h>
#include <sys/prctl.h>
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

/* every device of a bus: "device BUS NAME FILE", and its driver, if it has one */
static void devices(const char *bus)
{
	static const char *files[] = {"modalias", "class", "vendor", "device", "vendor_id"};
	char dir[64], path[600], name[600], to[600];
	snprintf(dir, sizeof dir, "/sys/bus/%s/devices", bus);
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
			snprintf(path, sizeof path, "%s/%.200s/%s", dir, e->d_name, files[i]);
			snprintf(name, sizeof name, "device %s %.200s %s", bus, e->d_name, files[i]);
			if (!access(path, R_OK)) file(name, path);
		}
		snprintf(path, sizeof path, "%s/%.200s/driver", dir, e->d_name);
		ssize_t r = readlink(path, to, sizeof to - 1);
		if (r <= 0) continue;
		to[r] = 0;
		snprintf(name, sizeof name, "device %s %.200s driver", bus, e->d_name);
		add(name, strrchr(to, '/') ? strrchr(to, '/') + 1 : to);
	}
	if (d) closedir(d);
}

static void cpuinfo(void)                                  /* the whole file: "cpuinfo LINE" */
{
	char l[8192];
	FILE *f = fopen("/proc/cpuinfo", "r");
	while (f && fgets(l, sizeof l, f)) { l[strcspn(l, "\n")] = 0; add("cpuinfo", l); }
	if (f) fclose(f);
}

int main(void)
{
	static char switch_off;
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
	devices("pci"); devices("hdaudio"); devices("usb"); cpuinfo();
	file("cpu modalias", "/sys/devices/system/cpu/modalias");
	/* what Proton uses for Windows games (kernel/base.config) */
	add("ntsync", access("/dev/ntsync", R_OK) ? "no" : "yes");
	add("dispatch", prctl(59 /* PR_SET_SYSCALL_USER_DISPATCH */, 1, 0, 0, &switch_off) ? "no" : "yes");
	prctl(59, 0, 0, 0, 0);                                /* off again */
	int r = klogctl(3, log, sizeof log - 1);
	for (char *l = strtok(r > 0 ? log : NULL, "\n"); l; l = strtok(NULL, "\n")) add("log", l);
	add("END", "1");
	if (disk >= 0) { ssize_t w = write(disk, out, (n + 4095) & ~4095ul); (void)w; fsync(disk); }
	reboot(RB_POWER_OFF);
	for (;;) pause();
}
