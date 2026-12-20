/* The ALSA plug-in that brings an app's sound to vaudio (libasound_module_pcm_voidix.so, loaded by alsa-lib in the app).
   /usr/etc/asound.conf makes it the default sound device, wrapped in alsa-lib's "plug" so that any sample format, rate
   or channel count the app likes is converted to stereo at 48000 Hz. Playback uses 32-bit rings and capture uses 16-bit rings.

   The plug-in connects to vaudio (/run/vaudio/sock; vinit starts vaudio when the first connection arrives), receives a
   ring of shared memory (proto.h), copies the app's frames into it and reports the position vaudio has reached.
   Recording works the same way the other way round: the ring is filled by vaudio with the microphone's
   frames and the plug-in hands them to the app. vaudio refuses the connection unless the app has microphone access and the microphone
   is on (snd_pcm_open fails with EACCES or ENODEV), and ends the recording when the microphone is switched off (the next
   read fails with EPIPE and snd_pcm_prepare with ENODEV: the app has to open the device again). Recording is offered with
   read/write access only (no mmap). Set VAUDIO_SOCKET to use another socket (tests). */
#define _GNU_SOURCE
#include "proto.h"
#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

struct vp {
	snd_pcm_ioplug_t io;
	int capture;                      /* 1 = recording */
	int sock;                         /* connection to vaudio */
	int ev;                           /* eventfd: readable while the stream is not running, so that polling never sleeps then */
	struct va_ring *ring;
	size_t maplen;
	uint32_t frames;                  /* the ring's size */
	uint64_t base;                    /* ring position of the last prepare: the hardware pointer is counted from there */
	snd_pcm_uframes_t avail_min;
};

static void send_simple(struct vp *vp, uint32_t type)
{
	struct va_msg m = { type, 0, 0 };
	(void)!send(vp->sock, &m, sizeof m, MSG_NOSIGNAL | MSG_DONTWAIT);
}

/* Read what vaudio has sent. Returns 1 if an acknowledgement was among it. */
static int read_messages(struct vp *vp)
{
	int ack = 0;
	for (;;) {
		struct va_msg m;
		ssize_t r = recv(vp->sock, &m, sizeof m, MSG_DONTWAIT);
		if (r != (ssize_t)sizeof m) break;
		if (m.type == VA_ACK) ack = 1;
	}
	return ack;
}

/* Make vaudio stop taking from the ring, and wait until it has (at most 1 s). */
static void stop_taking(struct vp *vp)
{
	if (!atomic_load(&vp->ring->run)) return;                      /* stopped already (it ran dry, or was never started) */
	atomic_store(&vp->ring->run, 0);
	send_simple(vp, VA_STOP);
	for (int i = 0; i < 100; i++) {
		struct pollfd p = { .fd = vp->sock, .events = POLLIN };
		if (read_messages(vp)) return;
		if (poll(&p, 1, 10) > 0 && (p.revents & (POLLHUP | POLLERR))) return;      /* vaudio is gone */
	}
}

static void signal_ev(struct vp *vp)
{
	if (vp->ev < 0) return;
	uint64_t one = 1;
	(void)!write(vp->ev, &one, sizeof one);
}

static int vp_start(snd_pcm_ioplug_t *io)
{
	struct vp *vp = io->private_data;
	uint64_t junk;
	if (vp->ev >= 0) (void)!read(vp->ev, &junk, sizeof junk);
	if (!vp->capture) atomic_store(&vp->ring->intent, 1);
	atomic_store(&vp->ring->run, 1);
	send_simple(vp, VA_KICK);
	return 0;
}

static int vp_stop(snd_pcm_ioplug_t *io)
{
	struct vp *vp = io->private_data;
	if (!vp->capture) atomic_store(&vp->ring->intent, 0);
	stop_taking(vp);
	signal_ev(vp);
	return 0;
}

static int vp_pause(snd_pcm_ioplug_t *io, int enable)
{
	return enable ? vp_stop(io) : vp_start(io);
}

static int vp_prepare(snd_pcm_ioplug_t *io)
{
	struct vp *vp = io->private_data;
	stop_taking(vp);
	uint64_t pl = atomic_load(&vp->ring->played);
	atomic_store(&vp->ring->written, pl);                           /* whatever was in the ring is dropped */
	atomic_store(&vp->ring->xrun, 0);
	vp->base = pl;
	signal_ev(vp);
	return 0;
}

static snd_pcm_sframes_t vp_pointer(snd_pcm_ioplug_t *io)
{
	struct vp *vp = io->private_data;
	if (atomic_load(&vp->ring->xrun)) return -EPIPE;
	return (snd_pcm_sframes_t)((atomic_load(&vp->ring->played) - vp->base) % io->buffer_size);
}

static snd_pcm_sframes_t vp_transfer(snd_pcm_ioplug_t *io, const snd_pcm_channel_area_t *areas, snd_pcm_uframes_t offset,
				     snd_pcm_uframes_t size)
{
	struct vp *vp = io->private_data;
	struct va_ring *r = vp->ring;
	uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
	if (w + size - p > vp->frames) return -EAGAIN;                  /* cannot happen (the buffer is never larger than the ring) */
	const char *src = (const char *)areas->addr + ((uint64_t)areas->first + (uint64_t)areas->step * offset) / 8;
	int32_t *dst = (int32_t *)((char *)r + VA_HDR);
	uint32_t pos = (uint32_t)(w % vp->frames);
	size_t first = vp->frames - pos < size ? vp->frames - pos : size;
	if (io->format == SND_PCM_FORMAT_S32_LE) {
		memcpy(dst + 2 * (size_t)pos, src, first * VA_FRAME32);
		if (size > first) memcpy(dst, src + first * VA_FRAME32, (size - first) * VA_FRAME32);
	} else {
		const int16_t *in = (const int16_t *)src;
		for (snd_pcm_uframes_t i = 0; i < size; i++) {
			size_t index = 2 * ((pos + i) % vp->frames);
			dst[index] = (int32_t)in[2 * i] * 65536;
			dst[index + 1] = (int32_t)in[2 * i + 1] * 65536;
		}
	}
	atomic_store(&r->written, w + size);
	return (snd_pcm_sframes_t)size;
}

static int vp_delay(snd_pcm_ioplug_t *io, snd_pcm_sframes_t *delayp)
{
	struct vp *vp = io->private_data;
	uint64_t w = atomic_load(&vp->ring->written), p = atomic_load(&vp->ring->played);
	*delayp = w >= p ? (snd_pcm_sframes_t)(w - p) + (atomic_load(&vp->ring->run) ? (snd_pcm_sframes_t)atomic_load(&vp->ring->latency) : 0) : 0;
	return 0;
}

/* ---- recording: vaudio writes the ring, the app reads it (`written` is vaudio's position, `played` the app's) ---- */

static int vpc_prepare(snd_pcm_ioplug_t *io)
{
	struct vp *vp = io->private_data;
	stop_taking(vp);
	if (atomic_load(&vp->ring->gone)) return -ENODEV;               /* the microphone was switched off: open the device again */
	uint64_t w = atomic_load(&vp->ring->written);
	atomic_store(&vp->ring->played, w);                              /* whatever was recorded before is dropped */
	atomic_store(&vp->ring->xrun, 0);
	vp->base = w;
	return 0;
}

static snd_pcm_sframes_t vpc_pointer(snd_pcm_ioplug_t *io)
{
	struct vp *vp = io->private_data;
	if (atomic_load(&vp->ring->gone)) return -ENODEV;
	if (atomic_load(&vp->ring->xrun)) return -EPIPE;
	return (snd_pcm_sframes_t)((atomic_load(&vp->ring->written) - vp->base) % io->buffer_size);
}

static snd_pcm_sframes_t vpc_transfer(snd_pcm_ioplug_t *io, const snd_pcm_channel_area_t *areas, snd_pcm_uframes_t offset,
				      snd_pcm_uframes_t size)
{
	struct vp *vp = io->private_data;
	struct va_ring *r = vp->ring;
	uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
	if (atomic_load(&r->gone)) return -ENODEV;
	if (w < p || w - p < size) return -EAGAIN;
	char *dst = (char *)areas->addr + ((uint64_t)areas->first + (uint64_t)areas->step * offset) / 8;
	const char *src = (const char *)r + VA_HDR;
	uint32_t pos = (uint32_t)(p % vp->frames);
	size_t first = vp->frames - pos < size ? vp->frames - pos : size;
	memcpy(dst, src + (size_t)pos * VA_FRAME, first * VA_FRAME);
	if (size > first) memcpy(dst + first * VA_FRAME, src, (size - first) * VA_FRAME);
	atomic_store(&r->played, p + size);
	return (snd_pcm_sframes_t)size;
}

static int vpc_delay(snd_pcm_ioplug_t *io, snd_pcm_sframes_t *delayp)
{
	struct vp *vp = io->private_data;
	uint64_t w = atomic_load(&vp->ring->written), p = atomic_load(&vp->ring->played);
	*delayp = w >= p ? (snd_pcm_sframes_t)(w - p) : 0;
	return 0;
}

static int vpc_pcount(snd_pcm_ioplug_t *io)
{
	(void)io;
	return 1;
}

static int vpc_pdesc(snd_pcm_ioplug_t *io, struct pollfd *pfd, unsigned int space)
{
	struct vp *vp = io->private_data;
	if (space < 1) return -EINVAL;
	pfd[0] = (struct pollfd){ .fd = vp->sock, .events = POLLIN };
	return 1;
}

static int vpc_prevents(snd_pcm_ioplug_t *io, struct pollfd *pfd, unsigned int nfds, unsigned short *revents)
{
	struct vp *vp = io->private_data;
	(void)pfd;
	(void)nfds;
	read_messages(vp);
	atomic_store(&vp->ring->tick_pending, 0);
	uint64_t w = atomic_load(&vp->ring->written), p = atomic_load(&vp->ring->played);
	*revents = (atomic_load(&vp->ring->xrun) || atomic_load(&vp->ring->gone) || (w >= p && w - p >= vp->avail_min)) ? POLLIN : 0;
	return 0;
}

static int vp_hw_params(snd_pcm_ioplug_t *io, snd_pcm_hw_params_t *params)
{
	struct vp *vp = io->private_data;
	(void)params;
	if (io->buffer_size > vp->frames) return -EINVAL;
	vp->avail_min = io->period_size;
	if (vp->capture) atomic_store(&vp->ring->window, (uint32_t)io->buffer_size);   /* vaudio gets no further ahead than this */
	return 0;
}

static int vp_sw_params(snd_pcm_ioplug_t *io, snd_pcm_sw_params_t *params)
{
	struct vp *vp = io->private_data;
	snd_pcm_sw_params_get_avail_min(params, &vp->avail_min);
	return 0;
}

static int vp_pcount(snd_pcm_ioplug_t *io)
{
	(void)io;
	return 2;
}

static int vp_pdesc(snd_pcm_ioplug_t *io, struct pollfd *pfd, unsigned int space)
{
	struct vp *vp = io->private_data;
	if (space < 2) return -EINVAL;
	pfd[0] = (struct pollfd){ .fd = vp->sock, .events = POLLIN };
	pfd[1] = (struct pollfd){ .fd = vp->ev, .events = POLLIN };
	return 2;
}

static int vp_prevents(snd_pcm_ioplug_t *io, struct pollfd *pfd, unsigned int nfds, unsigned short *revents)
{
	struct vp *vp = io->private_data;
	(void)pfd;
	(void)nfds;
	read_messages(vp);
	atomic_store(&vp->ring->tick_pending, 0);                      /* vaudio may send the next tick now */
	uint64_t used = atomic_load(&vp->ring->written) - atomic_load(&vp->ring->played);
	snd_pcm_uframes_t avail = io->buffer_size > used ? io->buffer_size - (snd_pcm_uframes_t)used : 0;
	*revents = (atomic_load(&vp->ring->xrun) || avail >= vp->avail_min) ? POLLOUT : 0;
	return 0;
}

static int vp_close(snd_pcm_ioplug_t *io)
{
	struct vp *vp = io->private_data;
	close(vp->sock);
	if (vp->ev >= 0) close(vp->ev);
	if (vp->ring) munmap(vp->ring, vp->maplen);
	free(vp);
	return 0;
}

static const snd_pcm_ioplug_callback_t ops = {
	.start = vp_start, .stop = vp_stop, .pause = vp_pause, .pointer = vp_pointer, .transfer = vp_transfer, .close = vp_close,
	.hw_params = vp_hw_params, .sw_params = vp_sw_params, .prepare = vp_prepare, .delay = vp_delay,
	.poll_descriptors_count = vp_pcount, .poll_descriptors = vp_pdesc, .poll_revents = vp_prevents,
};

static const snd_pcm_ioplug_callback_t ops_capture = {
	.start = vp_start, .stop = vp_stop, .pointer = vpc_pointer, .transfer = vpc_transfer, .close = vp_close,
	.hw_params = vp_hw_params, .sw_params = vp_sw_params, .prepare = vpc_prepare, .delay = vpc_delay,
	.poll_descriptors_count = vpc_pcount, .poll_descriptors = vpc_pdesc, .poll_revents = vpc_prevents,
};

/* Connect to vaudio and get the ring (vinit may need a moment to start vaudio: wait up to 5 s). */
static int connect_server(struct vp *vp, int capture)
{
	const char *path = getenv("VAUDIO_SOCKET");
	if (!path || !*path) path = VA_SOCKET;
	int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (s < 0) return -errno;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	struct va_msg m = { capture==2 ? VA_HELLO_GUITAR : capture ? VA_HELLO_CAPTURE : VA_HELLO_PLAYBACK32, VA_VERSION, VA_RING_FRAMES };
	if (connect(s, (struct sockaddr *)&a, sizeof a) || send(s, &m, sizeof m, MSG_NOSIGNAL) != (ssize_t)sizeof m) {
		int e = errno;
		close(s);
		return -e;
	}
	struct pollfd p = { .fd = s, .events = POLLIN };
	if (poll(&p, 1, 5000) <= 0) { close(s); return -ETIMEDOUT; }
	char ctl[CMSG_SPACE(sizeof(int))] = { 0 };
	struct iovec iov = { &m, sizeof m };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = ctl, .msg_controllen = sizeof ctl };
	ssize_t r = recvmsg(s, &mh, MSG_CMSG_CLOEXEC);
	int fd = -1;
	for (struct cmsghdr *c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c))
		if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) memcpy(&fd, CMSG_DATA(c), sizeof fd);
	if (r != (ssize_t)sizeof m || m.type != VA_OK || fd < 0) {
		int e = r == (ssize_t)sizeof m && m.type == VA_ERR ? (int)m.a : EIO;
		if (fd >= 0) close(fd);
		close(s);
		return -e;
	}
	size_t len = VA_HDR + (size_t)m.a * (capture ? VA_FRAME : VA_FRAME32);
	void *map = m.a >= VA_RING_MIN && m.a <= VA_RING_MAX ? mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
	close(fd);
	if (map == MAP_FAILED || ((struct va_ring *)map)->magic != VA_MAGIC) {
		if (map != MAP_FAILED) munmap(map, len);
		close(s);
		return -EIO;
	}
	vp->sock = s;
	vp->ring = map;
	vp->maplen = len;
	vp->frames = m.a;
	return 0;
}

SND_PCM_PLUGIN_DEFINE_FUNC(voidix)
{
	(void)root;
	(void)mode;
	long guitar=0;
	snd_config_iterator_t i, next;
	snd_config_for_each(i, next, conf) {
		snd_config_t *n = snd_config_iterator_entry(i);
		const char *id;
		if (snd_config_get_id(n, &id) < 0) continue;
		if (!strcmp(id, "comment") || !strcmp(id, "type") || !strcmp(id, "hint")) continue;
		if (!strcmp(id,"guitar") && !snd_config_get_integer(n,&guitar) && guitar==1) continue;
		SNDERR("Unknown field %s", id);
		return -EINVAL;
	}
	int capture = stream == SND_PCM_STREAM_CAPTURE;
	if (guitar && !capture) return -EINVAL;
	struct vp *vp = calloc(1, sizeof *vp);
	if (!vp) return -ENOMEM;
	vp->capture = capture;
	vp->sock = -1;
	vp->ev = capture ? -1 : eventfd(1, EFD_CLOEXEC | EFD_NONBLOCK);  /* playing: starts readable (not running) */
	int err = !capture && vp->ev < 0 ? -errno : connect_server(vp, guitar ? 2 : capture);
	if (err < 0) {
		if (vp->ev >= 0) close(vp->ev);
		free(vp);
		return err;
	}
	vp->io.version = SND_PCM_IOPLUG_VERSION;
	vp->io.name = "Voidix sound";
	vp->io.poll_fd = vp->sock;
	vp->io.poll_events = POLLIN;
	vp->io.mmap_rw = 0;
	vp->io.callback = capture ? &ops_capture : &ops;
	vp->io.private_data = vp;
	err = snd_pcm_ioplug_create(&vp->io, name, stream, mode);
	if (err < 0) {
		close(vp->sock);
		if (vp->ev >= 0) close(vp->ev);
		munmap(vp->ring, vp->maplen);
		free(vp);
		return err;
	}
	static const unsigned access_list[] = { SND_PCM_ACCESS_MMAP_INTERLEAVED, SND_PCM_ACCESS_RW_INTERLEAVED };
	static const unsigned access_rec[] = { SND_PCM_ACCESS_RW_INTERLEAVED };
	static const unsigned format_list[] = { SND_PCM_FORMAT_S16_LE, SND_PCM_FORMAT_S32_LE };
	if ((err = snd_pcm_ioplug_set_param_list(&vp->io, SND_PCM_IOPLUG_HW_ACCESS, capture ? 1 : 2, capture ? access_rec : access_list)) < 0 ||
	    (err = snd_pcm_ioplug_set_param_list(&vp->io, SND_PCM_IOPLUG_HW_FORMAT, capture ? 1 : 2, format_list)) < 0 ||
	    (err = snd_pcm_ioplug_set_param_minmax(&vp->io, SND_PCM_IOPLUG_HW_CHANNELS, VA_CHANNELS, VA_CHANNELS)) < 0 ||
	    (err = snd_pcm_ioplug_set_param_minmax(&vp->io, SND_PCM_IOPLUG_HW_RATE, VA_RATE, VA_RATE)) < 0 ||
	    (err = snd_pcm_ioplug_set_param_minmax(&vp->io, SND_PCM_IOPLUG_HW_PERIOD_BYTES, 128 * VA_FRAME, 8192 * (capture ? VA_FRAME : VA_FRAME32))) < 0 ||
	    (err = snd_pcm_ioplug_set_param_minmax(&vp->io, SND_PCM_IOPLUG_HW_BUFFER_BYTES, 512 * VA_FRAME, vp->frames * (capture ? VA_FRAME : VA_FRAME32))) < 0 ||
	    (err = snd_pcm_ioplug_set_param_minmax(&vp->io, SND_PCM_IOPLUG_HW_PERIODS, 2, 64)) < 0) {
		snd_pcm_ioplug_delete(&vp->io);                             /* closes everything through vp_close */
		return err;
	}
	*pcmp = vp->io.pcm;
	return 0;
}
SND_PCM_PLUGIN_SYMBOL(voidix);
