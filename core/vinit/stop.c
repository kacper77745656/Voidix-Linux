/* Process 1 at power off and restart: waiting for the other processes to end (main.c shutdown_all). In a file of its own so
   that tests/vinit/stop-test.c can run it as process 1 of a new PID namespace. */
#define _GNU_SOURCE
#include "vinit.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Wait until no other process is left, at most `tenths` tenths of a second; 1 when none is left. Every process outside the
   kernel descends from process 1, so none is left exactly when we have no child left to collect (ECHILD). (Until 2026-11-22
   this asked kill(-1, 0), which also counts the kernel's own threads: it never said "none left", and every power off and
   restart waited the whole 5 s and then 1 s more; maintainer: "powering off takes a little while".) */
int stop_wait_gone(int tenths)
{
	struct timespec t0, t;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		pid_t r;
		while ((r = waitpid(-1, NULL, WNOHANG)) > 0) {}
		if (r < 0 && errno == ECHILD) return 1;
		clock_gettime(CLOCK_MONOTONIC, &t);
		long ms = (long)(t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000;
		if (ms >= tenths * 100L) return 0;
		usleep(ms < 300 ? 20000 : 100000);     /* most are gone within the first moments: look every 20 ms at first */
	}
}

/* For the log: the processes still there (not the kernel's threads, whose parent is kthreadd, process 2). */
void stop_log_left(const char *when)
{
	char list[600] = "";
	size_t n = 0;
	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		int pid = atoi(e->d_name);
		if (pid <= 2) continue;
		char p[64], line[256], name[64] = "?";
		int ppid = -1;
		snprintf(p, sizeof p, "/proc/%d/status", pid);
		FILE *f = fopen(p, "re");
		if (!f) continue;
		while (fgets(line, sizeof line, f)) {
			if (!strncmp(line, "Name:", 5)) sscanf(line + 5, "%63s", name);
			else if (!strncmp(line, "PPid:", 5)) ppid = atoi(line + 5);
		}
		fclose(f);
		if (ppid == 2 || ppid == 0) continue;
		int k = snprintf(list + n, sizeof list - n, " %s(%d)", name, pid);
		if (k < 0 || (size_t)k >= sizeof list - n) break;
		n += (size_t)k;
	}
	if (d) closedir(d);
	logmsg("still running %s:%s\n", when, list[0] ? list : " (none found)");
}
