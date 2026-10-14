/*
 * hwreport: test init for the milestone 2 kernel.
 *
 * Runs as PID 1 from the built-in initramfs. Waits for drivers to start,
 * prints which hardware got a working driver, and saves the report plus
 * the full kernel log to the USB stick it booted from (only a USB device,
 * only a FAT partition that holds \EFI\BOOT\BOOTX64.EFI; internal NVMe
 * drives are never written). Then waits for Enter and powers off.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

static char report[256 * 1024];
static size_t rlen;

static void out(const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if ((size_t)n >= sizeof buf) n = sizeof buf - 1;
	fputs(buf, stdout);
	fflush(stdout);
	if (rlen + n < sizeof report) { memcpy(report + rlen, buf, n); rlen += n; }
}

/* Read a small sysfs file into buf (trailing newline removed). */
static int readf(const char *path, char *buf, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) { buf[0] = 0; return -1; }
	ssize_t n = read(fd, buf, len - 1);
	close(fd);
	if (n < 0) n = 0;
	buf[n] = 0;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' ')) buf[--n] = 0;
	return 0;
}

static const char *link_base(const char *path, char *buf, size_t len)
{
	ssize_t n = readlink(path, buf, len - 1);
	if (n < 0) return NULL;
	buf[n] = 0;
	char *s = strrchr(buf, '/');
	return s ? s + 1 : buf;
}

static int sorted_dir(const char *dir, struct dirent ***list)
{
	return scandir(dir, list, NULL, alphasort);
}

/* Names for the devices found in maintainer hardware dump. */
static const struct { const char *id, *name; } names[] = {
	{ "8086:64a0", "GPU: Arc 130V/140V" },
	{ "8086:641d", "Thermal: Dynamic Tuning" },
	{ "8086:645d", "Camera: IPU7" },
	{ "8086:647d", "Telemetry / crash log" },
	{ "8086:643e", "NPU (not enabled on purpose)" },
	{ "8086:a831", "USB-C xHCI controller" },
	{ "8086:a833", "Thunderbolt / USB4" },
	{ "8086:a845", "Sensor hub ISH (not enabled yet)" },
	{ "8086:a862", "Management engine (CSME)" },
	{ "8086:a87d", "USB xHCI controller" },
	{ "8086:a87f", "Shared SRAM / PMC" },
	{ "8086:a840", "Wi-Fi: BE200" },
	{ "8086:a878", "I2C #0 (touchpad)" },
	{ "8086:a879", "I2C #1 (touchscreen)" },
	{ "8086:a87a", "I2C #2 (speaker amps)" },
	{ "8086:a87b", "I2C #3" },
	{ "8086:a870", "Management engine (MEI)" },
	{ "8086:a828", "Audio (milestone 6)" },
	{ "8086:a822", "SMBus" },
	{ "8086:a823", "SPI flash (not enabled on purpose)" },
	{ "144d:a80d", "NVMe: Samsung PM9C1a (Windows)" },
	{ "1344:5404", "NVMe: Micron 2210 (Arch)" },
};

static const char *pci_name(const char *id, const char *cls)
{
	for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
		if (!strcmp(names[i].id, id)) return names[i].name;
	if (!strncmp(cls, "0x0604", 6)) return "PCI bridge";
	if (!strncmp(cls, "0x0600", 6)) return "Host bridge";
	if (!strncmp(cls, "0x0601", 6)) return "ISA/eSPI bridge";
	return "";
}

static void section(const char *title) { out("\n== %s\n", title); }

static void report_pci(void)
{
	struct dirent **l;
	int n = sorted_dir("/sys/bus/pci/devices", &l);
	section("PCI devices (driver in use)");
	for (int i = 0; i < n; i++) {
		const char *d = l[i]->d_name;
		if (d[0] == '.') { free(l[i]); continue; }
		char p[512], ven[16], dev[16], cls[16], lb[512], id[32];
		snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/vendor", d); readf(p, ven, sizeof ven);
		snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/device", d); readf(p, dev, sizeof dev);
		snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/class", d); readf(p, cls, sizeof cls);
		snprintf(id, sizeof id, "%s:%s", ven + 2, dev + 2);
		snprintf(p, sizeof p, "/sys/bus/pci/devices/%s/driver", d);
		const char *drv = link_base(p, lb, sizeof lb);
		out("  %-12s %-10s %-22s %s\n", d + 5, id, drv ? drv : "-- no driver --", pci_name(id, cls));
		free(l[i]);
	}
	free(l);
}

static void report_usb(void)
{
	struct dirent **l;
	int n = sorted_dir("/sys/bus/usb/devices", &l);
	section("USB devices");
	for (int i = 0; i < n; i++) {
		const char *d = l[i]->d_name;
		char p[512], v[16], pr[16], name[128], lb[512];
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/idVendor", d);
		if (d[0] == '.' || readf(p, v, sizeof v) < 0) { free(l[i]); continue; }
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/idProduct", d); readf(p, pr, sizeof pr);
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/product", d); readf(p, name, sizeof name);
		/* Driver of the first interface. */
		snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/%s:1.0/driver", d, d);
		const char *drv = link_base(p, lb, sizeof lb);
		out("  %-8s %s:%s %-14s %s\n", d, v, pr, drv ? drv : (strchr(d, '-') ? "-- no driver --" : "hub"), name);
		free(l[i]);
	}
	free(l);
}

static void list_class(const char *title, const char *dir, const char *attr)
{
	struct dirent **l;
	int n = sorted_dir(dir, &l);
	section(title);
	if (n <= 0) { out("  (none)\n"); return; }
	int shown = 0;
	for (int i = 0; i < n; i++) {
		const char *d = l[i]->d_name;
		/* Skip duplicate event nodes and non-device entries. */
		if (d[0] != '.' && strncmp(d, "event", 5) && strcmp(d, "version")) {
			char p[512], v[256] = "";
			if (attr && !strcmp(attr, ".")) { snprintf(p, sizeof p, "%s/%s", dir, d); readf(p, v, sizeof v); }
			else if (attr) { snprintf(p, sizeof p, "%s/%s/%s", dir, d, attr); readf(p, v, sizeof v); }
			out("  %-24s %.150s\n", d, v);
			shown++;
		}
		free(l[i]);
	}
	free(l);
	if (!shown) out("  (none)\n");
}

static void report_power(void)
{
	struct dirent **l;
	int n = sorted_dir("/sys/class/power_supply", &l);
	section("Power");
	for (int i = 0; i < n; i++) {
		const char *d = l[i]->d_name;
		if (d[0] != '.') {
			char p[512], cap[32] = "", st[32] = "", on[8] = "";
			snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", d); readf(p, cap, sizeof cap);
			snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", d); readf(p, st, sizeof st);
			snprintf(p, sizeof p, "/sys/class/power_supply/%s/online", d); readf(p, on, sizeof on);
			if (cap[0]) out("  %-10s %s%% %s\n", d, cap, st);
			else out("  %-10s online=%s\n", d, on);
		}
		free(l[i]);
	}
	if (n > 0) free(l);
}

static char klog[1 << 20];
static int klen;

static void report_klog_highlights(void)
{
	klen = klogctl(3 /* SYSLOG_ACTION_READ_ALL */, klog, sizeof klog - 1);
	if (klen < 0) klen = 0;
	klog[klen] = 0;
	static const char *keys[] = { "firmware", "GuC", "HuC", "GSC", "iwlwifi", "Bluetooth: hci",
		"error", "Error", "fail", "WARNING", "taint", "BUG", "xe 0000", NULL };
	section("Kernel log highlights (full log in kernel-log.txt)");
	char *s = klog;
	int shown = 0;
	while (*s && shown < 80) {
		char *e = strchr(s, '\n');
		if (e) *e = 0;
		for (int k = 0; keys[k]; k++)
			if (strstr(s, keys[k])) { out("  %.180s\n", s); shown++; break; }
		if (!e) break;
		*e = '\n';
		s = e + 1;
	}
}

/* Is this block device (e.g. "sda") attached through USB? */
static int is_usb_disk(const char *disk)
{
	char p[256], target[1024];
	snprintf(p, sizeof p, "/sys/block/%s", disk);
	ssize_t n = readlink(p, target, sizeof target - 1);
	if (n < 0) return 0;
	target[n] = 0;
	return strstr(target, "/usb") != NULL;
}

static int save_to_usb(void)
{
	struct dirent **l;
	int n = sorted_dir("/sys/block", &l);
	int saved = 0;
	mkdir("/mnt", 0755);
	for (int i = 0; i < n && !saved; i++) {
		const char *disk = l[i]->d_name;
		if (strncmp(disk, "sd", 2) || !is_usb_disk(disk)) continue;
		/* Try the whole disk and partitions 1..8. */
		for (int part = 0; part <= 8 && !saved; part++) {
			char dev[64];
			if (part) snprintf(dev, sizeof dev, "/dev/%s%d", disk, part);
			else snprintf(dev, sizeof dev, "/dev/%s", disk);
			if (access(dev, F_OK)) continue;
			if (mount(dev, "/mnt", "vfat", MS_NOSUID | MS_NODEV | MS_NOEXEC, "utf8")) continue;
			struct stat st;
			if (stat("/mnt/EFI/BOOT/BOOTX64.EFI", &st) == 0) {
				mkdir("/mnt/voidix-report", 0755);
				int fd = open("/mnt/voidix-report/report.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
				int fd2 = open("/mnt/voidix-report/kernel-log.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
				if (fd >= 0 && fd2 >= 0 &&
				    write(fd, report, rlen) == (ssize_t)rlen &&
				    write(fd2, klog, klen) == klen) {
					fsync(fd); fsync(fd2);
					saved = 1;
					out("\nSaved to the USB stick (%s): voidix-report/report.txt and kernel-log.txt\n", dev);
				}
				if (fd >= 0) close(fd);
				if (fd2 >= 0) close(fd2);
			}
			sync();
			umount("/mnt");
		}
	}
	for (int i = 0; i < n; i++) free(l[i]);
	if (n > 0) free(l);
	return saved;
}

int main(void)
{
	mkdir("/proc", 0755); mkdir("/sys", 0755); mkdir("/dev", 0755);
	mount("proc", "/proc", "proc", 0, NULL);
	mount("sysfs", "/sys", "sysfs", 0, NULL);
	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	int c = open("/dev/console", O_RDWR);
	if (c >= 0) { dup2(c, 0); dup2(c, 1); dup2(c, 2); if (c > 2) close(c); }

	printf("\nVoidix test kernel: waiting 10 seconds for drivers to start...\n");
	fflush(stdout);
	sleep(10);

	struct utsname u;
	uname(&u);
	time_t t = time(NULL);
	char cmd[1024];
	readf("/proc/cmdline", cmd, sizeof cmd);
	out("\nVOIDIX HARDWARE REPORT\n");
	out("kernel  %s %s\n", u.release, u.version);
	out("time    %s", ctime(&t));
	out("cmdline %s\n", cmd);

	report_pci();
	report_usb();
	list_class("Input devices", "/sys/class/input", "name");
	list_class("Disks", "/sys/block", "size");
	list_class("Display outputs (DRM)", "/sys/class/drm", "status");
	list_class("Network interfaces", "/sys/class/net", "address");
	list_class("Bluetooth", "/sys/class/bluetooth", NULL);
	list_class("Backlight", "/sys/class/backlight", "brightness");
	report_power();
	list_class("CPU vulnerabilities (mitigation status)", "/sys/devices/system/cpu/vulnerabilities", ".");
	report_klog_highlights();

	if (!save_to_usb())
		out("\nCould not save the report to a USB stick (none found). Take photos instead.\n");

	out("\nPress Enter to power off.\n");
	char b[8];
	(void)!read(0, b, sizeof b);
	sync();
	reboot(RB_POWER_OFF);
	for (;;) pause();
}
