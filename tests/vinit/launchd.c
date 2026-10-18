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
	for (;;) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		if (poll(&p, 1, -1) > 0) launch_serve(fd);
	}
}
