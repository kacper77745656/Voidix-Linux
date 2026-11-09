/* Test programs for vinit's socket activation (`socket =` in a service file).
   sockserv echo   : takes the listening socket vinit passes as descriptor 3, answers every connection with
                     "hello from PID", and ends 1.5 s after the last one.
   sockserv crash  : ends at once without looking at the socket.
   sockserv stuck  : ignores SIGTERM and never ends (a service that has to be ended the hard way).
   sockserv client PATH [seqpacket] : connects, prints the answer ("none" after 6 s). */
#define _GNU_SOURCE
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "crash")) return 1;
	if (argc >= 2 && !strcmp(argv[1], "stuck")) {
		signal(SIGTERM, SIG_IGN);
		for (;;) pause();
	}
	if (argc >= 2 && !strcmp(argv[1], "echo")) {
		const char *n = getenv("LISTEN_FDS");
		if (!n || atoi(n) != 1) { puts("no LISTEN_FDS"); return 2; }
		printf("serving on descriptor 3\n");
		fflush(stdout);
		for (;;) {
			struct pollfd p = { .fd = 3, .events = POLLIN };
			if (poll(&p, 1, 1500) <= 0) break;
			int c = accept(3, NULL, NULL);
			if (c < 0) continue;
			char m[64];
			int l = snprintf(m, sizeof m, "hello from %d", (int)getpid());
			send(c, m, (size_t)l, 0);
			close(c);
		}
		return 0;
	}
	if (argc >= 3 && !strcmp(argv[1], "client")) {
		int s = socket(AF_UNIX, argc > 3 ? SOCK_SEQPACKET : SOCK_STREAM, 0);
		struct sockaddr_un a = { .sun_family = AF_UNIX };
		snprintf(a.sun_path, sizeof a.sun_path, "%s", argv[2]);
		if (connect(s, (struct sockaddr *)&a, sizeof a)) { perror("connect"); return 1; }
		struct pollfd p = { .fd = s, .events = POLLIN };
		char b[100];
		ssize_t r = poll(&p, 1, 6000) > 0 ? recv(s, b, sizeof b - 1, 0) : -1;
		if (r > 0) { b[r] = 0; puts(b); } else puts("none");
		return r > 0 ? 0 : 1;
	}
	return 2;
}
