/* vpower chooses its input devices from /sys, without opening them. On the real devices of this computer (read-only): /sys says the
   same as the device itself, and the choice is the same. Prints what both ways cost.
   Build: cc -O1 -Icore/net -o input-caps tests/power/input-caps.c -lm (root) */
#define main vpower_main
#include "../../core/power/vpower.c"
#undef main

static double ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

int main(void)
{
	int n = 0, bad = 0, wanted = 0;
	double look = 0, opening = 0;
	DIR *d = opendir("/dev/input");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (strncmp(e->d_name, "event", 5)) continue;
		unsigned long k1[(KEY_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 }, k2[sizeof k1 / sizeof *k1] = { 0 };
		unsigned long s1[(SW_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 }, s2[sizeof s1 / sizeof *s1] = { 0 };
		double a = ms();
		int r = caps(e->d_name, "key", k1, sizeof k1 / sizeof *k1) | caps(e->d_name, "sw", s1, sizeof s1 / sizeof *s1);
		double b = ms();
		char p[300];
		snprintf(p, sizeof p, "/dev/input/%s", e->d_name);
		int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		ioctl(fd, EVIOCGBIT(EV_KEY, sizeof k2), k2);
		ioctl(fd, EVIOCGBIT(EV_SW, sizeof s2), s2);
		close(fd);
		look += b - a;
		opening += ms() - b;
		n++;
		wanted += useful(k1, s1);
		if (r || memcmp(k1, k2, sizeof k1) || memcmp(s1, s2, sizeof s1) || useful(k1, s1) != useful(k2, s2)) { bad++; printf("FAIL  %s: /sys and the device do not agree\n", e->d_name); }
	}
	unsigned long k[2] = { 0 };
	if (caps("event9999", "key", k, 2) != -1) { bad++; puts("FAIL  a device that is not there"); }
	printf("%s  %d devices, %d wanted: looking in /sys %.2f ms, opening and closing %.1f ms\n", bad || !n ? "FAIL" : "PASS", n, wanted, look, opening);
	return bad || !n;
}
