/* Stand-in for /usr/bin/vinit in the boot test: leaves a marker on the disk and powers off. */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include <unistd.h>
int main(void)
{
	int k = open("/dev/kmsg", O_WRONLY);
	if (k >= 0) { const char *m = "fakeinit: started as process 1\n"; if (write(k, m, strlen(m)) < 0) {} }
	int f = open("/var/marker", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (f >= 0) {
		/* what the kernel offers per process (Activity reads these) */
		char line[200];
		int n = snprintf(line, sizeof line, "proc smaps_rollup %s, io %s\n", access("/proc/1/smaps_rollup", R_OK) ? "no" : "yes",
				 access("/proc/1/io", R_OK) ? "no" : "yes");
		if (write(f, line, (size_t)n) < 0) {}
	}
	if (f >= 0) { if (write(f, "vinit reached\n", 14) < 0) {} fsync(f); close(f); }
	/* the kernel log, for reading after the test */
	int in = open("/dev/kmsg", O_RDONLY | O_NONBLOCK), out = open("/var/kmsg.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	char b[8192]; ssize_t n;
	while (in >= 0 && out >= 0 && (n = read(in, b, sizeof b)) > 0) if (write(out, b, n) < 0) break;
	if (out >= 0) { fsync(out); close(out); }
	sync();
	sleep(2);
	reboot(RB_POWER_OFF);
	for (;;) pause();
}
