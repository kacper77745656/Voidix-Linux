/* Test of vinit's start-up clock (set_clock in core/vinit/main.c, net/clock.h): the hardware clock is used unless it
   is earlier than the last time vtime saved or the build time; then that time is used and CLOCK_GUESSED is left.
   The hardware clock read and the clock set are faked; run it with clock-test.sh (own mount namespace: a fresh /run
   and /var/lib, so the live system's files are not touched). */
#define _GNU_SOURCE
#include <sys/ioctl.h>
#include <sys/time.h>
int fake_ioctl(int fd, unsigned long req, ...);
int fake_settimeofday(const struct timeval *tv, const void *tz);
#define ioctl fake_ioctl
#define settimeofday fake_settimeofday
#define main vinit_main
#include "../../core/vinit/main.c"
#undef ioctl
#undef settimeofday
#undef main

static struct rtc_time fake_rtc;
static int rtc_fails;
static long long set_to = -1;

int fake_ioctl(int fd, unsigned long req, ...)
{
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (req == RTC_RD_TIME) {
		if (rtc_fails) { errno = EIO; return -1; }
		*(struct rtc_time *)arg = fake_rtc;
		return 0;
	}
	return ioctl(fd, req, arg);
}

int fake_settimeofday(const struct timeval *tv, const void *tz)
{
	(void)tz;
	if (tv) set_to = tv->tv_sec;
	return 0;
}

static int fails;

static void rtc(int y, int mo, int d, int h, int mi)
{
	fake_rtc = (struct rtc_time){ .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi };
	rtc_fails = 0;
}

static void saved(long long t)
{
	unlink(CLOCK_SAVED);
	if (t) { FILE *f = fopen(CLOCK_SAVED, "w"); fprintf(f, "%lld\n", t); fclose(f); }
}

static void run(const char *name, long long want, int want_guessed)
{
	unlink(CLOCK_GUESSED);
	set_to = -1;
	set_clock();
	int guessed = access(CLOCK_GUESSED, F_OK) == 0;
	int ok = set_to == want && guessed == want_guessed;
	printf("%s  %s\n", ok ? "PASS" : "FAIL", name);
	if (!ok) { printf("      set %lld (want %lld), guessed %d (want %d)\n", set_to, want, guessed, want_guessed); fails++; }
}

int main(void)
{
	setenv("TZ", "Europe/London", 1);
	tzset();
	kmsg = -1;
	mkdir("/run/vinit", 0755);
	long long dec14 = 1797285600;                        /* 2026-12-14 22:00:00 UTC */
	saved(dec14);
	rtc(2026, 12, 15, 12, 0);                            /* GMT: local = UTC */
	run("right hardware clock (winter): used", 1797336000, 0);
	rtc(2027, 7, 1, 12, 0);                              /* BST: 11:00 UTC */
	saved(1813536000);                                   /* 2027-06-21 */
	run("right hardware clock (summer, local time): used", 1814439600, 0);
	saved(dec14);
	rtc(2025, 11, 26, 0, 0);                             /* the reset clock of 2026-12-15 */
	run("reset hardware clock: last saved time used, marked", dec14, 1);
	saved(0);
	run("reset hardware clock, nothing saved: build time used, marked", 1796083200, 1);
	rtc(1970, 1, 1, 0, 0);
	run("flat hardware clock, nothing saved: build time used, marked", 1796083200, 1);
	saved(dec14);
	rtc_fails = 1;
	run("hardware clock unreadable: last saved time used, marked", dec14, 1);
	FILE *f = fopen(CLOCK_SAVED, "w"); fputs("garbage\n", f); fclose(f);
	rtc(2025, 11, 26, 0, 0);
	run("unreadable saved file: build time used, marked", 1796083200, 1);
	printf(fails ? "%d FAILED\n" : "ALL PASS\n", fails);
	return fails != 0;
}
