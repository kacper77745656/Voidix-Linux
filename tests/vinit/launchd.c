/* launchd: runs vinit's launch socket on its own, for the workspace test (launch-tests.py).
   Usage: launchd SOCKET APPSDIR     prints "ready" when it listens. Not part of the system. */
#define _GNU_SOURCE
#include "vinit.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>

void logmsg(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

static void reaper(int sig)
{
	(void)sig;
	while (waitpid(-1, NULL, WNOHANG) > 0) {}
}

int main(int argc, char **argv)
{
	if (argc < 3) return 2;
	struct sigaction sa = { .sa_handler = reaper, .sa_flags = SA_RESTART | SA_NOCLDSTOP };
	sigaction(SIGCHLD, &sa, NULL);
	int fd = launch_listen(argv[1], argv[2]);
	if (fd < 0) { perror("launchd: listen"); return 1; }
	printf("ready\n");
	fflush(stdout);
	for (;;) {                                         /* like vinit's main loop: the listening socket and the waiting starts */
		struct pollfd p[9] = { { .fd = launch_full() ? -1 : fd, .events = POLLIN } };
		int np = 1 + launch_pollfds(p + 1, 8);
		long long d = launch_deadline();
		struct timespec t;
		clock_gettime(CLOCK_MONOTONIC, &t);
		long long now = t.tv_sec * 1000LL + t.tv_nsec / 1000000;
		int timeout = d < 0 ? -1 : d > now ? (int)(d - now) : 0;
		if (poll(p, np, timeout) > 0 && (p[0].revents & POLLIN)) launch_serve(fd);
		launch_events();
		clock_gettime(CLOCK_MONOTONIC, &t);
		launch_timeouts(t.tv_sec * 1000LL + t.tv_nsec / 1000000);
	}
}
