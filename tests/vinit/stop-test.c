/* (2026-11-22) vinit's waiting at power off and restart (core/vinit/stop.c), run as process 1 of a new PID namespace (see
   stop-test.sh): processes that end when asked, an orphaned grandchild, and one that ignores the request.
   Before this, the wait asked kill(-1, 0), which on the real system also counts the kernel's threads (kthreadd and its
   children are processes to it): it never said "none left", so every power off waited the whole 5 s and then 1 s more. In a
   PID namespace the kernel's threads are not visible, so that part can only be shown on the real system; this test shows
   that the new wait ends as soon as the last process is gone, and still waits the 5 s for one that does not end. */
#define _GNU_SOURCE
#include "vinit.h"
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int pass, failn;
static char logged[2000];
static void ok(int c, const char *what) { printf("%s %s\n", c ? "ok  " : "FAIL", what); if (c) pass++; else failn++; fflush(stdout); }

void logmsg(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	size_t n = strlen(logged);
	vsnprintf(logged + n, sizeof logged - n, fmt, ap);
	va_end(ap);
}

static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }

static pid_t child(const char *name, int ignore_term, int orphan)
{
	pid_t p = fork();
	if (p) return p;
	prctl(PR_SET_NAME, name);
	if (ignore_term) signal(SIGTERM, SIG_IGN);
	if (orphan && fork()) _exit(0);              /* the parent goes at once: the grandchild is left to process 1 */
	if (orphan) prctl(PR_SET_NAME, "orphan");
	for (;;) pause();
}

int main(void)
{
	if (getpid() != 1) { fprintf(stderr, "run me as process 1 of a new PID namespace (stop-test.sh)\n"); return 2; }
	char what[400];
	/* 1: everything ends when asked */
	child("quick1", 0, 0); child("quick2", 0, 0); child("quick3", 0, 1);
	usleep(200000);
	long t0 = now_ms();
	kill(-1, SIGTERM);
	int gone = stop_wait_gone(50);
	long ms = now_ms() - t0;
	snprintf(what, sizeof what, "all end when asked (one an orphaned grandchild): the wait is over after %ld ms (at most 300, not 5000)", ms);
	ok(gone && ms <= 300, what);
	ok(stop_wait_gone(10) == 1, "nothing left: the second wait ends at once too");
	/* 2: one does not end */
	child("stubborn", 1, 0); child("quick4", 0, 0);
	usleep(200000);
	logged[0] = 0;
	t0 = now_ms();
	kill(-1, SIGTERM);
	gone = stop_wait_gone(50);
	ms = now_ms() - t0;
	snprintf(what, sizeof what, "one ignores the request: still waits the full 5 s (%ld ms) and says so", ms);
	ok(!gone && ms >= 4950 && ms <= 5400, what);
	stop_log_left("5 s after being asked to end");
	snprintf(what, sizeof what, "the log names it, and only it: \"%.200s\"", logged);
	ok(strstr(logged, "stubborn(") && !strstr(logged, "quick4"), what);
	t0 = now_ms();
	kill(-1, SIGKILL);
	gone = stop_wait_gone(10);
	ms = now_ms() - t0;
	snprintf(what, sizeof what, "after it is ended, the wait is over after %ld ms", ms);
	ok(gone && ms <= 300, what);
	printf("stop: %d passed, %d failed\n", pass, failn);
	return failn != 0;
}
