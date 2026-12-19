/* capture.c: screen pictures for the Snipping app. Only the compositor captures
   the screen: the Snipping app asks for a picture over the private protocol voidix-capture-v1, and no other program can.

   - bind: only the Snipping app (user root, control group apps/snipping); everybody else gets the error not_allowed. One
     program at a time.
   - screen / frozen: a picture of the whole screen in a memory file (B, G, R, X), made without the windows of the asking program
     and without the pointer. "frozen" is the picture taken the moment Windows + Shift + S was pressed, kept for ten seconds.
   - set_clipboard: a PNG goes on the clipboard (held by the compositor, so the app may quit at once).
   - flash: a brief flash on the captured area (anim.c).
   - record (version 2): a screen recording. The app gives GPU buffers made by its video encoder; the GPU side (main.c,
     srv_recorder) draws the screen into a free one when the screen changed (a picture was shown, or the pointer moved),
     at most once a refresh, and the app hears `frame` when the GPU is done (a fence watched in the event loop, so the
     compositor never waits for it). Nothing runs while nothing changes.
   - Windows + Shift + S (capture_hotkey, called from wm.c): takes the frozen picture, then tells the Snipping app to choose an
     area, starting the app through vinit's launch socket when it is not running. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_PNG (64u << 20)
#define LAUNCH_APP "snipping"
#define LAUNCH_WAIT_MS 8000                 /* the app was started by the key: its bind means "area" for this long */
#define LAUNCH_AGAIN_MS 5000                /* the key does not start the app a second time within this time */

static int s_diff(uint32_t a, uint32_t b) { return (int32_t)(a - b); }   /* a - b, for milliseconds that wrap */

/* ---- who may use it ---------------------------------------------------------------------------------------------------- */

static int default_allow(struct wl_client *c)
{
	pid_t pid;
	uid_t uid;
	gid_t gid;
	wl_client_get_credentials(c, &pid, &uid, &gid);
	if (uid != 0) return 0;
	char id[64];
	if (apps_client_id(c, id, sizeof id) != 0) return 0;
	return !strcmp(id, LAUNCH_APP);
}

void srv_set_capture_policy(struct srv *s, int (*allow)(struct wl_client *c)) { s->cap.allow = allow; }
void srv_set_grabber(struct srv *s, srv_grab_fn fn, void *ctx) { s->cap.grab = fn; s->cap.grab_ctx = ctx; }
void srv_set_launch_socket(struct srv *s, const char *path)
{
	snprintf(s->cap.launch_path, sizeof s->cap.launch_path, "%s", path ? path : "");
}

/* ---- pictures ---------------------------------------------------------------------------------------------------------- */

/* A memory file with a picture of the screen (without the windows of `skip`); -1 if it cannot be made. */
static int take_picture(struct srv *s, struct wl_client *skip, unsigned *w, unsigned *h, unsigned *stride)
{
	struct capture *c = &s->cap;
	if (!c->grab) return -1;
	int pw = s->out.width, ph = s->out.height;
	if (pw < 1 || ph < 1 || pw > 16384 || ph > 16384) return -1;
	size_t bytes = (size_t)pw * (size_t)ph * 4;
	int fd = memfd_create("voidix-screen", MFD_CLOEXEC);
	if (fd < 0) return -1;
	if (ftruncate(fd, (off_t)bytes) < 0) { close(fd); return -1; }
	void *m = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED) { close(fd); return -1; }
	int r = c->grab(c->grab_ctx, skip, (uint32_t *)m, pw, ph);
	munmap(m, bytes);
	if (r != 0) { close(fd); return -1; }
	*w = (unsigned)pw; *h = (unsigned)ph; *stride = (unsigned)pw * 4;
	return fd;
}

static void drop_frozen(struct capture *c)
{
	if (c->frozen_fd >= 0) close(c->frozen_fd);
	c->frozen_fd = -1;
}

static void frame_destroy_req(struct wl_client *client, struct wl_resource *res) { (void)client; wl_resource_destroy(res); }
static const struct voidix_capture_frame_interface frame_impl = { frame_destroy_req };

static struct wl_resource *frame_new(struct wl_client *client, struct wl_resource *cap, uint32_t id)
{
	struct wl_resource *f = wl_resource_create(client, &voidix_capture_frame_interface, wl_resource_get_version(cap), id);
	if (!f) { wl_resource_post_no_memory(cap); return NULL; }
	wl_resource_set_implementation(f, &frame_impl, NULL, NULL);
	return f;
}

static void req_screen(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct srv *s = wl_resource_get_user_data(res);
	struct wl_resource *f = frame_new(client, res, id);
	if (!f) return;
	unsigned w, h, stride;
	int fd = take_picture(s, client, &w, &h, &stride);
	if (fd < 0) { voidix_capture_frame_send_failed(f, "the screen cannot be captured"); return; }
	voidix_capture_frame_send_ready(f, fd, w, h, stride, (unsigned)s->out.scale);
	close(fd);                                       /* libwayland keeps its own copy of the descriptor in the message */
}

static void req_frozen(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct srv *s = wl_resource_get_user_data(res);
	struct capture *c = &s->cap;
	struct wl_resource *f = frame_new(client, res, id);
	if (!f) return;
	if (c->frozen_fd < 0) { voidix_capture_frame_send_failed(f, "no picture was taken by the key combination"); return; }
	voidix_capture_frame_send_ready(f, c->frozen_fd, c->fw, c->fh, c->fw * 4, (unsigned)s->out.scale);
	drop_frozen(c);                                  /* handed over once */
}

static void req_set_clipboard(struct wl_client *client, struct wl_resource *res, int32_t fd, uint32_t size)
{
	(void)client;
	struct srv *s = wl_resource_get_user_data(res);
	unsigned char *buf = NULL;
	struct stat st;
	const char *bad = NULL;
	if (size < 8 || size > MAX_PNG) bad = "the picture is empty or too big";
	else if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || (uint64_t)st.st_size < size) bad = "the file does not hold the picture";
	else if (!(buf = malloc(size))) bad = "out of memory";
	else {
		size_t got = 0;
		while (got < size) {
			ssize_t r = pread(fd, buf + got, size - got, (off_t)got);
			if (r <= 0) break;
			got += (size_t)r;
		}
		if (got != size) bad = "the file cannot be read";
		else if (memcmp(buf, "\x89PNG\r\n\x1a\n", 8)) bad = "that is not a PNG picture";
	}
	close(fd);
	if (bad) {
		free(buf);
		wl_resource_post_error(res, VOIDIX_CAPTURE_ERROR_BAD_PICTURE, "%s", bad);
		return;
	}
	if (seat_set_png(s, buf, size) != 0) fprintf(stderr, "vcomp: the screenshot could not be put on the clipboard\n");
	free(buf);
}

static void req_flash(struct wl_client *client, struct wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)client;
	struct srv *s = wl_resource_get_user_data(res);
	flash_start(s, (struct rect){ x, y, w, h });
}

static void req_destroy(struct wl_client *client, struct wl_resource *res) { (void)client; wl_resource_destroy(res); }

/* ---- recordings ------------------------------------------------------------------------------------------------------ */

void srv_set_recorder(struct srv *s, const struct srv_recorder *ops, void *ctx)
{
	s->cap.rec_set = ops != NULL;
	if (ops) s->cap.rec_ops = *ops;
	s->cap.rec_ctx = ctx;
}

static uint64_t mono_us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static void rec_unwatch(struct rec_buf *b)
{
	if (b->src) wl_event_source_remove(b->src);
	b->src = NULL;
	if (b->fence >= 0) close(b->fence);
	b->fence = -1;
}

/* The recording ends on this side: the buffers go back, the app hears why (unless its object is gone). */
static void rec_stop(struct recording *r, const char *why)
{
	if (r->stopped) return;
	r->stopped = 1;
	struct capture *c = &r->s->cap;
	for (int i = 0; i < r->nbuf; i++) {
		rec_unwatch(&r->b[i]);
		if (r->b[i].h && c->rec_set) c->rec_ops.drop(c->rec_ctx, r->b[i].h);
		r->b[i].h = NULL;
		r->b[i].state = REC_FREE;
	}
	if (c->rec == r) {
		c->rec = NULL;
		if (log_allowed()) fprintf(stderr, "vcomp: screen recording ended after %lu pictures (%s)\n", r->frames, why);
	}
	if (r->res) { voidix_capture_recording_send_stopped(r->res, why); srv_flush(r->s); }
}

static void rec_deliver(struct recording *r, int i)
{
	struct rec_buf *b = &r->b[i];
	rec_unwatch(b);
	b->state = REC_APP;
	r->frames++;
	voidix_capture_recording_send_frame(r->res, (uint32_t)i, (uint32_t)(b->t_us >> 32), (uint32_t)b->t_us);
	srv_flush(r->s);
}

static int rec_fence_done(int fd, uint32_t mask, void *data)
{
	(void)mask;
	struct recording *r = data;
	for (int i = 0; i < r->nbuf; i++)
		if (r->b[i].state == REC_DRAWING && r->b[i].fence == fd) { rec_deliver(r, i); break; }
	return 0;
}

static int rec_free_buffer(const struct recording *r)
{
	for (int i = 0; i < r->nbuf; i++) if (r->b[i].state == REC_FREE) return i;
	return -1;
}

/* How long until the next picture may be taken (0: now), -1 if none is wanted or no buffer is free. */
static long rec_wait_us(const struct recording *r, uint64_t now)
{
	const struct capture *c = &r->s->cap;
	if (r->stopped || !r->dirty || rec_free_buffer(r) < 0) return -1;
	if (!r->last_us) return 0;
	uint64_t per = (uint64_t)c->rec_ops.period_us(c->rec_ctx);
	uint64_t due = r->last_us + (per > 500 ? per - 500 : 0);      /* (half a millisecond early is in time) */
	return now >= due ? 0 : (long)(due - now);
}

static void rec_draw(struct recording *r)
{
	struct capture *c = &r->s->cap;
	uint64_t now = mono_us();
	if (rec_wait_us(r, now) != 0) return;
	int w, h, mhz;
	c->rec_ops.size(c->rec_ctx, &w, &h, &mhz);
	if (w != r->w || h != r->h) { rec_stop(r, "the screen changed size"); return; }
	int i = rec_free_buffer(r);
	struct rec_buf *b = &r->b[i];
	int f = c->rec_ops.render(c->rec_ctx, b->h, wl_resource_get_client(r->res), r->pointer);
	if (f == -2) { rec_stop(r, "the screen cannot be drawn into the recording"); return; }
	r->dirty = 0;
	r->last_us = b->t_us = now;
	b->state = REC_DRAWING;
	if (f >= 0) {
		b->fence = f;
		b->src = wl_event_loop_add_fd(r->s->loop, f, WL_EVENT_READABLE, rec_fence_done, r);
		if (b->src) return;
	}
	rec_deliver(r, i);                                 /* already finished (or the fence cannot be watched) */
}

void srv_record_changed(struct srv *s, int pointer_only)
{
	struct recording *r = s->cap.rec;
	if (r && (!pointer_only || r->pointer)) r->dirty = 1;
}

static void rec_add_buffer(struct wl_client *client, struct wl_resource *res, int32_t fd, uint32_t stride, uint32_t offset,
                           uint32_t mod_hi, uint32_t mod_lo)
{
	(void)client;
	struct recording *r = wl_resource_get_user_data(res);
	struct capture *c = r ? &r->s->cap : NULL;
	if (!r || r->stopped) { close(fd); return; }
	if (r->nbuf >= REC_MAX_BUF) {
		close(fd);
		wl_resource_post_error(res, VOIDIX_CAPTURE_RECORDING_ERROR_BAD_BUFFER, "at most %d buffers", REC_MAX_BUF);
		return;
	}
	void *h = c->rec_ops.import(c->rec_ctx, fd, r->w, r->h, stride, offset, (uint64_t)mod_hi << 32 | mod_lo);
	close(fd);
	if (!h) { rec_stop(r, "the GPU cannot draw into the recording's buffers"); return; }
	struct rec_buf *b = &r->b[r->nbuf++];
	b->h = h;
	b->state = REC_FREE;
	b->fence = -1;
	r->dirty = 1;                                       /* the first picture at once */
}

static void rec_release(struct wl_client *client, struct wl_resource *res, uint32_t index)
{
	(void)client;
	struct recording *r = wl_resource_get_user_data(res);
	if (!r || r->stopped) return;
	if (index >= (uint32_t)r->nbuf || r->b[index].state != REC_APP) {
		wl_resource_post_error(res, VOIDIX_CAPTURE_RECORDING_ERROR_BAD_INDEX, "buffer %u is not the program's", index);
		return;
	}
	r->b[index].state = REC_FREE;                       /* (a change waiting for it is drawn in the next round: capture_tick) */
}

static const struct voidix_capture_recording_interface rec_impl = { .destroy = req_destroy, .add_buffer = rec_add_buffer, .release = rec_release };

static void rec_resource_destroy(struct wl_resource *res)
{
	struct recording *r = wl_resource_get_user_data(res);
	if (!r) return;
	r->res = NULL;
	rec_stop(r, "the program ended it");
	free(r);
}

static void req_record(struct wl_client *client, struct wl_resource *res, uint32_t id, uint32_t pointer)
{
	struct srv *s = wl_resource_get_user_data(res);
	struct capture *c = &s->cap;
	struct wl_resource *rr = wl_resource_create(client, &voidix_capture_recording_interface, wl_resource_get_version(res), id);
	if (!rr) { wl_resource_post_no_memory(res); return; }
	struct recording *r = calloc(1, sizeof *r);
	if (!r) { wl_resource_set_implementation(rr, &rec_impl, NULL, NULL); wl_resource_post_no_memory(res); return; }
	r->res = rr;
	r->s = s;
	r->pointer = pointer != 0;
	for (int i = 0; i < REC_MAX_BUF; i++) r->b[i].fence = -1;
	wl_resource_set_implementation(rr, &rec_impl, r, rec_resource_destroy);
	if (!c->rec_set) { rec_stop(r, "screen recording does not work here"); return; }
	if (c->rec) { rec_stop(r, "another recording is going on"); return; }
	c->rec_ops.size(c->rec_ctx, &r->w, &r->h, &r->refresh_mhz);
	if (r->w < 1 || r->h < 1) { rec_stop(r, "there is no screen to record"); return; }
	c->rec = r;
	voidix_capture_recording_send_size(rr, (uint32_t)r->w, (uint32_t)r->h, (uint32_t)r->refresh_mhz);
	if (log_allowed()) fprintf(stderr, "vcomp: screen recording started (%dx%d, %d.%03d Hz%s)\n", r->w, r->h, r->refresh_mhz / 1000,
	                           r->refresh_mhz % 1000, r->pointer ? ", with the pointer" : "");
}

static const struct voidix_capture_interface cap_impl = {
	.destroy = req_destroy, .screen = req_screen, .frozen = req_frozen, .set_clipboard = req_set_clipboard, .flash = req_flash,
	.record = req_record,
};

static void cap_resource_destroy(struct wl_resource *res)
{
	struct srv *s = wl_resource_get_user_data(res);
	if (!s || s->cap.res != res) return;
	s->cap.res = NULL;
	s->cap.client = NULL;
}

static void cap_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct srv *s = data;
	struct capture *c = &s->cap;
	struct wl_resource *r = wl_resource_create(client, &voidix_capture_interface, (int)version, id);
	if (!r) { wl_client_post_no_memory(client); return; }
	int (*allow)(struct wl_client *) = c->allow ? c->allow : default_allow;
	if (!allow(client)) {
		pid_t pid;
		uid_t uid;
		gid_t gid;
		wl_client_get_credentials(client, &pid, &uid, &gid);
		if (log_allowed()) fprintf(stderr, "vcomp: process %d (user %d) asked for screen pictures: refused\n", (int)pid, (int)uid);
		wl_resource_set_implementation(r, &cap_impl, NULL, NULL);
		wl_resource_post_error(r, VOIDIX_CAPTURE_ERROR_NOT_ALLOWED, "only the Snipping app may take pictures of the screen");
		return;
	}
	if (c->res) {
		wl_resource_set_implementation(r, &cap_impl, NULL, NULL);
		wl_resource_post_error(r, VOIDIX_CAPTURE_ERROR_IN_USE, "the Snipping app is already running");
		return;
	}
	wl_resource_set_implementation(r, &cap_impl, s, cap_resource_destroy);
	c->res = r;
	c->client = client;
	uint32_t now = seat_now();
	int area = c->pending && s_diff(c->pending_until, now) > 0;
	c->pending = 0;
	c->launched = 0;                                   /* it is up: the next key press, after it quits, starts it again at once */
	voidix_capture_send_start(r, area ? VOIDIX_CAPTURE_MODE_AREA : VOIDIX_CAPTURE_MODE_WINDOW);
}

int capture_init(struct srv *s)
{
	struct capture *c = &s->cap;
	c->frozen_fd = -1;
	if (!c->launch_path[0]) snprintf(c->launch_path, sizeof c->launch_path, "/run/vinit/apps");
	c->global = wl_global_create(s->display, &voidix_capture_interface, 2, s, cap_bind);
	return c->global ? 0 : -1;
}

/* ---- starting the app -------------------------------------------------------------------------------------------------- */

/* "launch snipping" on vinit's socket. The answer ("ok" or "error ...") is read and thrown away when it comes (or after 5 s). */
struct launch_job {
	struct srv *s;
	char id[32];
	int fd;
	struct wl_event_source *src, *timer;
	int slot;
};

static void job_done(struct launch_job *j)
{
	if (j->src) wl_event_source_remove(j->src);
	if (j->timer) wl_event_source_remove(j->timer);
	if (j->fd >= 0) close(j->fd);
	if (j->s->cap.jobs[j->slot] == j) j->s->cap.jobs[j->slot] = NULL;
	free(j);
}

static int job_readable(int fd, uint32_t mask, void *data)
{
	struct launch_job *j = data;
	char buf[200];
	if (mask & WL_EVENT_READABLE) {
		ssize_t r = read(fd, buf, sizeof buf - 1);
		if (r > 0) {
			buf[r] = 0;
			if (strncmp(buf, "ok", 2)) fprintf(stderr, "vcomp: could not start the app %s: %.150s", j->id, buf);
		}
	}
	job_done(j);
	return 0;
}

static int job_timeout(void *data) { job_done(data); return 0; }

/* "launch ID" on vinit's socket, for the Snipping app (Windows+Shift+S) and Activity (Ctrl+Shift+Esc, wm.c). 0: asked. */
int srv_launch_app(struct srv *s, const char *id)
{
	struct capture *c = &s->cap;
	if (!c->launch_path[0]) return -1;                   /* starting apps is switched off (tests) */
	int slot = -1;
	for (int i = 0; i < CAP_MAX_LAUNCH; i++) if (!c->jobs[i]) { slot = i; break; }
	if (slot < 0) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(c->launch_path) >= sizeof a.sun_path || strlen(id) >= sizeof ((struct launch_job *)0)->id) return -1;
	strcpy(a.sun_path, c->launch_path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	char msg[64];
	int len = snprintf(msg, sizeof msg, "launch %s\n", id);
	if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0 || send(fd, msg, (size_t)len, MSG_NOSIGNAL | MSG_DONTWAIT) != len) {
		fprintf(stderr, "vcomp: cannot start the app %s: %s\n", id, strerror(errno));
		close(fd);
		return -1;
	}
	struct launch_job *j = calloc(1, sizeof *j);
	if (!j) { close(fd); return -1; }
	j->s = s; j->fd = fd; j->slot = slot;
	snprintf(j->id, sizeof j->id, "%s", id);
	j->src = wl_event_loop_add_fd(s->loop, fd, WL_EVENT_READABLE, job_readable, j);
	j->timer = wl_event_loop_add_timer(s->loop, job_timeout, j);
	if (!j->src || !j->timer) { job_done(j); return -1; }
	wl_event_source_timer_update(j->timer, 5000);
	c->jobs[slot] = j;
	return 0;
}

static void launch_app(struct srv *s)
{
	struct capture *c = &s->cap;
	if (!c->launch_path[0]) return;
	if (srv_launch_app(s, LAUNCH_APP) == 0) { c->launched = 1; c->launched_at = seat_now(); }
}

/* ---- the key combination ----------------------------------------------------------------------------------------------- */

void capture_hotkey(struct srv *s)
{
	struct capture *c = &s->cap;
	if (!c->grab) return;
	uint32_t now = seat_now();
	/* The picture of the screen as it is at this moment, before anything happens to it (not the Snipping app's own windows). */
	drop_frozen(c);
	unsigned w, h, stride;
	int fd = take_picture(s, c->client, &w, &h, &stride);
	if (fd < 0) { fprintf(stderr, "vcomp: Windows + Shift + S: the screen cannot be captured\n"); return; }
	c->frozen_fd = fd; c->fw = w; c->fh = h;
	c->frozen_until = now + CAP_FROZEN_MS;
	if (c->res) {                                     /* running: tell it */
		apps_keep_awake(c->client);
		voidix_capture_send_start(c->res, VOIDIX_CAPTURE_MODE_AREA);
		srv_flush(s);
		return;
	}
	c->pending = 1;
	c->pending_until = now + LAUNCH_WAIT_MS;
	if (c->launched && s_diff(now, c->launched_at) < LAUNCH_AGAIN_MS) return;   /* it is starting: its bind will say "area" */
	launch_app(s);
}

void capture_tick(struct srv *s, uint32_t now)
{
	struct capture *c = &s->cap;
	if (c->frozen_fd >= 0 && s_diff(now, c->frozen_until) >= 0) drop_frozen(c);
	if (c->pending && s_diff(now, c->pending_until) >= 0) c->pending = 0;
	if (c->rec) rec_draw(c->rec);
}

long capture_next_ms(const struct srv *s, uint32_t now)
{
	const struct capture *c = &s->cap;
	long d = -1;
	if (c->frozen_fd >= 0) { int f = s_diff(c->frozen_until, now); d = f < 0 ? 0 : f; }
	long w = c->rec ? rec_wait_us(c->rec, mono_us()) : -1;
	if (w >= 0 && (d < 0 || (w + 999) / 1000 < d)) d = (w + 999) / 1000;
	return d;
}

void capture_finish(struct srv *s)
{
	struct capture *c = &s->cap;
	drop_frozen(c);
	if (c->rec) rec_stop(c->rec, "the compositor is ending");
	for (int i = 0; i < CAP_MAX_LAUNCH; i++) if (c->jobs[i]) job_done(c->jobs[i]);
}
