/* Test client for listening to the mix (VA_HELLO_MONITOR, 2026-12-19), speaking vaudio's protocol directly.
     mon SOCK play|play32 FILE         plays a raw file (16-bit stereo 48000) and ends when it has all been taken
     mon SOCK listen|listen32 OUT SECS   listens for SECS seconds, writes what it gets to OUT and, on stdout, one line per batch:
                                "batch POS FRAMES STAMP_POS STAMP_NS XRUN"; exit 3 if the hello was refused (errno on stdout) */
#include "../../core/vaudio/proto.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static long long now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static struct va_ring *open_ring(int s, uint32_t type, uint32_t *frames)
{
	struct va_msg m = { type, VA_VERSION, 48000 };
	send(s, &m, sizeof m, 0);
	char ctl[CMSG_SPACE(sizeof(int))];
	struct iovec iov = { &m, sizeof m };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = ctl, .msg_controllen = sizeof ctl };
	if (recvmsg(s, &mh, 0) != (ssize_t)sizeof m) return NULL;
	int fd = -1;
	for (struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c)) if (c->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(c), sizeof fd);
	if (m.type != VA_OK || fd < 0) { printf("refused errno %u\n", m.a); return NULL; }
	*frames = m.a;
	void *p = mmap(NULL, VA_HDR + (size_t)m.a * (type == VA_HELLO_PLAYBACK32 || type == VA_HELLO_MONITOR32 ? VA_FRAME32 : VA_FRAME), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	return p == MAP_FAILED ? NULL : p;
}

int main(int argc, char **argv)
{
	if (argc < 4) return 2;
	int s = socket(AF_UNIX, SOCK_SEQPACKET, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", argv[1]);
	if (connect(s, (struct sockaddr *)&a, sizeof a)) { perror("connect"); return 1; }
	uint32_t frames = 0;
	int wide = !strcmp(argv[2], "play32") || !strcmp(argv[2], "listen32");
	unsigned frame = wide ? VA_FRAME32 : VA_FRAME;
	if (!strcmp(argv[2], "play") || !strcmp(argv[2], "play32")) {
		FILE *f = fopen(argv[3], "rb");
		if (!f) return 1;
		struct va_ring *r = open_ring(s, wide ? VA_HELLO_PLAYBACK32 : VA_HELLO, &frames);
		if (!r) return 3;
		char *data = (char *)r + VA_HDR;
		atomic_store(&r->run, 1);
		struct va_msg k = { VA_KICK, 0, 0 };
		int eof = 0, kicked = 0;
		for (;;) {
			uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
			if (eof && p >= w) break;
			uint32_t room = frames - (uint32_t)(w - p);
			int32_t buf[2 * 4096];
			if (!eof && room) {
				size_t want = room > 4096 ? 4096 : room;
				size_t n = fread(buf, frame, want, f);
				if (n < want) eof = 1;
				for (size_t i = 0; i < n; i++) memcpy(data + ((w + i) % frames) * frame, (char *)buf + i * frame, frame);
				atomic_store(&r->written, w + n);
				if (!kicked++) send(s, &k, sizeof k, 0);              /* like the plug-in: vaudio looks at the ring now */
			}
			usleep(5000);
		}
		atomic_store(&r->run, 0);
		return 0;
	}
	FILE *out = fopen(argv[3], "wb");
	double secs = argc > 4 ? atof(argv[4]) : 1;
	struct va_ring *r = open_ring(s, wide ? VA_HELLO_MONITOR32 : VA_HELLO_MONITOR, &frames);
	if (!r) return 3;
	const char *data = (const char *)r + VA_HDR;
	atomic_store(&r->run, 1);
	struct va_msg k = { VA_KICK, 0, 0 };
	send(s, &k, sizeof k, 0);
	long long end = now_ns() + (long long)(secs * 1e9);
	for (;;) {
		long long left = (end - now_ns()) / 1000000;
		if (left <= 0) break;
		struct pollfd pf = { s, POLLIN, 0 };
		poll(&pf, 1, (int)left);
		if (pf.revents & POLLIN) {
			struct va_msg m;
			while (recv(s, &m, sizeof m, MSG_DONTWAIT) > 0) {}
			atomic_store(&r->tick_pending, 0);
		}
		uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
		if (w == p) continue;
		uint64_t sp = atomic_load(&r->stamp_pos);
		long long sn = atomic_load(&r->stamp_ns);
		for (uint64_t i = p; i < w; i++) fwrite(data + (i % frames) * frame, frame, 1, out);
		printf("batch %llu %llu %llu %lld %u\n", (unsigned long long)p, (unsigned long long)(w - p), (unsigned long long)sp, sn, (unsigned)atomic_load(&r->xrun));
		atomic_store(&r->played, w);
	}
	fclose(out);
	return 0;
}
