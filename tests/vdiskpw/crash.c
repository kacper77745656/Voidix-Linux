/* Test shim: LD_PRELOAD library that stops the process (SIGKILL) at the Nth
   write to the disk image, or part-way through it (a torn write).
     VX_CRASH_AT=N   die at the Nth pwrite
     VX_CRASH_TORN=1 write only the first half of that pwrite before dying
   Also counts the writes into VX_COUNT_FILE when set (for the test loop). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static int count;

static void report(void)
{
	const char *f = getenv("VX_COUNT_FILE");
	if (!f) return;
	FILE *o = fopen(f, "w");
	if (o) { fprintf(o, "%d\n", count); fclose(o); }
}

ssize_t pwrite(int fd, const void *buf, size_t n, off_t off)
{
	static ssize_t (*real)(int, const void *, size_t, off_t);
	if (!real) real = dlsym(RTLD_NEXT, "pwrite");
	const char *at = getenv("VX_CRASH_AT");
	count++;
	report();
	if (at && count == atoi(at)) {
		if (getenv("VX_CRASH_TORN")) real(fd, buf, n / 2, off);
		kill(getpid(), SIGKILL);
	}
	return real(fd, buf, n, off);
}
