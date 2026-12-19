/* The Screen Recorder's sound, see rec_sound.h. */
#define _GNU_SOURCE
#include "rec_sound.h"
#include "vaudio/proto.h"            /* core/vaudio/proto.h: the Makefile passes -I to its folder */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define GAP_NS 60000000LL         /* a hole longer than this (3 periods) is silence; shorter ones are the clocks drifting */

long long rs_now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static int open_monitor(struct rs *s, long long t0, int wide)
{
	memset(s, 0, sizeof *s);
	s->fd = -1;
	s->t0 = t0;
	s->wide = wide;
	const char *path = getenv("VAUDIO_SOCKET");
	if (!path || !*path) path = VA_SOCKET;
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd < 0) return -errno;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { int e = errno; close(fd); return -e; }
	struct va_msg m = { wide ? VA_HELLO_MONITOR32 : VA_HELLO_MONITOR, VA_VERSION, RS_RATE };          /* a ring of one second */
	if (send(fd, &m, sizeof m, MSG_NOSIGNAL) != (ssize_t)sizeof m) { int e = errno; close(fd); return -e; }
	char ctl[CMSG_SPACE(sizeof(int))] = { 0 };
	struct iovec iov = { &m, sizeof m };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = ctl, .msg_controllen = sizeof ctl };
	ssize_t r;
	do r = recvmsg(fd, &mh, MSG_CMSG_CLOEXEC); while (r < 0 && errno == EINTR);
	int rfd = -1;
	for (struct cmsghdr *c = r > 0 ? CMSG_FIRSTHDR(&mh) : NULL; c; c = CMSG_NXTHDR(&mh, c))
		if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) memcpy(&rfd, CMSG_DATA(c), sizeof rfd);
	if (r != (ssize_t)sizeof m || m.type != VA_OK || rfd < 0) {
		if (rfd >= 0) close(rfd);
		close(fd);
		return r != (ssize_t)sizeof m ? -EPROTO : m.type == VA_ERR ? -(int)m.a : -EPROTO;
	}
	struct stat st;
	size_t len = VA_HDR + (size_t)m.a * (wide ? VA_FRAME32 : VA_FRAME);
	if (m.a < VA_RING_MIN || m.a > VA_RING_MAX || fstat(rfd, &st) || (size_t)st.st_size < len) { close(rfd); close(fd); return -EPROTO; }
	void *map = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, rfd, 0);
	close(rfd);
	if (map == MAP_FAILED) { int e = errno; close(fd); return -e; }
	s->fd = fd;
	s->ring = map;
	s->maplen = len;
	s->frames = m.a;
	atomic_store(&s->ring->played, atomic_load(&s->ring->written));
	atomic_store(&s->ring->run, 1);
	struct va_msg k = { VA_KICK, 0, 0 };
	send(fd, &k, sizeof k, MSG_NOSIGNAL | MSG_DONTWAIT);
	return 0;
}

int rs_open(struct rs *s, long long t0) { return open_monitor(s, t0, 0); }
int rs_open32(struct rs *s, long long t0) { return open_monitor(s, t0, 1); }

static void silence(struct rs *s, uint64_t n, rs_put put, rs_put32 put32, void *ud)
{
	static const int32_t zero[2 * 1024];
	while (n) {
		uint32_t k = n > 1024 ? 1024 : (uint32_t)n;
		if (s->wide) put32(ud, zero, k);
		else put(ud, (const int16_t *)zero, k);
		s->out += k;
		n -= k;
	}
}

/* Where frame `out` belongs in time. */
static long long out_ns(const struct rs *s) { return s->t0 + (long long)(s->out * 1000000000ULL / RS_RATE); }

static int take(struct rs *s, rs_put put, rs_put32 put32, void *ud)
{
	if (s->fd < 0) return -1;
	int ended = 0;             /* drain frames already published even if the mixer disconnected */
	for (;;) {                                                           /* the ticks (and the end) */
		struct va_msg m;
		ssize_t r = recv(s->fd, &m, sizeof m, MSG_DONTWAIT);
		if (r == 0) { ended = -1; break; }
		if (r < 0) {
			if (errno == EINTR) continue;
			if (errno == EAGAIN) break;
			ended = -1;
			break;
		}
	}
	atomic_store(&s->ring->tick_pending, 0);
	struct va_ring *r = s->ring;
	uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
	if (w < p || w - p > s->frames) return -1;                          /* nonsense: treat as gone */
	if (atomic_exchange(&r->xrun, 0)) s->lost = 1;
	if (w == p) return ended;
	/* the time of frame p, from the latest stamp (the frames between are one run, back to back) */
	uint64_t sp = atomic_load(&r->stamp_pos);
	long long sn = atomic_load(&r->stamp_ns);
	long long at = sn - (long long)(((int64_t)sp - (int64_t)p) * 1000000000LL / RS_RATE);
	long long hole = at - out_ns(s);
	if (sn > 0 && hole > GAP_NS) silence(s, (uint64_t)(hole * RS_RATE / 1000000000LL), put, put32, ud);
	const void *d = (const char *)r + VA_HDR;
	while (p < w) {
		uint32_t pos = (uint32_t)(p % s->frames);
		uint32_t n = s->frames - pos;
		if (n > w - p) n = (uint32_t)(w - p);
		if (s->wide) {
			const int32_t *samples = (const int32_t *)d + 2 * (size_t)pos;
			for (uint32_t i = 0; i < 2 * n; i++)
				if (samples[i]) { s->last_signal_ns = rs_now_ns(); break; }
			put32(ud, samples, n);
		} else {
			const int16_t *samples = (const int16_t *)d + 2 * (size_t)pos;
			for (uint32_t i = 0; i < 2 * n; i++)
				if (samples[i]) { s->last_signal_ns = rs_now_ns(); break; }
			put(ud, samples, n);
		}
		s->out += n;
		p += n;
	}
	atomic_store(&r->played, w);
	return ended;
}

int rs_take(struct rs *s, rs_put put, void *ud) { return take(s, put, NULL, ud); }
int rs_take32(struct rs *s, rs_put32 put, void *ud) { return take(s, NULL, put, ud); }

static void pad_to(struct rs *s, long long until, rs_put put, rs_put32 put32, void *ud)
{
	long long hole = until - out_ns(s);
	if (hole > GAP_NS) silence(s, (uint64_t)(hole * RS_RATE / 1000000000LL), put, put32, ud);
}

void rs_pad_to(struct rs *s, long long until, rs_put put, void *ud) { pad_to(s, until, put, NULL, ud); }
void rs_pad_to32(struct rs *s, long long until, rs_put32 put, void *ud) { pad_to(s, until, NULL, put, ud); }

void rs_close(struct rs *s)
{
	if (s->ring) { atomic_store(&s->ring->run, 0); munmap(s->ring, s->maplen); }
	if (s->fd >= 0) close(s->fd);
	s->ring = NULL;
	s->fd = -1;
}

/* ---- WAV ----------------------------------------------------------------------------------------------------------- */

static void le16(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void le32(unsigned char *p, uint32_t v) { le16(p, v); le16(p + 2, v >> 16); }
static void le64(unsigned char *p, uint64_t v) { le32(p, (uint32_t)v); le32(p + 4, (uint32_t)(v >> 32)); }

/* RIFF(12) JUNK(8 + 28) fmt(8 + 16) data(8): the sound starts at byte 80. */
#define WAV_HEAD 80

static int write_all(int fd, const void *buf, size_t n)
{
	const char *p = buf;
	while (n) {
		ssize_t r = write(fd, p, n);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return r < 0 ? -errno : -EIO;
		p += r;
		n -= (size_t)r;
	}
	return 0;
}

static void head(unsigned char *h, uint64_t bytes, unsigned bits)
{
	unsigned frame = RS_CHANNELS * bits / 8;
	int big = bytes + WAV_HEAD - 8 > 0xffffffffULL;
	memcpy(h, big ? "RF64" : "RIFF", 4);
	le32(h + 4, big ? 0xffffffffu : (uint32_t)(bytes + WAV_HEAD - 8));
	memcpy(h + 8, "WAVE", 4);
	memcpy(h + 12, big ? "ds64" : "JUNK", 4);
	le32(h + 16, 28);
	memset(h + 20, 0, 28);
	if (big) { le64(h + 20, bytes + WAV_HEAD - 8); le64(h + 28, bytes); le64(h + 36, bytes / frame); }
	memcpy(h + 48, "fmt ", 4);
	le32(h + 52, 16);
	le16(h + 56, 1);                                  /* PCM */
	le16(h + 58, RS_CHANNELS);
	le32(h + 60, RS_RATE);
	le32(h + 64, RS_RATE * frame);
	le16(h + 68, frame);
	le16(h + 70, bits);
	memcpy(h + 72, "data", 4);
	le32(h + 76, big ? 0xffffffffu : (uint32_t)bytes);
}

int wav_begin_bits(struct wav *w, int fd, unsigned bits)
{
	if (bits != 16 && bits != 24 && bits != 32) return -EINVAL;
	memset(w, 0, sizeof *w);
	w->fd = fd;
	w->bits = bits;
	unsigned char h[WAV_HEAD];
	head(h, 0, bits);
	return write_all(fd, h, sizeof h);
}

int wav_begin(struct wav *w, int fd) { return wav_begin_bits(w, fd, 16); }

static void wav_flush(struct wav *w)
{
	if (w->used && !w->err) { int e = write_all(w->fd, w->buf, w->used); if (e) w->err = -e; }
	w->used = 0;
}

static void wav_buffer(struct wav *w, const void *data, size_t len)
{
	const unsigned char *src = data;
	while (len) {
		size_t k = sizeof w->buf - w->used < len ? sizeof w->buf - w->used : len;
		memcpy(w->buf + w->used, src, k);
		w->used += k; src += k; len -= k;
		w->bytes += k;
		if (w->used == sizeof w->buf) wav_flush(w);
	}
}

void wav_put(void *ud, const int16_t *frames, uint32_t n)
{
	wav_buffer(ud, frames, (size_t)n * 4);
}

void wav_put32(void *ud, const int32_t *frames, uint32_t n)
{
	struct wav *w = ud;
	unsigned char packed[1024 * 8];
	while (n) {
		unsigned k = n < 1024 ? n : 1024;
		unsigned bytes = w->bits / 8;
		for (unsigned i = 0; i < 2 * k; i++) {
			int64_t v = frames[i];
			if (w->bits < 32) {
				unsigned shift = 32 - w->bits;
				v = (v + (1LL << (shift - 1))) >> shift;
				int64_t max = (1LL << (w->bits - 1)) - 1;
				if (v > max) v = max;
			}
			for (unsigned j = 0; j < bytes; j++) packed[i * bytes + j] = (uint32_t)v >> (8 * j);
		}
		wav_buffer(w, packed, (size_t)k * 2 * bytes);
		frames += 2 * k;
		n -= k;
	}
}

int wav_end(struct wav *w)
{
	wav_flush(w);
	unsigned char h[WAV_HEAD];
	head(h, w->bytes, w->bits);
	int e = w->err ? -w->err : 0;
	for (size_t off = 0; !e && off < sizeof h; ) {
		ssize_t n = pwrite(w->fd, h + off, sizeof h - off, (off_t)off);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) e = n < 0 ? -errno : -EIO;
		else off += (size_t)n;
	}
	if (!e && fsync(w->fd) && errno != EINVAL) e = -errno;
	if (close(w->fd) && !e) e = -errno;
	w->fd = -1;
	return e;
}

/* ---- files ----------------------------------------------------------------------------------------------------------- */

int rec_mkdirs(const char *path)
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s", path);
	for (char *c = p + 1; *c; c++) {
		if (*c != '/') continue;
		*c = 0;
		if (mkdir(p, 0755) && errno != EEXIST) return -1;
		*c = '/';
	}
	return mkdir(p, 0755) && errno != EEXIST ? -1 : 0;
}

int rec_new_file(const char *dir, const char *prefix, const char *ext, char *name, size_t namelen)
{
	if (rec_mkdirs(dir)) return -1;
	int max = 0;
	size_t pl = strlen(prefix);
	DIR *d = opendir(dir);
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (strncmp(e->d_name, prefix, pl) || e->d_name[pl] != ' ') continue;
			char *end;
			long num = strtol(e->d_name + pl + 1, &end, 10);
			if (end != e->d_name + pl + 1 && *end == '.' && !strcmp(end + 1, ext) && num > max && num < 100000000) max = (int)num;
		}
		closedir(d);
	}
	for (int num = max + 1; num < max + 1000; num++) {
		char path[PATH_MAX];
		snprintf(name, namelen, "%s %d.%s", prefix, num, ext);
		snprintf(path, sizeof path, "%.4000s/%.60s", dir, name);
		int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		if (fd >= 0) return fd;
		if (errno != EEXIST) return -1;
	}
	errno = EEXIST;
	return -1;
}
