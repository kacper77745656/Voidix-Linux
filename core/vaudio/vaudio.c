/* vaudio: the sound mixer. Owns the speakers, mixes the sound of every app that plays, and goes away when nothing plays.

   Apps never open the sound card themselves (the sandbox does not even show it to them): the ALSA plug-in in their
   alsa-lib (pcm_voidix.c) connects to /run/vaudio/sock and writes its samples into a ring of shared memory (proto.h).
   vinit owns that socket and starts vaudio when the first app connects (service file `socket =`); vaudio ends by itself
   five seconds after the last app has left and the speakers have been released.

   How it runs:
   - The speakers are opened (hw:C,0 of the first sound card) only while at least one app is playing, and let go one
     second after the last one stopped (writing silence meanwhile, so a pause between two sounds does not click).
   - One period (20 ms) at a time: every playing app's next 960 frames are added together, clipped, written out.
   - An app whose ring runs dry is marked `xrun` and stopped (like a real sound card that was not fed in time).
   - /run/vaudio/playing lists the apps that are playing (the compositor does not freeze those).
   - It runs as root but gives up every capability at the start; a client can write all of its ring and all of that is
     checked before use.

   Test options: --listen PATH (make the socket itself), --sink FILE (write the mixed sound to a file at real-time speed
   instead of the sound card), --playing PATH, --device NAME, --app NAME (every client counts as this app), --idle-ms N,
   --linger-ms N. */
#define _GNU_SOURCE
#include "proto.h"
#include <alsa/asoundlib.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/capability.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_CLIENTS    32
#define MAX_PERIOD     4096
#define PERIOD         960           /* frames: 20 ms */
#define HW_BUFFER      3840          /* frames: 80 ms in the speakers' buffer */
#define GRACE_PERIODS  12            /* a started app that has not written anything yet gets this long (240 ms) */
#define HELLO_MS       5000          /* an app that connects must say hello within this time */

struct client {
	int fd;                          /* -1 = free */
	struct va_ring *ring;            /* NULL until hello */
	size_t maplen;
	uint32_t frames;
	char app[64];                    /* its name (from its control group /apps/NAME), "" if it has none */
	int fed, starved;                /* has it written anything since it started; periods waited for it */
	long long since_ms;              /* connected at */
};

static struct client cl[MAX_CLIENTS];
static const char *sink_path, *dev_override, *listen_path, *test_app, *playing_path = VA_PLAYING;
static long long idle_ms = 5000, linger_ms = 1000;
static volatile sig_atomic_t quitting;

/* the speakers (or the test file) */
static snd_pcm_t *pcm;
static int sink_fd = -1;
static long long sink_next_ns;
static unsigned hw_period = PERIOD;
static long long reopen_at, last_open_fail_log;
static int idle_periods;
static char playing_now[512];

static long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static long long now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stdout, fmt, ap);
	va_end(ap);
	fflush(stdout);
}

/* ---- the speakers ------------------------------------------------------------------------------------------------ */

static int be_is_open(void) { return sink_path ? sink_fd >= 0 : pcm != NULL; }

/* The first sound card that has a playback device 0. */
static int find_device(char *out, size_t n)
{
	if (dev_override) { snprintf(out, n, "%s", dev_override); return 0; }
	DIR *d = opendir("/dev/snd");
	int best = -1;
	struct dirent *e;
	while (d && (e = readdir(d))) {
		int c;
		char t;
		if (sscanf(e->d_name, "pcmC%dD0%c", &c, &t) == 2 && t == 'p' && (best < 0 || c < best)) best = c;
	}
	if (d) closedir(d);
	if (best < 0) return -ENODEV;
	snprintf(out, n, "hw:%d,0", best);
	return 0;
}

static int hw_open(void)
{
	char name[64];
	int e = find_device(name, sizeof name);
	if (e < 0) return e;
	snd_pcm_t *p;
	if ((e = snd_pcm_open(&p, name, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK)) < 0) return e;
	snd_pcm_hw_params_t *hw;
	snd_pcm_hw_params_alloca(&hw);
	snd_pcm_uframes_t ps = PERIOD, bs = HW_BUFFER;
	if ((e = snd_pcm_hw_params_any(p, hw)) < 0 ||
	    (e = snd_pcm_hw_params_set_access(p, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
	    (e = snd_pcm_hw_params_set_format(p, hw, SND_PCM_FORMAT_S16_LE)) < 0 ||
	    (e = snd_pcm_hw_params_set_channels(p, hw, VA_CHANNELS)) < 0 ||
	    (e = snd_pcm_hw_params_set_rate(p, hw, VA_RATE, 0)) < 0 ||
	    (e = snd_pcm_hw_params_set_period_size_near(p, hw, &ps, NULL)) < 0 ||
	    (e = snd_pcm_hw_params_set_buffer_size_near(p, hw, &bs)) < 0 ||
	    (e = snd_pcm_hw_params(p, hw)) < 0) { snd_pcm_close(p); return e; }
	if (ps == 0 || ps > MAX_PERIOD) { snd_pcm_close(p); return -EINVAL; }
	snd_pcm_sw_params_t *sw;
	snd_pcm_sw_params_alloca(&sw);
	if ((e = snd_pcm_sw_params_current(p, sw)) < 0 ||
	    (e = snd_pcm_sw_params_set_avail_min(p, sw, ps)) < 0 ||
	    (e = snd_pcm_sw_params_set_start_threshold(p, sw, ps * 2)) < 0 ||
	    (e = snd_pcm_sw_params(p, sw)) < 0) { snd_pcm_close(p); return e; }
	if ((e = snd_pcm_prepare(p)) < 0) { snd_pcm_close(p); return e; }
	pcm = p;
	hw_period = (unsigned)ps;
	say("vaudio: speakers opened (%s, period %lu frames, buffer %lu)\n", name, (unsigned long)ps, (unsigned long)bs);
	return 0;
}

static int be_open(void)
{
	if (sink_path) {
		sink_fd = open(sink_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
		if (sink_fd < 0) return -errno;
		hw_period = PERIOD;
		sink_next_ns = now_ns() - 2LL * PERIOD * 1000000000LL / VA_RATE;     /* the first three periods go out at once, like a buffer fill */
		return 0;
	}
	return hw_open();
}

static void be_close(void)
{
	if (sink_path) {
		if (sink_fd >= 0) close(sink_fd);
		sink_fd = -1;
	} else if (pcm) {
		snd_pcm_drop(pcm);
		snd_pcm_close(pcm);
		pcm = NULL;
		say("vaudio: speakers released\n");
	}
	idle_periods = 0;
}

/* 1 = a period can be written now, 0 = not yet, -1 = the speakers are gone. */
static int be_room(void)
{
	if (sink_path) return now_ns() >= sink_next_ns;
	snd_pcm_sframes_t a = snd_pcm_avail_update(pcm);
	if (a == -EPIPE) {                                  /* ran empty (we were late): start over */
		snd_pcm_prepare(pcm);
		a = snd_pcm_avail_update(pcm);
	} else if (a == -ESTRPIPE) {
		int r;
		while ((r = snd_pcm_resume(pcm)) == -EAGAIN) usleep(1000);
		if (r < 0) snd_pcm_prepare(pcm);
		a = snd_pcm_avail_update(pcm);
	}
	if (a < 0) return -1;
	return a >= (snd_pcm_sframes_t)hw_period;
}

static int be_write(const int16_t *buf)
{
	if (sink_path) {
		sink_next_ns += (long long)hw_period * 1000000000LL / VA_RATE;
		return write(sink_fd, buf, (size_t)hw_period * VA_FRAME) < 0 ? -1 : 0;
	}
	snd_pcm_sframes_t n = snd_pcm_writei(pcm, buf, hw_period);
	if (n == -EPIPE) { snd_pcm_prepare(pcm); n = snd_pcm_writei(pcm, buf, hw_period); }
	if (n == -EAGAIN) return 0;
	return n < 0 ? -1 : 0;
}

static unsigned be_latency(void)
{
	if (sink_path || !pcm) return 0;
	snd_pcm_sframes_t d = 0;
	if (snd_pcm_delay(pcm, &d) < 0 || d < 0) return 0;
	return (unsigned)d;
}

/* ---- the clients -------------------------------------------------------------------------------------------------- */

static void app_of_pid(pid_t pid, char *out, size_t n)
{
	out[0] = 0;
	char p[64], line[256];
	snprintf(p, sizeof p, "/proc/%d/cgroup", (int)pid);
	FILE *f = fopen(p, "re");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		const char *a = strstr(line, "/apps/");
		if (!a) continue;
		a += 6;
		size_t l = strcspn(a, "/\n");
		if (l && l < n) { memcpy(out, a, l); out[l] = 0; }
		break;
	}
	fclose(f);
}

static void drop_client(struct client *c)
{
	if (c->ring) munmap(c->ring, c->maplen);
	if (c->fd >= 0) close(c->fd);
	memset(c, 0, sizeof *c);
	c->fd = -1;
}

static int nclients(void)
{
	int n = 0;
	for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0) n++;
	return n;
}

static void send_msg(int fd, uint32_t type, uint32_t a, uint32_t b, int pass_fd)
{
	struct va_msg m = { type, a, b };
	struct iovec iov = { &m, sizeof m };
	char ctl[CMSG_SPACE(sizeof(int))] = { 0 };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1 };
	if (pass_fd >= 0) {
		mh.msg_control = ctl;
		mh.msg_controllen = sizeof ctl;
		struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
		cm->cmsg_level = SOL_SOCKET;
		cm->cmsg_type = SCM_RIGHTS;
		cm->cmsg_len = CMSG_LEN(sizeof(int));
		memcpy(CMSG_DATA(cm), &pass_fd, sizeof(int));
	}
	sendmsg(fd, &mh, MSG_DONTWAIT | MSG_NOSIGNAL);
}

static void tick(struct client *c)
{
	if (atomic_exchange(&c->ring->tick_pending, 1) == 0) send_msg(c->fd, VA_TICK, 0, 0, -1);
}

static void hello(struct client *c, const struct va_msg *m)
{
	if (m->a != VA_VERSION) { send_msg(c->fd, VA_ERR, EPROTO, 0, -1); return; }
	uint32_t frames = m->b < VA_RING_MIN ? VA_RING_MIN : m->b > VA_RING_MAX ? VA_RING_MAX : m->b;
	size_t len = VA_HDR + (size_t)frames * VA_FRAME;
	int mfd = memfd_create("vaudio-ring", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (mfd < 0) { send_msg(c->fd, VA_ERR, (uint32_t)errno, 0, -1); return; }
	void *map = MAP_FAILED;
	if (ftruncate(mfd, (off_t)len) == 0) map = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
	if (map == MAP_FAILED || fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) < 0) {
		uint32_t e = (uint32_t)errno;
		if (map != MAP_FAILED) munmap(map, len);
		close(mfd);
		send_msg(c->fd, VA_ERR, e, 0, -1);
		return;
	}
	c->ring = map;
	c->maplen = len;
	c->frames = frames;
	c->ring->magic = VA_MAGIC;
	c->ring->frames = frames;
	send_msg(c->fd, VA_OK, frames, hw_period, mfd);
	close(mfd);
}

/* Read what a client sent. Returns 0, or -1 if it has gone (the client is dropped). */
static void client_messages(struct client *c)
{
	for (;;) {
		struct va_msg m;
		ssize_t r = recv(c->fd, &m, sizeof m, MSG_DONTWAIT);
		if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) { drop_client(c); return; }
		if (r < 0) {
			if (errno == EINTR) continue;
			return;
		}
		if (r != sizeof m) continue;
		switch (m.type) {
		case VA_HELLO:
			if (!c->ring) hello(c, &m);
			break;
		case VA_STOP:
			if (c->ring) {
				atomic_store(&c->ring->run, 0);
				c->fed = c->starved = 0;
			}
			send_msg(c->fd, VA_ACK, 0, 0, -1);
			break;
		default:                                    /* VA_KICK: nothing to do, the loop looks at every ring anyway */
			break;
		}
	}
}

static void accept_clients(int lfd)
{
	for (;;) {
		int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
		if (fd < 0) return;
		struct client *c = NULL;
		for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd < 0) { c = &cl[i]; break; }
		if (!c) { close(fd); continue; }
		memset(c, 0, sizeof *c);
		c->fd = fd;
		c->since_ms = now_ms();
		struct ucred uc;
		socklen_t l = sizeof uc;
		if (test_app) snprintf(c->app, sizeof c->app, "%s", test_app);
		else if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &uc, &l) == 0) app_of_pid(uc.pid, c->app, sizeof c->app);
	}
}

/* ---- mixing -------------------------------------------------------------------------------------------------------- */

/* Mix the next period of every playing client into out. Returns how many clients are (still) playing. */
static int mix(int16_t *out)
{
	static int32_t acc[MAX_PERIOD * 2];
	int playing = 0;
	memset(acc, 0, (size_t)hw_period * 2 * sizeof acc[0]);
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &cl[i];
		if (c->fd < 0 || !c->ring) continue;
		struct va_ring *r = c->ring;
		if (!atomic_load(&r->run)) { c->fed = c->starved = 0; continue; }
		uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
		if (w < p || w - p > c->frames) { drop_client(c); continue; }                /* the app wrote nonsense */
		uint32_t n = w - p < hw_period ? (uint32_t)(w - p) : hw_period;
		if (n == 0) {
			if (!c->fed && ++c->starved <= GRACE_PERIODS) { playing++; continue; }
			atomic_store(&r->xrun, 1);                                               /* ran dry */
			atomic_store(&r->run, 0);
			c->fed = c->starved = 0;
			tick(c);
			continue;
		}
		c->fed = 1;
		playing++;
		const int16_t *d = (const int16_t *)((const char *)r + VA_HDR);
		for (uint32_t k = 0; k < n; k++) {
			uint64_t idx = (p + k) % c->frames;
			acc[2 * k] += d[2 * idx];
			acc[2 * k + 1] += d[2 * idx + 1];
		}
		atomic_store(&r->played, p + n);
		tick(c);
	}
	for (unsigned k = 0; k < hw_period * 2; k++) out[k] = acc[k] > 32767 ? 32767 : acc[k] < -32768 ? -32768 : (int16_t)acc[k];
	return playing;
}

static int any_running(void)
{
	for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0 && cl[i].ring && atomic_load(&cl[i].ring->run)) return 1;
	return 0;
}

/* /run/vaudio/playing: the apps that are playing, so that the compositor does not freeze them. */
static void publish_playing(int force)
{
	char text[sizeof playing_now] = "";
	size_t len = 0;
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &cl[i];
		if (c->fd < 0 || !c->ring || !c->app[0] || !atomic_load(&c->ring->run)) continue;
		char key[80];                                                 /* a name only once */
		snprintf(key, sizeof key, "%s\n", c->app);
		int dup = 0;
		for (const char *f = text; (f = strstr(f, key)); f++) if (f == text || f[-1] == '\n') { dup = 1; break; }
		if (dup) continue;
		len +=(size_t)snprintf(text + len, sizeof text - len, "%s\n", c->app);
		if (len >= sizeof text) { len = sizeof text - 1; break; }
	}
	if (!force && !strcmp(text, playing_now)) return;
	snprintf(playing_now, sizeof playing_now, "%s", text);
	char tmp[300];
	snprintf(tmp, sizeof tmp, "%s.new", playing_path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	fputs(text, f);
	if (fclose(f) == 0) rename(tmp, playing_path);
}

static void cycle(long long now)
{
	if (!be_is_open()) {
		if (!any_running() || now < reopen_at) return;
		int e = be_open();
		if (e < 0) {
			if (now - last_open_fail_log > 30000) { say("vaudio: cannot open the speakers: %s\n", snd_strerror(e)); last_open_fail_log = now; }
			reopen_at = now + 1000;
			return;
		}
		idle_periods = 0;
	}
	static int16_t buf[MAX_PERIOD * 2];
	for (int guard = 0; guard < 16; guard++) {
		int room = be_room();
		if (room < 0) { say("vaudio: the speakers stopped answering, will try again\n"); be_close(); reopen_at = now + 500; return; }
		if (!room) break;
		int playing = mix(buf);
		if (be_write(buf) < 0) { say("vaudio: cannot write to the speakers\n"); be_close(); reopen_at = now + 500; return; }
		idle_periods = playing ? 0 : idle_periods + 1;
		if ((long long)idle_periods * hw_period * 1000 / VA_RATE >= linger_ms) { be_close(); return; }
	}
	unsigned lat = be_latency();
	for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0 && cl[i].ring) atomic_store(&cl[i].ring->latency, lat);
}

/* ---- start-up ------------------------------------------------------------------------------------------------------ */

static void on_signal(int s) { (void)s; quitting = 1; }

static void drop_privileges(void)
{
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	for (int c = 0; c < 64; c++) prctl(PR_CAPBSET_DROP, c, 0, 0, 0);
	struct __user_cap_header_struct h = { .version = _LINUX_CAPABILITY_VERSION_3 };
	struct __user_cap_data_struct d[2] = { { 0 }, { 0 } };
	syscall(SYS_capset, &h, d);
}

static int make_listener(const char *path)
{
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	unlink(path);
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) || chmod(path, 0666) || listen(fd, 16)) { perror(path); return -1; }
	return fd;
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--listen") && i + 1 < argc) listen_path = argv[++i];
		else if (!strcmp(argv[i], "--sink") && i + 1 < argc) sink_path = argv[++i];
		else if (!strcmp(argv[i], "--device") && i + 1 < argc) dev_override = argv[++i];
		else if (!strcmp(argv[i], "--playing") && i + 1 < argc) playing_path = argv[++i];
		else if (!strcmp(argv[i], "--app") && i + 1 < argc) test_app = argv[++i];
		else if (!strcmp(argv[i], "--idle-ms") && i + 1 < argc) idle_ms = atoll(argv[++i]);
		else if (!strcmp(argv[i], "--linger-ms") && i + 1 < argc) linger_ms = atoll(argv[++i]);
		else { fprintf(stderr, "usage: vaudio [--listen PATH] [--sink FILE] [--device NAME] [--playing PATH] [--app NAME] [--idle-ms N] [--linger-ms N]\n"); return 2; }
	}
	for (int i = 0; i < MAX_CLIENTS; i++) cl[i].fd = -1;
	struct sigaction sa = { .sa_handler = on_signal };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	int lfd;
	if (listen_path) lfd = make_listener(listen_path);
	else {
		const char *n = getenv("LISTEN_FDS");
		lfd = n && atoi(n) == 1 ? 3 : -1;                 /* vinit hands over the listening socket as descriptor 3 */
		if (lfd < 0) fprintf(stderr, "vaudio: started without a socket (vinit starts it)\n");
	}
	if (lfd < 0) return 1;
	drop_privileges();
	publish_playing(1);
	long long idle_since = now_ms();               /* since when nothing is connected and the speakers are released; -1 = busy */

	while (!quitting) {
		struct pollfd p[1 + MAX_CLIENTS + 4];
		int who[1 + MAX_CLIENTS + 4];
		int n = 0;
		p[n] = (struct pollfd){ .fd = lfd, .events = POLLIN };
		who[n++] = -1;
		for (int i = 0; i < MAX_CLIENTS; i++)
			if (cl[i].fd >= 0) { p[n] = (struct pollfd){ .fd = cl[i].fd, .events = POLLIN }; who[n++] = i; }
		int nhw = 0;
		if (pcm) {
			nhw = snd_pcm_poll_descriptors(pcm, p + n, 4);
			if (nhw < 0) nhw = 0;
			for (int k = 0; k < nhw; k++) who[n + k] = -2;
			n += nhw;
		}
		long long now = now_ms(), to = -1;
#define WAKE(t) do { long long _t = (t); if (_t < 0) _t = 0; if (to < 0 || _t < to) to = _t; } while (0)
		if (be_is_open()) {
			if (sink_path) WAKE((sink_next_ns - now_ns()) / 1000000 + 1);
			else WAKE(200);
		} else if (any_running()) WAKE(reopen_at - now);
		else if (!nclients() && idle_since >= 0) WAKE(idle_since + idle_ms - now);
		for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0 && !cl[i].ring) WAKE(cl[i].since_ms + HELLO_MS - now);
		if (poll(p, (nfds_t)n, (int)to) < 0 && errno != EINTR) break;
		now = now_ms();

		if (p[0].revents & POLLIN) accept_clients(lfd);
		for (int k = 1; k < n; k++)
			if (who[k] >= 0 && (p[k].revents & (POLLIN | POLLHUP | POLLERR))) client_messages(&cl[who[k]]);
		for (int i = 0; i < MAX_CLIENTS; i++)
			if (cl[i].fd >= 0 && !cl[i].ring && now - cl[i].since_ms >= HELLO_MS) drop_client(&cl[i]);
		cycle(now);
		publish_playing(0);
		if (be_is_open() || nclients()) idle_since = -1;
		else if (idle_since < 0) idle_since = now;
		else if (now - idle_since >= idle_ms) break;
	}
	be_close();
	for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0) drop_client(&cl[i]);
	unlink(playing_path);
	return 0;
}
