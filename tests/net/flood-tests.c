/* One badly behaved program must not take the name lookups away from the others. In a network of its own (needs root), with a
   server address where nothing listens, so every answer is an error that comes at once:
     1  six processes send questions over UDP as fast as they can while another program asks 20 times over TCP
     2  a program sends many questions over TCP and leaves without reading the answers, or stays and never reads them: vdns
        goes on (until 2026-12-22 it crashed: the rest of the questions was moved by a length below zero)
   Usage: flood-tests VDNS CA-FILE */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <net/if.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* length, then the question: "a.test A" with recursion wanted */
static const unsigned char ask[] = "\0\x18\x12\x34\x01\0\0\1\0\0\0\0\0\0\1a\4test\0\0\1\0\1";
#define ASK 26

static double ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static int reach(int type)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	int fd = socket(AF_INET, type | SOCK_CLOEXEC, 0);
	return connect(fd, (struct sockaddr *)&a, sizeof a) ? -1 : fd;
}

/* How long an answer over TCP takes; -1: none within a second. */
static double answer(void)
{
	double t = ms();
	int fd = reach(SOCK_STREAM), ok = 0;
	unsigned char b[600];
	if (fd >= 0 && send(fd, ask, ASK, MSG_NOSIGNAL) == ASK) {
		struct pollfd p = { .fd = fd, .events = POLLIN };
		ok = poll(&p, 1, 1000) == 1 && recv(fd, b, sizeof b, 0) >= 14 && b[2] == 0x12 && b[3] == 0x34;
	}
	if (fd >= 0) close(fd);
	return ok ? ms() - t : -1;
}

/* Many questions of a kind vdns refuses at once (operation 1). stay: hold the connection open without reading. */
static void rude(int stay)
{
	static unsigned char many[ASK * 2000];
	for (int i = 0; i < 2000; i++) { memcpy(many + i * ASK, ask, ASK); many[i * ASK + 4] = 0x09; }
	int fd = reach(SOCK_STREAM);
	if (fd < 0) return;
	if (stay) {
		int small = 4096;
		setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &small, sizeof small);
		for (int i = 0; i < 400; i++) {
			struct pollfd p = { .fd = fd, .events = POLLOUT };
			if (poll(&p, 1, 200) != 1 || send(fd, many, sizeof many, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) break;
		}
	} else {
		send(fd, many, sizeof many, MSG_NOSIGNAL);
		struct linger now = { 1, 0 };           /* (closes at once, with a reset) */
		setsockopt(fd, SOL_SOCKET, SO_LINGER, &now, sizeof now);
	}
	close(fd);
}

int main(int argc, char **argv)
{
	if (argc != 3) return 2;
	struct ifreq r = { .ifr_name = "lo", .ifr_flags = IFF_UP | IFF_RUNNING };
	if (unshare(CLONE_NEWNET) || ioctl(socket(AF_INET, SOCK_DGRAM, 0), SIOCSIFFLAGS, &r)) { perror("a network of its own"); return 2; }
	pid_t dns = fork(), kid[6];
	if (!dns) { execl(argv[1], "vdns", "--server", "127.0.0.1:9", "--ca", argv[2], (char *)NULL); _exit(127); }
	usleep(500000);
	double alone = answer(), worst = 0;
	for (int i = 0; i < 6; i++) if (!(kid[i] = fork())) {
		int fd = reach(SOCK_DGRAM);
		for (;;) send(fd, ask + 2, ASK - 2, MSG_NOSIGNAL);
	}
	usleep(100000);
	int lost = 0;
	for (int i = 0; i < 20 && lost < 3; i++) {
		double t = answer();
		if (t < 0) lost++;
		else if (t > worst) worst = t;
	}
	for (int i = 0; i < 6; i++) { kill(kid[i], SIGKILL); waitpid(kid[i], NULL, 0); }
	int bad = alone < 0 || lost;
	printf("%s  while one program floods vdns, another is answered: %d not within a second, the slowest took %.1f ms (alone %.1f ms)\n", bad ? "FAIL" : "PASS", lost, worst, alone);
	for (int stay = 0; stay < 2; stay++) {
		int st = 0, ended = 0;
		for (int i = 0; i < (stay ? 3 : 100) && !ended; i++) { rude(stay); ended = waitpid(dns, &st, WNOHANG) == dns; }
		double t = -1;
		if (!ended) { t = answer(); usleep(20000); ended = waitpid(dns, &st, WNOHANG) == dns; }
		if (ended) printf("FAIL  a program that %s: vdns ended (signal %d)\n", stay ? "never reads its answers" : "leaves without its answers", WIFSIGNALED(st) ? WTERMSIG(st) : 0);
		else printf("%s  a program that %s: vdns goes on (another is answered in %.1f ms)\n", t < 0 ? "FAIL" : "PASS", stay ? "never reads its answers" : "leaves without its answers", t);
		if (ended || t < 0) bad = 1;
		if (ended) {
			dns = fork();
			if (!dns) { execl(argv[1], "vdns", "--server", "127.0.0.1:9", "--ca", argv[2], (char *)NULL); _exit(127); }
			usleep(500000);
		}
	}
	kill(dns, SIGKILL);
	waitpid(dns, NULL, 0);
	return bad;
}
