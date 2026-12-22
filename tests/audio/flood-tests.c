/* One app that floods vaudio with messages must not hold up the others: while six processes send as fast as they can on one
   connection, a second app connects 20 times and each time waits for the answer to its hello. Usage: flood-tests SOCKET */
#define _GNU_SOURCE
#include "../../core/vaudio/proto.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static double ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static int reach(const char *path)
{
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	return connect(fd, (struct sockaddr *)&a, sizeof a) ? -1 : fd;
}

/* How long the answer to a hello takes; -1: none within a second. */
static double hello(const char *path)
{
	double t = ms();
	int fd = reach(path);
	struct va_msg m = { VA_HELLO, VA_VERSION, 4096 };
	if (fd < 0 || send(fd, &m, sizeof m, MSG_NOSIGNAL) != sizeof m) return -1;
	struct pollfd p = { .fd = fd, .events = POLLIN };
	int ok = poll(&p, 1, 1000) == 1 && recv(fd, &m, sizeof m, 0) == sizeof m && m.type == VA_OK;
	close(fd);
	return ok ? ms() - t : -1;
}

int main(int argc, char **argv)
{
	if (argc != 2) return 2;
	pid_t kid[6];
	int fd = reach(argv[1]);
	if (fd < 0 || hello(argv[1]) < 0) { printf("FAIL  vaudio does not answer\n"); return 1; }
	for (int i = 0; i < 6; i++) if (!(kid[i] = fork())) {
		struct va_msg m = { VA_KICK, 0, 0 };
		for (;;) send(fd, &m, sizeof m, MSG_NOSIGNAL);
	}
	usleep(100000);
	int lost = 0;
	double worst = 0;
	for (int i = 0; i < 20 && lost < 3; i++) {
		double t = hello(argv[1]);
		if (t < 0) lost++;
		else if (t > worst) worst = t;
	}
	for (int i = 0; i < 6; i++) { kill(kid[i], SIGKILL); waitpid(kid[i], NULL, 0); }
	int bad = lost || worst > 100;
	printf("%s  while one app floods the mixer, another is answered: %d not within a second, the slowest took %.1f ms\n", bad ? "FAIL" : "PASS", lost, worst);
	return bad;
}
