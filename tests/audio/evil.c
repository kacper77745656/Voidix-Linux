/* A badly behaved app: says hello, then writes nonsense into its ring. vaudio must drop it and carry on.
   Modes: 1, 2 = playing ring positions that make no sense; 3 = wrong version; 4 = a huge ring; 5 = never says hello;
   6, 7, 8 = the same kind of thing for a recording (VA_HELLO_CAPTURE): 6 = `played` far ahead, 7 = `written` far ahead,
   8 = `window` of 1 frame (every period overflows: the recording must stop with xrun, vaudio must not drop it or crash). */
#include "../../core/vaudio/proto.h"
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : VA_SOCKET;
	int mode = argc > 2 ? atoi(argv[2]) : 0;
	int s = socket(AF_UNIX, SOCK_SEQPACKET, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	if (connect(s, (struct sockaddr *)&a, sizeof a)) { perror("connect"); return 1; }
	if (mode == 5) {                                                       /* never says hello: vaudio must drop it after 5 s */
		time_t t0 = time(NULL);
		char b;
		ssize_t n = recv(s, &b, 1, 0);
		printf("silent connection: recv=%zd after %ld s\n", n, (long)(time(NULL) - t0));
		return 0;
	}
	struct va_msg m = { mode >= 6 ? VA_HELLO_CAPTURE : VA_HELLO, mode == 3 ? 99 : VA_VERSION, mode == 4 ? 0xffffffffu : 4096 };
	send(s, &m, sizeof m, 0);
	char ctl[CMSG_SPACE(sizeof(int))];
	struct iovec iov = { &m, sizeof m };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = ctl, .msg_controllen = sizeof ctl };
	ssize_t r = recvmsg(s, &mh, 0);
	int fd = -1;
	for (struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c)) if (c->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(c), sizeof fd);
	printf("reply type %u a=%u fd=%d (%zd bytes)\n", m.type, m.a, fd, r);
	if (fd < 0) return 0;
	size_t len = VA_HDR + (size_t)m.a * VA_FRAME;
	struct va_ring *ring = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (ring == MAP_FAILED) { perror("mmap"); return 1; }
	printf("shrink: %s\n", ftruncate(fd, 4096) ? "refused (sealed)" : "ALLOWED");
	if (mode == 1) atomic_store(&ring->written, 1ull << 40);             /* claims far more than the ring holds */
	if (mode == 2) { atomic_store(&ring->played, 100); atomic_store(&ring->written, 5); }     /* written behind played */
	if (mode == 6) atomic_store(&ring->played, 1ull << 40);
	if (mode == 7) atomic_store(&ring->written, 1ull << 40);
	if (mode == 8) atomic_store(&ring->window, 1);
	atomic_store(&ring->run, 1);
	struct va_msg k = { VA_KICK, 0, 0 };
	send(s, &k, sizeof k, 0);
	usleep(500000);
	char c;
	do r = recv(s, &c, 1, MSG_DONTWAIT); while (r > 0);               /* read what vaudio sent (ticks) up to the end or the gap */
	printf("after 0.5 s: connection %s\n", r == 0 ? "closed by vaudio" : "still open");
	if (mode == 8) printf("ring: xrun=%u run=%u\n", (unsigned)atomic_load(&ring->xrun), (unsigned)atomic_load(&ring->run));
	return 0;
}
