/* vwin: see vwin.h. */
#define _GNU_SOURCE
#include "vwin.h"
#include "../vkit/vk_dmg.h"
#include "../vkit/vk_page.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "voidix-scroll-v1-client-protocol.h"
#include "pointer-gestures-unstable-v1-client-protocol.h"
#include "voidix-drop-v1-client-protocol.h"
#include "look.h"
#include <sys/inotify.h>

#define MAX_FDS 40                      /* the Terminal app watches one per tab */

struct buf {
	struct wl_buffer *b;
	void *map;
	size_t size;
	int w, h;
	int busy;
	struct vk_dmg dmg;              /* numbers for the rows and tiles of the picture last given to the compositor (vkit/vk_dmg.c) */
};

struct watch { int fd; void (*cb)(struct vwin *, int, void *); void *ud; short out; };      /* out: POLLOUT, or 0 */

struct priv {
	struct voidix_drop_v1 *drop;
	int highlight, clear_highlight, drop_empty, destination;
	uint32_t press_serial, drop_token;
	char drop_id[64];
	struct vwin *pub;
	struct wl_display *dpy;
	struct wl_registry *reg;
	struct wl_compositor *comp;
	struct wl_shm *shm;
	struct xdg_wm_base *wm;
	struct wl_seat *seat;
	struct wl_data_device_manager *ddm;
	struct zxdg_decoration_manager_v1 *dm;
	struct zxdg_toplevel_decoration_v1 *deco;
	struct wl_surface *surf;
	struct wl_callback *frame;
	int frame_pending;
	struct xdg_surface *xs;
	struct xdg_toplevel *top;
	struct wl_pointer *ptr;
	struct wl_keyboard *kb;
	struct wl_data_device *dd;
	struct wl_data_source *src;
	struct wl_data_offer *offer;
	int offer_text, offer_png;
	char *clip;                    /* the text we offer */
	uint32_t serial;               /* newest input serial */
	int comp_version;
	int lw, lh;                    /* logical size */
	int own_lw, own_lh;            /* the size it was made with (back to it from maximised when no size is given) */
	int min_w, min_h;
	int configured, quit, dirty;
	struct buf buf;                /* the one picture (see do_draw) */
	long long wake_at;
	struct watch watches[MAX_FDS];
	int nwatch;
	/* key repeat */
	unsigned rep_code;
	uint32_t rep_ch;
	long long rep_next;
	int rep_rate, rep_delay;
	const char *title, *app_id;
	int have_output_scale;
	int fullscreen, pre_lw, pre_lh;   /* fullscreen now; the window's size before */
	int broken;                       /* the connection to the compositor is gone */
	int draw_tried;                   /* the picture asked for was tried in this turn (see vwin_loop_dispatch) */
	struct voidix_scroll_v1 *scroll;  /* scrolling on the GPU (vwin_moved); NULL: the compositor has none */
	struct zwp_pointer_gestures_v1 *gestures;  /* pinching (ops->pinch); NULL: the compositor has none, or the app does not care */
	struct zwp_pointer_gesture_pinch_v1 *pinch;
	double pinch_scale;               /* how far the fingers were apart at the last event, 1 = as at the begin */
	int suspended;                    /* the compositor says the window cannot be seen (minimised; xdg-shell 6): no picture is
	                                     kept or made until it can (review 2026-12-06: 19 MB for a hidden full-screen one) */
	int touch[16][2], ntouch;         /* rows the app says it changed in this draw call (vwin_touched); ntouch < 0: any */
	int mv_set, mv_y, mv_h, mv_dy;    /* vwin_moved in this draw call */
	int part, part_y0, part_y1;       /* a picture is asked for in which only these rows change (vwin_redraw_rows); `dirty`
	                                     (a whole picture) wins */
	int moving;                       /* a picture by ops->moving is asked for (either of the two above wins) */
	struct wl_callback *seen;         /* the compositor says when a picture has been on the screen. Until then the window may lie
	                                     under others, or the screen is off: do_draw waits. Asked for twice a second at most */
	long long seen_asked;
	int shown_again;                  /* the compositor let its copy of the picture go: it shows the window when a new one comes */
	struct vk_page *page;             /* the picture is drawn only where it changed (vwin_page); NULL: as before 2026-12-26 */
	int once_more;                    /* a run of the app's drawing left something else than the one before it (draw_page) */
	int check;                        /* VWIN_CHECK: compare such a picture with a whole one (2: also say what was drawn) */
	int whole;                        /* VWIN_WHOLE, for tests: every picture is drawn, looked at and sent whole */
	struct vk_box box[16];            /* what it drew (vwin_touched_box) */
	int nbox;
	int on_top;                       /* ops->moving comes after this picture (vwin_on_top) */
	struct { struct vk_box b; uint32_t *pix; size_t room; } cover[2];      /* what lies under the things on top (vwin_cover) */
	int ncover;
	struct vk_box bare[4];            /* where the last picture had such things */
	int nbare;
	long long part_at;                /* the same at a time (vwin_redraw_rows_at: a caret's next blink), these rows: */
	int part_at_y0, part_at_y1;
	struct look look;                 /* vwin_look */
	const char *look_dir;
	int look_fd;                      /* inotify on look_dir, -1 none */
};

static int wants_picture(struct priv *p) { return p->dirty || p->part || p->moving; }

static int (*prepare_cb)(struct wl_display *, void *);
static void *prepare_ud;
void vwin_set_prepare(int (*cb)(struct wl_display *dpy, void *ud), void *ud) { prepare_cb = cb; prepare_ud = ud; }

long long vwin_now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static long long picture_ms;
long long vwin_picture_ms(void) { return picture_ms ? picture_ms : vwin_now_ms(); }

/* ---- pictures ---------------------------------------------------------------------------------------------------------- */

static void buf_free(struct buf *b)
{
	if (b->b) { wl_buffer_destroy(b->b); munmap(b->map, b->size); }
	vk_dmg_free(&b->dmg);
	memset(b, 0, sizeof *b);
}

static void buf_release(void *data, struct wl_buffer *b)
{
	struct priv *p = data;
	if (p->buf.b != b) return;
	p->buf.busy = 0;
	if (p->suspended) buf_free(&p->buf);         /* hidden meanwhile: given back now that the compositor is done with it */
}
static const struct wl_buffer_listener buf_listener = { buf_release };

static int buf_make(struct priv *p, struct buf *b, int w, int h)
{
	size_t size = (size_t)w * h * 4;
	int fd = memfd_create("vwin", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)size)) { if (fd >= 0) close(fd); return -1; }
	void *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) { close(fd); return -1; }
	struct wl_shm_pool *pool = wl_shm_create_pool(p->shm, fd, (int32_t)size);
	b->b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b->b, &buf_listener, p);
	b->map = map; b->size = size; b->w = w; b->h = h; b->busy = 0;
	if (p->page) vk_page_forget(p->page);
	p->ncover = p->nbare = 0;
	return 0;
}

/* Which parts of the picture changed since the last one given to the compositor: vkit/vk_dmg.c. */

void vwin_touched(struct vwin *w, int y0, int y1)
{
	struct priv *p = w->priv;
	if (p->ntouch < 0) p->ntouch = 0;
	if (y1 <= y0) return;
	for (int i = 0; i < p->ntouch; i++)                         /* joined with one it overlaps or touches */
		if (y0 <= p->touch[i][1] && y1 >= p->touch[i][0]) {
			if (y0 < p->touch[i][0]) p->touch[i][0] = y0;
			if (y1 > p->touch[i][1]) p->touch[i][1] = y1;
			return;
		}
	if (p->ntouch < 16) { p->touch[p->ntouch][0] = y0; p->touch[p->ntouch][1] = y1; p->ntouch++; return; }
	if (y0 < p->touch[15][0]) p->touch[15][0] = y0;              /* (too many: the last one grows) */
	if (y1 > p->touch[15][1]) p->touch[15][1] = y1;
}

void vwin_moved(struct vwin *w, int y, int h, int dy)
{
	struct priv *p = w->priv;
	if (p->mv_set || h <= 0 || !dy || dy <= -h || dy >= h) { vwin_touched(w, y, y + h); return; }   /* (a second one: all of it) */
	p->mv_set = 1; p->mv_y = y; p->mv_h = h; p->mv_dy = dy;
}

static void frame_ready(void *data, struct wl_callback *cb, uint32_t time)
{
	struct priv *p = data;
	(void)time;
	wl_callback_destroy(cb);
	p->frame = NULL;
	if (p->pub->ops->moving) vwin_redraw_moving(p->pub); else vwin_redraw(p->pub);
}

void vwin_redraw_moving(struct vwin *w) { struct priv *p = w->priv; p->moving = 1; p->draw_tried = 0; }

/* b added to the n boxes that are sent. vcomp takes 16: after that the last one grows. */
static int add_box(struct vk_box *box, int n, struct vk_box b)
{
	if (n < 16) { box[n] = b; return n + 1; }
	struct vk_box *l = &box[15];
	int x1 = l->x + l->w > b.x + b.w ? l->x + l->w : b.x + b.w, y1 = l->y + l->h > b.y + b.h ? l->y + l->h : b.y + b.h;
	if (b.x < l->x) l->x = b.x;
	if (b.y < l->y) l->y = b.y;
	l->w = x1 - l->x; l->h = y1 - l->y;
	return n;
}

void vwin_touched_box(struct vwin *w, int x, int y, int bw, int bh)
{
	struct priv *p = w->priv;
	struct vk_clip r = vk_cut((struct vk_clip){ x, y, x + bw, y + bh }, (struct vk_clip){ 0, 0, w->w, w->h });
	if (r.x0 < r.x1 && r.y0 < r.y1) p->nbox = add_box(p->box, p->nbox, (struct vk_box){ r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0 });
}

void vwin_on_top(struct vwin *w) { struct priv *p = w->priv; p->on_top = 1; }

void vwin_cover(struct vwin *w, int x, int y, int bw, int bh)
{
	struct priv *p = w->priv;
	struct vk_clip r = vk_cut((struct vk_clip){ x, y, x + bw, y + bh }, (struct vk_clip){ 0, 0, w->w, w->h });
	if (r.x0 >= r.x1 || r.y0 >= r.y1) return;
	size_t cw = (size_t)(r.x1 - r.x0), need = cw * (size_t)(r.y1 - r.y0);
	uint32_t *to = NULL;
	if (p->ncover < 2) {
		if (need > p->cover[p->ncover].room) {
			uint32_t *n = realloc(p->cover[p->ncover].pix, need * 4);
			if (n) { p->cover[p->ncover].pix = n; p->cover[p->ncover].room = need; }
		}
		if (need <= p->cover[p->ncover].room) to = p->cover[p->ncover].pix;
	}
	if (!to) { p->dirty = 1; if (p->page) vk_page_forget(p->page); return; }      /* (not kept: the next picture is a whole one) */
	const uint32_t *from = p->buf.map;
	for (int j = r.y0; j < r.y1; j++) memcpy(to + (size_t)(j - r.y0) * cw, from + (size_t)j * (size_t)w->w + r.x0, cw * 4);
	p->cover[p->ncover++].b = (struct vk_box){ r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0 };
}

/* The picture as the app's drawing left it: what the things on top cover is put back. */
static void uncover(struct priv *p)
{
	uint32_t *to = p->buf.map;
	while (p->ncover) {                              /* (the last one first: it may lie on another) */
		p->ncover--;
		struct vk_box b = p->cover[p->ncover].b;
		if (p->nbare < 4) p->bare[p->nbare++] = b;
		for (int j = 0; j < b.h; j++)
			memcpy(to + (size_t)(b.y + j) * (size_t)p->buf.w + b.x, p->cover[p->ncover].pix + (size_t)j * (size_t)b.w, (size_t)b.w * 4);
	}
}

/* Where the things on top were and are. */
static int add_covers(const struct priv *p, struct vk_box *box, int n)
{
	for (int i = 0; i < p->nbare; i++) n = add_box(box, n, p->bare[i]);
	for (int i = 0; i < p->ncover; i++) n = add_box(box, n, p->cover[i].b);
	return n;
}

void vwin_next_frame(struct vwin *w)
{
	static const struct wl_callback_listener listener = { frame_ready };
	struct priv *p = w->priv;
	if (p->frame) return;
	p->frame = wl_surface_frame(p->surf);
	if (p->frame) {
		wl_callback_add_listener(p->frame, &listener, p);
		p->frame_pending = 1;
	}
}

static void seen_done(void *data, struct wl_callback *cb, uint32_t time)
{
	struct priv *p = data;
	(void)time;
	wl_callback_destroy(cb);
	p->seen = NULL;
	p->draw_tried = 0;                              /* (what waited for it is drawn now) */
}

static void ask_seen(struct priv *p)
{
	static const struct wl_callback_listener listener = { seen_done };
	long long now = vwin_now_ms();
	if (p->seen || now - p->seen_asked < 500 || !(p->seen = wl_surface_frame(p->surf))) return;
	p->seen_asked = now;
	wl_callback_add_listener(p->seen, &listener, p);
}

/* The picture given to the compositor: n boxes of it changed (-1: all of it). */
static void send_picture(struct priv *p, const struct vk_box *box, int n)
{
	struct vwin *w = p->pub;
	int callback = p->frame_pending, mv = p->mv_set;
	p->frame_pending = 0;
	if (n == 0 && !mv) {
		if (callback) wl_surface_commit(p->surf); /* two frames can round to the same pixel */
		return;
	}
	ask_seen(p);
	wl_surface_set_buffer_scale(p->surf, w->scale);
	wl_surface_attach(p->surf, p->buf.b, 0, 0);
	if (mv) voidix_scroll_v1_moved(p->scroll, p->surf, p->mv_y, p->mv_h, p->mv_dy);
	if (n < 0) wl_surface_damage_buffer(p->surf, 0, 0, w->w, w->h);
	else for (int i = 0; i < n; i++) wl_surface_damage_buffer(p->surf, box[i].x, box[i].y, box[i].w, box[i].h);
	wl_surface_commit(p->surf);
	p->buf.busy = 1;
	p->shown_again = 0;
}

/* A picture of only what moves by itself. 0: a whole one is wanted. */
static int draw_moving(struct priv *p, struct vk_canvas *cv)
{
	struct vwin *w = p->pub;
	struct buf *b = &p->buf;
	p->moving = 0;
	p->nbox = 0;
	p->mv_set = 0;
	if (!w->ops->moving || !(p->page ? p->page->known : b->dmg.known) || p->highlight || p->clear_highlight) return 0;
	int all = w->ops->moving(w, cv);
	for (int i = 0; p->page && i < p->nbox; i++) vk_page_forget_box(p->page, p->box[i]);
	if (!all || p->dirty) { uncover(p); return 0; }
	p->nbox = add_covers(p, p->box, p->nbox);
	if (p->page) { send_picture(p, p->box, p->nbox); return 1; }
	int rows[16][2];
	struct vk_box unused[16];
	for (int i = 0; i < p->nbox; i++) { rows[i][0] = p->box[i].y; rows[i][1] = p->box[i].y + p->box[i].h; }
	if (p->nbox) vk_dmg_find(&b->dmg, b->map, w->w, w->h, (const int (*)[2])rows, p->nbox, 1, unused, 16);  /* (their numbers: not known now) */
	send_picture(p, p->box, p->nbox);
	return 1;
}

static void run_draw(struct priv *p, struct vk_canvas *cv)
{
	struct vwin *w = p->pub;
	p->on_top = 0;
	if (w->ops->draw) w->ops->draw(w, cv);
	if (!p->highlight) return;
	int d = 3 * w->scale;
	vk_rrect_border(cv, d, d, w->w-2*d, w->h-2*d, 10*w->scale, 2*w->scale, 0, VK_RGB(p->look.accent));
}

/* What draw() left for ops->moving, on the finished picture. */
static int put_on_top(struct priv *p, struct vk_canvas *cv)
{
	struct vk_canvas plain = *cv;
	p->nbox = 0;
	if (!p->on_top || !p->pub->ops->moving) return 0;
	p->on_top = 0;
	plain.page = NULL;
	return p->pub->ops->moving(p->pub, &plain);
}

static void ask_drop(struct priv *p)
{
	struct vwin *w = p->pub;
	if (!p->drop || !w->ops->drop) return;
	int empty = w->ops->drop(w, NULL);
	if (empty != p->drop_empty) voidix_drop_v1_ready(p->drop, empty);
	p->drop_empty = empty;
}

/* VWIN_CHECK (tests/vcomp-headless/page.sh): is the picture what the app draws on an empty one? */
/* Something else may have come in between the two drawings (another thread's result): then it is drawn the page's way again,
   and only what is still different is wrong. 1: that was so, the whole window is to be sent. */
static int check_page(struct priv *p, int n, const struct vk_move *mv)
{
	struct vwin *w = p->pub;
	struct vk_canvas cv = { w->w, w->h, calloc((size_t)w->w * w->h, 4) }, own = { w->w, w->h, p->buf.map };
	int again = 0;
	while (cv.pix) {
		run_draw(p, &cv);
		const uint32_t *a = p->buf.map, *b = cv.pix;
		int x0 = w->w, y0 = w->h, x1 = 0, y1 = 0;
		for (int y = 0; y < w->h; y++)
			for (int x = 0; x < w->w; x++, a++, b++)
				if ((*a ^ *b) & 0xffffff) { if (x < x0) x0 = x; if (x >= x1) x1 = x + 1; if (y < y0) y0 = y; y1 = y + 1; }
		struct vk_box box[16];
		struct vk_move m;
		if (!y1) break;
		if (++again < 3 && !vk_page_note(p->page, &own)) {
			run_draw(p, &own);
			int k = vk_page_changes(p->page, 0, box, 16, &m);
			if (k) { vk_page_draw(p->page, &own); run_draw(p, &own); vk_page_end(p->page); continue; }
		}
		fprintf(stderr, "vwin check: WRONG at %d,%d %dx%d (%d boxes, moved %d)\n", x0, y0, x1 - x0, y1 - y0, n, mv->dy);
		break;
	}
	free(cv.pix);
	return again > 0;
}

/* A picture by way of vkit/vk_page.h: the app's drawing is run to see what changed, and again to draw that. A click or a key
   that changes what the app shows while it draws (vui handles them there) needs no picture of its own in between: the
   drawing is run again before anything is drawn. */
static void draw_page(struct priv *p)
{
	struct vwin *w = p->pub;
	struct vk_page *g = p->page;
	struct vk_canvas cv = { w->w, w->h, p->buf.map };
	struct vk_box box[16];
	struct vk_move mv;
	if (p->moving && !p->dirty && !p->part && draw_moving(p, &cv)) return;
	w->fresh = 0;
	for (int run = 0; run < 3; run++) {
		p->dirty = p->part = p->moving = 0;
		p->part_at = 0;
		picture_ms = vwin_now_ms();
		if (vk_page_note(g, &cv)) { vk_page_free(g); p->page = NULL; p->dirty = 1; break; }      /* (no memory: the old way) */
		run_draw(p, &cv);
		if (!p->dirty || p->quit) break;
	}
	p->clear_highlight = 0;
	ask_drop(p);
	if (!p->page || p->quit) { picture_ms = 0; return; }
	int n = vk_page_changes(g, p->scroll != NULL, box, 16, &mv);
	if (mv.dy) vk_page_move(g, &cv, &mv);
	if (n) {
		vk_page_draw(g, &cv);
		run_draw(p, &cv);
		int other = vk_page_end(g);
		if (other && !p->once_more) p->dirty = 1;       /* (it is asked for once, so that a drawing that is never twice the same does not go on for ever) */
		p->once_more = other;
	}
	if (p->check > 1) {
		long px = 0;
		for (int i = 0; i < n; i++) px += (long)box[i].w * box[i].h;
		fprintf(stderr, "vwin check: %d boxes, %ld pixels, moved %d\n", n, px, mv.dy);
		for (int i = 0; p->check > 2 && i < n; i++) fprintf(stderr, "  %d,%d %dx%d\n", box[i].x, box[i].y, box[i].w, box[i].h);
	}
	int on_top = p->on_top;
	if (p->check && check_page(p, n, &mv)) { box[0] = (struct vk_box){ 0, 0, w->w, w->h }; n = 1; }
	p->on_top = on_top;
	picture_ms = 0;
	p->mv_set = mv.dy != 0;
	if (mv.dy) {                                    /* vcomp moves whole rows: what lies beside the area is sent again */
		p->mv_y = mv.r.y0; p->mv_h = mv.r.y1 - mv.r.y0; p->mv_dy = mv.dy;
		if (mv.r.x0 > 0) box[n++] = (struct vk_box){ 0, p->mv_y, mv.r.x0, p->mv_h };
		if (mv.r.x1 < w->w) box[n++] = (struct vk_box){ mv.r.x1, p->mv_y, w->w - mv.r.x1, p->mv_h };
	}
	if (put_on_top(p, &cv)) for (int i = 0; i < p->nbox; i++) vk_page_forget_box(g, p->box[i]);
	for (int i = 0; i < p->nbox; i++) n = add_box(box, n, p->box[i]);
	send_picture(p, box, add_covers(p, box, n));
}

static void do_draw(struct priv *p)
{
	struct vwin *w = p->pub;
	if (!p->configured || !w->w || !w->h) return;
	if (p->suspended) return;                       /* (still asked for: made when the window can be seen again) */
	/* The same while the last one waits to be shown; not for what someone does in the active window, nor for a new size. */
	if ((p->seen || (p->frame && !p->frame_pending)) && !(w->active && (p->dirty || p->part)) &&
	    p->buf.b && p->buf.w == w->w && p->buf.h == w->h && !p->shown_again) return;
	/* One buffer is enough (review 2026-11; there were two, each the size of the window: 21 MB for a full-screen one): the
	   compositor copies a shared-memory picture when it is committed and gives the buffer back at once, so it is free again
	   by the time the next picture is due. If it is not (the compositor has not got to the commit yet), the picture is made
	   when the release arrives, which also keeps the app from drawing faster than the compositor takes pictures. */
	struct buf *b = &p->buf;
	if (b->busy) return;
	if (b->b && (b->w != w->w || b->h != w->h)) buf_free(b);
	if (!b->b && buf_make(p, b, w->w, w->h)) return;
	p->nbare = 0;
	uncover(p);
	if (p->page) { draw_page(p); return; }
	if (p->whole) vk_dmg_forget(&b->dmg);
	struct vk_canvas cv = { w->w, w->h, b->map };
	if (!p->whole && p->moving && !p->dirty && !p->part && draw_moving(p, &cv)) return;
	/* Only some rows (vwin_redraw_rows; review 2026-12-06: a caret blink in Writer drew and checked all 5 million pixels of a
	   full-screen window twice a second): the buffer still holds the last picture, so the app's drawing is kept to those rows
	   (the canvas's clip) and only they are looked at and sent. */
	int part = !p->highlight && !p->clear_highlight && !p->dirty && p->part && b->dmg.known;
	int py0 = p->part_y0 < 0 ? 0 : p->part_y0, py1 = p->part_y1 > w->h ? w->h : p->part_y1;
	if (part && py1 <= py0) { p->part = 0; return; }
	if (part) { cv.clip_on = 1; cv.clip_y0 = py0; cv.clip_y1 = py1; }
	/* Cleared before the app draws, so that a click handled while drawing (the app changes what it shows after the widgets
	   were drawn) can ask for the next picture; cleared after, that request was lost until the next event came. A timed
	   request for rows (the caret) is made again by each picture that still wants it. */
	p->dirty = 0;
	p->part = 0;
	p->part_at = 0;
	if (!part) p->moving = 0;                       /* (a whole picture has it) */
	w->fresh = !b->dmg.known || p->highlight || p->clear_highlight;
	w->touched_sure = 0;
	p->ntouch = -1;
	p->mv_set = 0;
	run_draw(p, &cv);
	put_on_top(p, &cv);
	ask_drop(p);
	if (p->highlight || p->clear_highlight) {
		p->clear_highlight = 0;
		p->ntouch = -1;
		p->mv_set = 0;
		w->touched_sure = 0;
	}
	if (part) {                                     /* only those rows can have changed */
		if (p->mv_set) { p->mv_set = 0; p->dirty = 1; }  /* (moving rows needs a whole picture: the next one) */
		p->ntouch = 0;
		vwin_touched(w, py0, py1);
		w->touched_sure = 0;
	}
	int mv = p->mv_set && !w->fresh && p->mv_y >= 0 && p->mv_y + p->mv_h <= w->h;
	if (p->mv_set && !mv) vwin_touched(w, p->mv_y, p->mv_y + p->mv_h);
	if (mv && !p->scroll) { vwin_touched(w, p->mv_y, p->mv_y + p->mv_h); mv = 0; }      /* (no scrolling on the GPU: send the rows) */
	if (mv) vk_dmg_moved(&b->dmg, p->mv_y, p->mv_h, p->mv_dy);      /* the row numbers move with the rows */
	if (mv && p->ntouch >= 0) {                                    /* the rows that came in are always sent */
		int y = p->mv_y, h = p->mv_h, d = p->mv_dy;
		if (d > 0) vwin_touched(w, y + h - d, y + h); else vwin_touched(w, y, y - d);
	}
	struct vk_box box[16];                          /* (vcomp takes 16 boxes a picture; more: all of it, srv_priv.h) */
	int n = vk_dmg_find(&b->dmg, b->map, w->w, w->h, (const int (*)[2])p->touch, p->ntouch, w->touched_sure, box, 16);
	p->mv_set = mv;
	send_picture(p, box, n);
}

void vwin_redraw(struct vwin *w) { struct priv *p = w->priv; p->dirty = 1; p->draw_tried = 0; }

static void band_join(int *y0, int *y1, int a, int b) { if (a < *y0) *y0 = a; if (b > *y1) *y1 = b; }

void vwin_redraw_rows(struct vwin *w, int y0, int y1)
{
	struct priv *p = w->priv;
	if (y1 <= y0) return;
	if (p->part) band_join(&p->part_y0, &p->part_y1, y0, y1);
	else { p->part = 1; p->part_y0 = y0; p->part_y1 = y1; }
	p->draw_tried = 0;
}

void vwin_redraw_rows_at(struct vwin *w, long long ms, int y0, int y1)
{
	struct priv *p = w->priv;
	if (!ms || y1 <= y0) return;
	if (!p->part_at) { p->part_at = ms; p->part_at_y0 = y0; p->part_at_y1 = y1; return; }
	if (ms < p->part_at) p->part_at = ms;
	band_join(&p->part_at_y0, &p->part_at_y1, y0, y1);
}

/* ---- xdg-shell --------------------------------------------------------------------------------------------------------- */

static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial) { (void)d; xdg_wm_base_pong(wm, serial); }
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void set_size(struct priv *p, int lw, int lh)
{
	struct vwin *w = p->pub;
	if (lw < 1 || lh < 1) return;
	p->lw = lw; p->lh = lh;
	int nw = lw * w->scale, nh = lh * w->scale;
	if (nw != w->w || nh != w->h) {
		w->w = nw; w->h = nh;
		if (p->configured && w->ops->resized) w->ops->resized(w);
		p->dirty = 1;
	}
}

static void xs_configure(void *data, struct xdg_surface *xs, uint32_t serial)
{
	struct priv *p = data;
	xdg_surface_ack_configure(xs, serial);
	if (!p->configured) {
		p->configured = 1;
		if (p->pub->ops->resized) p->pub->ops->resized(p->pub);
	}
	p->dirty = 1;
}
static const struct xdg_surface_listener xs_listener = { xs_configure };

static void top_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states)
{
	struct priv *p = data;
	(void)t;
	int act = 0;
	uint32_t *s;
	int max = 0, susp = 0;
	wl_array_for_each(s, states) {
		if (*s == XDG_TOPLEVEL_STATE_ACTIVATED) act = 1;
		if (*s == XDG_TOPLEVEL_STATE_MAXIMIZED) max = 1;
		if (*s == XDG_TOPLEVEL_STATE_SUSPENDED) susp = 1;
	}
	if (act != p->pub->active) p->dirty = 1;      /* the window buttons are grey while the window is not the active one */
	p->pub->active = act;
	/* Put back from maximised with no size given (it opened maximised, so the compositor knows no earlier size): the
	   window's own size again, the one it was made with. */
	if (p->pub->maximized && !max && !p->fullscreen && (w <= 0 || h <= 0)) { w = p->own_lw; h = p->own_lh; }
	p->pub->maximized = max;
	/* Suspended: the compositor keeps showing (in previews) a copy of the last picture it took, so ours is let go. Back
	   again, the next picture is drawn and sent whole, even if it looks the same: the compositor let its copy go too and
	   shows the window when it comes (vcomp/wm.c, wm_wake_tick). If the buffer was still the compositor's when the
	   suspend came, it may still be here: its rows are then forgotten, which has the same effect as a new one. */
	if (susp && !p->suspended && !p->buf.busy) buf_free(&p->buf);
	if (!susp && p->suspended) { vk_dmg_forget(&p->buf.dmg); if (p->page) vk_page_forget(p->page); p->dirty = p->shown_again = 1; }
	p->suspended = susp;
	if (w > 0 && h > 0) set_size(p, w, h);
}
static void top_close(void *data, struct xdg_toplevel *t)
{
	struct priv *p = data;
	(void)t;
	vwin_close(p->pub);
}
static void top_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h) { (void)d; (void)t; (void)w; (void)h; }
static void top_caps(void *d, struct xdg_toplevel *t, struct wl_array *c) { (void)d; (void)t; (void)c; }
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close, top_bounds, top_caps };

/* The scale: the compositor tells each surface its preferred one (wl_surface v6). */
static void surf_enter(void *d, struct wl_surface *s, struct wl_output *o) { (void)d; (void)s; (void)o; }
static void surf_leave(void *d, struct wl_surface *s, struct wl_output *o) { (void)d; (void)s; (void)o; }
static void surf_scale(void *data, struct wl_surface *s, int32_t scale)
{
	struct priv *p = data;
	(void)s;
	if (scale < 1) scale = 1;
	if (scale > 4) scale = 4;
	if (scale == p->pub->scale) return;
	p->pub->scale = scale;
	p->have_output_scale = 1;
	p->pub->w = 0;                       /* force the new size */
	set_size(p, p->lw, p->lh);
}
static void surf_transform(void *d, struct wl_surface *s, uint32_t t) { (void)d; (void)s; (void)t; }
static const struct wl_surface_listener surf_listener = { surf_enter, surf_leave, surf_scale, surf_transform };

/* ---- the pointer ------------------------------------------------------------------------------------------------------- */

static void send_ptr(struct priv *p, int what, int button)
{
	struct vwin *w = p->pub;
	if (w->ops->pointer) w->ops->pointer(w, what, w->px, w->py, button);
}

static void p_enter(void *data, struct wl_pointer *ptr, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
	struct priv *p = data;
	(void)ptr; (void)s;
	p->serial = serial;
	p->pub->pointer_in = 1;
	p->pub->px = (int)(wl_fixed_to_double(x) * p->pub->scale);
	p->pub->py = (int)(wl_fixed_to_double(y) * p->pub->scale);
	send_ptr(p, VW_PTR_MOVE, 0);
}
static void p_leave(void *data, struct wl_pointer *ptr, uint32_t serial, struct wl_surface *s)
{
	struct priv *p = data;
	(void)ptr; (void)s;
	p->serial = serial;
	p->pub->pointer_in = 0;
	send_ptr(p, VW_PTR_LEAVE, 0);
}
static void p_motion(void *data, struct wl_pointer *ptr, uint32_t t, wl_fixed_t x, wl_fixed_t y)
{
	struct priv *p = data;
	(void)ptr;
	p->pub->ev_time = t;
	p->pub->px = (int)(wl_fixed_to_double(x) * p->pub->scale);
	p->pub->py = (int)(wl_fixed_to_double(y) * p->pub->scale);
	send_ptr(p, VW_PTR_MOVE, 0);
}
static void p_button(void *data, struct wl_pointer *ptr, uint32_t serial, uint32_t t, uint32_t b, uint32_t st)
{
	struct priv *p = data;
	(void)ptr;
	p->pub->ev_time = t;
	p->serial = serial;
	if (b == BTN_LEFT && st == WL_POINTER_BUTTON_STATE_PRESSED) p->press_serial = serial;
	send_ptr(p, st == WL_POINTER_BUTTON_STATE_PRESSED ? VW_PTR_DOWN : VW_PTR_UP, (int)b);
	if (b == BTN_LEFT && st == WL_POINTER_BUTTON_STATE_RELEASED) {
		p->destination = 0;
		p->press_serial = 0;
	}
	p->dirty = 1;                        /* (see deliver_key) */
}
static void p_axis(void *data, struct wl_pointer *ptr, uint32_t t, uint32_t axis, wl_fixed_t v)
{
	struct priv *p = data;
	struct vwin *w = p->pub;
	(void)ptr;
	w->ev_time = t;
	int d = (int)(wl_fixed_to_double(v) * w->scale);
	if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL && w->ops->scroll) w->ops->scroll(w, w->px, w->py, d);
	if (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL && w->ops->scroll_x) w->ops->scroll_x(w, w->px, w->py, d);
}
static void p_frame(void *d, struct wl_pointer *ptr) { (void)d; (void)ptr; }
static void p_axis_source(void *d, struct wl_pointer *ptr, uint32_t s) { struct priv *p = d; (void)ptr; p->pub->scroll_wheel = s == WL_POINTER_AXIS_SOURCE_WHEEL; }
static void p_axis_stop(void *d, struct wl_pointer *ptr, uint32_t t, uint32_t a) { (void)d; (void)ptr; (void)t; (void)a; }
static void p_axis_discrete(void *d, struct wl_pointer *ptr, uint32_t a, int32_t v) { (void)d; (void)ptr; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { p_enter, p_leave, p_motion, p_button, p_axis, p_frame, p_axis_source,
	p_axis_stop, p_axis_discrete };

static void z_begin(void *data, struct zwp_pointer_gesture_pinch_v1 *g, uint32_t serial, uint32_t t, struct wl_surface *s, uint32_t fingers)
{
	struct priv *p = data;
	(void)g; (void)serial; (void)s; (void)fingers;
	p->pub->ev_time = t;
	p->pinch_scale = 1;
}
static void z_update(void *data, struct zwp_pointer_gesture_pinch_v1 *g, uint32_t t, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t scale, wl_fixed_t rot)
{
	struct priv *p = data;
	struct vwin *w = p->pub;
	double now = wl_fixed_to_double(scale);
	(void)g; (void)dx; (void)dy; (void)rot;
	w->ev_time = t;
	if (now <= 0 || p->pinch_scale <= 0 || now == p->pinch_scale) return;
	double f = now / p->pinch_scale;
	p->pinch_scale = now;
	w->ops->pinch(w, w->px, w->py, f);
}
static void z_end(void *data, struct zwp_pointer_gesture_pinch_v1 *g, uint32_t serial, uint32_t t, int32_t cancelled)
{
	struct priv *p = data;
	(void)g; (void)serial; (void)t; (void)cancelled;
	p->pinch_scale = 0;
}
static const struct zwp_pointer_gesture_pinch_v1_listener pinch_listener = { z_begin, z_update, z_end };

static void pinch_start(struct priv *p)               /* (the pointer and the gestures come in any order) */
{
	if (!p->ptr || !p->gestures || p->pinch) return;
	p->pinch = zwp_pointer_gestures_v1_get_pinch_gesture(p->gestures, p->ptr);
	zwp_pointer_gesture_pinch_v1_add_listener(p->pinch, &pinch_listener, p);
}

/* ---- the keyboard ------------------------------------------------------------------------------------------------------ */

static void k_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t size)
{
	(void)d; (void)k; (void)fmt; (void)size;
	close(fd);
}
static void k_enter(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s, struct wl_array *keys)
{
	struct priv *p = data;
	(void)k; (void)s; (void)keys;
	p->serial = serial;
	p->pub->kbd = 1;
	if (p->pub->ops->focus) p->pub->ops->focus(p->pub, 1);
	p->dirty = 1;
}
static void k_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s)
{
	struct priv *p = data;
	(void)k; (void)s;
	p->serial = serial;
	p->rep_code = 0;
	p->pub->mods = 0;
	p->pub->kbd = 0;
	if (p->pub->ops->focus) p->pub->ops->focus(p->pub, 0);
	p->dirty = 1;
}

static void deliver_key(struct priv *p, unsigned code)
{
	struct vwin *w = p->pub;
	int m = w->mods;
	uint32_t ch = vk_key_char(code, !!(m & VW_SHIFT), !!(m & VW_CAPS), !!(m & VW_ALTGR));
	if (m & (VW_CTRL | VW_ALT)) ch = 0;
	p->rep_ch = ch;
	if (w->ops->key) w->ops->key(w, code, ch, m);
	/* A key always gets a new picture, and so does a click (p_button). Until the review of 2026-11 that was left to each
	   handler, and the ones that forgot (Writer's Ctrl+S, for one) went unnoticed only because the caret's blinking made a
	   picture every half second: with the blinking gone their change showed at the next event. */
	p->dirty = 1;
}

static int is_modifier(unsigned code)
{
	return code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT || code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL ||
	       code == KEY_LEFTALT || code == KEY_RIGHTALT || code == KEY_LEFTMETA || code == KEY_RIGHTMETA || code == KEY_CAPSLOCK;
}

static void k_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t t, uint32_t key, uint32_t st)
{
	struct priv *p = data;
	(void)k;
	p->pub->ev_time = t;
	p->serial = serial;
	if (st == WL_KEYBOARD_KEY_STATE_PRESSED) {
		if (is_modifier(key)) return;
		deliver_key(p, key);
		p->rep_code = key;
		p->rep_next = vwin_now_ms() + p->rep_delay;
	} else if (p->rep_code == key) p->rep_code = 0;
}
static void k_modifiers(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp)
{
	struct priv *p = data;
	(void)k; (void)serial; (void)lat; (void)grp;
	p->pub->mods = (int)((dep & (VW_SHIFT | VW_CTRL | VW_ALT | VW_ALTGR)) | (lock & VW_CAPS));
}
static void k_repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay)
{
	struct priv *p = data;
	(void)k;
	p->rep_rate = rate > 0 ? rate : 0;
	p->rep_delay = delay > 0 ? delay : 400;
}
static const struct wl_keyboard_listener kb_listener = { k_keymap, k_enter, k_leave, k_key, k_modifiers, k_repeat };

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps)
{
	struct priv *p = data;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !p->ptr) {
		p->ptr = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(p->ptr, &ptr_listener, p);
		pinch_start(p);
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !p->kb) {
		p->kb = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(p->kb, &kb_listener, p);
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ---- the clipboard (text and PNG) ---------------------------------------------------------------------------------------- */

static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *data, struct wl_data_source *s, const char *mime, int32_t fd)
{
	struct priv *p = data;
	(void)s; (void)mime;
	/* The other end is whoever pastes. It may read slowly or not at all, and that must not hold this app (review 2026-11: the
	   write used to wait for ever): give up when nothing was taken for two seconds. */
	int fl = fcntl(fd, F_GETFL);
	if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
	if (p->clip) {
		size_t n = strlen(p->clip), off = 0;
		while (off < n) {
			ssize_t r = write(fd, p->clip + off, n - off);
			if (r > 0) { off += (size_t)r; continue; }
			if (r < 0 && errno == EINTR) continue;
			if (r < 0 && errno == EAGAIN) {
				struct pollfd pf = { fd, POLLOUT, 0 };
				if (poll(&pf, 1, 2000) > 0 && (pf.revents & POLLOUT)) continue;
			}
			break;
		}
	}
	close(fd);
}
static void src_cancelled(void *data, struct wl_data_source *s)
{
	struct priv *p = data;
	wl_data_source_destroy(s);
	if (p->src == s) p->src = NULL;
}
static void src_dnd_drop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_dnd_finished(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_listener = { src_target, src_send, src_cancelled, src_dnd_drop, src_dnd_finished, src_action };

static void offer_offer(void *data, struct wl_data_offer *o, const char *mime)
{
	struct priv *p = data;
	(void)o;
	if (!strncmp(mime, "text/plain", 10) || !strcmp(mime, "UTF8_STRING")) p->offer_text = 1;
	if (!strcmp(mime, "image/png")) p->offer_png = 1;
}
static void offer_src_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void offer_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_listener = { offer_offer, offer_src_actions, offer_action };

static void dd_data_offer(void *data, struct wl_data_device *d, struct wl_data_offer *o)
{
	struct priv *p = data;
	(void)d;
	p->offer_text = p->offer_png = 0;
	wl_data_offer_add_listener(o, &offer_listener, p);
}
static void dd_enter(void *d, struct wl_data_device *dd, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o)
{ (void)d; (void)dd; (void)s; (void)sf; (void)x; (void)y; (void)o; }
static void dd_leave(void *d, struct wl_data_device *dd) { (void)d; (void)dd; }
static void dd_motion(void *d, struct wl_data_device *dd, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)dd; (void)t; (void)x; (void)y; }
static void dd_drop(void *d, struct wl_data_device *dd) { (void)d; (void)dd; }
static void dd_selection(void *data, struct wl_data_device *d, struct wl_data_offer *o)
{
	struct priv *p = data;
	(void)d;
	if (p->offer) wl_data_offer_destroy(p->offer);
	p->offer = o;
	if (!o) p->offer_text = p->offer_png = 0;
}
static const struct wl_data_device_listener dd_listener = { dd_data_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection };

void vwin_clip_set(struct vwin *w, const char *utf8)
{
	struct priv *p = w->priv;
	if (!p->ddm || !p->dd) return;
	free(p->clip);
	p->clip = strdup(utf8 ? utf8 : "");
	struct wl_data_source *s = wl_data_device_manager_create_data_source(p->ddm);
	wl_data_source_add_listener(s, &src_listener, p);
	wl_data_source_offer(s, "text/plain;charset=utf-8");
	wl_data_source_offer(s, "text/plain");
	wl_data_device_set_selection(p->dd, s, p->serial);
	if (p->src) wl_data_source_destroy(p->src);
	p->src = s;
	wl_display_flush(p->dpy);
}

/* Read one byte beyond the limit to distinguish an exact fit from a truncated transfer. */
static char *clip_read(struct priv *p, const char *mime, size_t limit, size_t *len)
{
	*len = 0;
	if (limit == SIZE_MAX) return NULL;
	int fds[2];
	if (pipe2(fds, O_CLOEXEC)) return NULL;
	wl_data_offer_receive(p->offer, mime, fds[1]);
	close(fds[1]);
	wl_display_flush(p->dpy);
	size_t cap = limit < 4096 ? limit + 1 : 4096, n = 0;
	char *buf = malloc(cap);
	long long end = vwin_now_ms() + 1500;
	while (buf && n <= limit) {
		if (n == cap) {
			cap = cap > limit / 2 ? limit + 1 : cap * 2;
			char *nb = realloc(buf, cap);
			if (!nb) break;
			buf = nb;
		}
		long long left = end - vwin_now_ms();
		if (left <= 0) break;
		struct pollfd pf = { fds[0], POLLIN, 0 };
		int ready = poll(&pf, 1, (int)left);
		if (ready < 0 && errno == EINTR) continue;
		if (ready <= 0) break;
		ssize_t r = read(fds[0], buf + n, cap - n);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) break;
		if (!r) {
			if (!n) break;
			close(fds[0]);
			buf[n] = 0;
			*len = n;
			return buf;
		}
		n += (size_t)r;
	}
	close(fds[0]);
	free(buf);
	if (n > limit) *len = n;
	return NULL;
}

int vwin_clip_has_png(struct vwin *w)
{
	struct priv *p = w->priv;
	return !p->src && p->offer && p->offer_png;
}

unsigned char *vwin_clip_png(struct vwin *w, size_t limit, size_t *len)
{
	*len = 0;
	if (!vwin_clip_has_png(w)) return NULL;
	return (unsigned char *)clip_read(w->priv, "image/png", limit, len);
}

char *vwin_clip_get(struct vwin *w)
{
	struct priv *p = w->priv;
	if (p->src && p->clip) return strdup(p->clip);        /* our own: no round trip */
	if (!p->offer || !p->offer_text) return NULL;
	size_t len;
	return clip_read(p, "text/plain;charset=utf-8", (1u << 25) - 1, &len);
}

/* ---- opening files dropped from Files ---- */
static void drop_highlight(void *data, struct voidix_drop_v1 *drop, uint32_t on)
{
	(void)drop;
	struct priv *p = data;
	p->highlight = !!on;
	p->clear_highlight = !on;
	vwin_redraw(p->pub);
}

static void drop_destination(void *data, struct voidix_drop_v1 *drop, const char *app, uint32_t token)
{
	(void)drop;
	struct priv *p = data;
	p->destination = 1;
	snprintf(p->drop_id, sizeof p->drop_id, "%s", app);
	p->drop_token = token;
}

static void drop_open(void *data, struct voidix_drop_v1 *drop, const char *path)
{
	(void)drop;
	struct priv *p = data;
	p->drop_empty = 0;
	if (p->pub->ops->drop) p->pub->ops->drop(p->pub, path);
	vwin_redraw(p->pub);
}

static void drop_fallback(void *data, struct voidix_drop_v1 *drop, const char *app, const char *path)
{
	(void)drop;
	struct priv *p = data;
	if (p->pub->ops->fallback) p->pub->ops->fallback(app, path);
}

static const struct voidix_drop_v1_listener drop_listener = {
	drop_highlight, drop_destination, drop_open, drop_fallback
};

void vwin_drag_begin(struct vwin *w, const char *app, const char *alternate)
{
	struct priv *p = w->priv;
	if (p->drop) voidix_drop_v1_begin(p->drop, p->press_serial, app, alternate);
}

void vwin_drag_cancel(struct vwin *w)
{
	struct priv *p = w->priv;
	if (p->drop) voidix_drop_v1_cancel(p->drop);
}

const char *vwin_drag_target(struct vwin *w, uint32_t *token)
{
	struct priv *p = w->priv;
	*token = p->drop_token;
	return p->destination ? p->drop_id : NULL;
}

void vwin_drag_deliver(struct vwin *w, uint32_t token, const char *app, const char *path)
{
	struct priv *p = w->priv;
	if (p->drop && token) voidix_drop_v1_deliver(p->drop, token, app, path);
	else if (w->ops->fallback) w->ops->fallback(app, path);
}

/* ---- start-up ---------------------------------------------------------------------------------------------------------- */

static void reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version)
{
	struct priv *p = data;
	if (!strcmp(iface, "wl_compositor")) { p->comp_version = (int)(version < 6 ? version : 6); p->comp = wl_registry_bind(reg, name, &wl_compositor_interface, (uint32_t)p->comp_version); }
	else if (!strcmp(iface, "wl_shm")) p->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "xdg_wm_base")) p->wm = wl_registry_bind(reg, name, &xdg_wm_base_interface, version < 6 ? version : 6);   /* 6: suspended */
	else if (!strcmp(iface, "wl_seat")) p->seat = wl_registry_bind(reg, name, &wl_seat_interface, version < 7 ? version : 7);
	else if (!strcmp(iface, "wl_data_device_manager")) p->ddm = wl_registry_bind(reg, name, &wl_data_device_manager_interface, version < 3 ? version : 3);
	else if (!strcmp(iface, "zxdg_decoration_manager_v1")) p->dm = wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1);
	else if (!strcmp(iface, "voidix_drop_v1") && (p->pub->ops->drop || p->pub->ops->fallback)) {
		p->drop = wl_registry_bind(reg, name, &voidix_drop_v1_interface, 1);
		voidix_drop_v1_add_listener(p->drop, &drop_listener, p);
	}
	else if (!strcmp(iface, "zwp_pointer_gestures_v1") && p->pub->ops->pinch) {
		p->gestures = wl_registry_bind(reg, name, &zwp_pointer_gestures_v1_interface, 1);
		pinch_start(p);
	}
	else if (!strcmp(iface, "voidix_scroll_v1")) p->scroll = wl_registry_bind(reg, name, &voidix_scroll_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static void look_watch(struct vwin *w);

struct vwin *vwin_create(const char *title, const char *app_id, int lw, int lh, int min_w, int min_h,
                         const struct vwin_ops *ops, void *user)
{
	struct vwin *w = calloc(1, sizeof *w);
	struct priv *p = calloc(1, sizeof *p);
	if (!w || !p) return NULL;
	w->priv = p; w->ops = ops; w->user = user; w->scale = 1;
	p->pub = w; p->lw = lw; p->lh = lh; p->min_w = min_w; p->min_h = min_h;
	p->own_lw = lw; p->own_lh = lh;
	p->rep_delay = 400; p->rep_rate = 30;
	p->look_fd = -1;
	p->whole = getenv("VWIN_WHOLE") != NULL;
	p->title = title; p->app_id = app_id;
	w->font = vk_font_open(getenv("VWIN_FONTS") ? getenv("VWIN_FONTS") : "/usr/share/fonts/inter");
	if (!w->font) { fprintf(stderr, "%s: cannot open the Inter fonts\n", app_id); return NULL; }
	p->dpy = wl_display_connect(NULL);
	if (!p->dpy) { fprintf(stderr, "%s: cannot reach the compositor\n", app_id); return NULL; }
	p->reg = wl_display_get_registry(p->dpy);
	wl_registry_add_listener(p->reg, &reg_listener, p);
	wl_display_roundtrip(p->dpy);
	if (!p->comp || !p->shm || !p->wm || !p->seat) { fprintf(stderr, "%s: the compositor lacks something an app needs\n", app_id); return NULL; }
	xdg_wm_base_add_listener(p->wm, &wm_listener, p);
	wl_seat_add_listener(p->seat, &seat_listener, p);
	if (p->ddm) {
		p->dd = wl_data_device_manager_get_data_device(p->ddm, p->seat);
		wl_data_device_add_listener(p->dd, &dd_listener, p);
	}
	/* After the seat and data-device listeners: the prepare callback may round-trip, and events of a proxy without a listener
	   (the seat's capabilities) would be thrown away. */
	int start_fs = prepare_cb ? prepare_cb(p->dpy, prepare_ud) : 0;
	p->surf = wl_compositor_create_surface(p->comp);
	if (p->comp_version >= 6) wl_surface_add_listener(p->surf, &surf_listener, p);
	p->xs = xdg_wm_base_get_xdg_surface(p->wm, p->surf);
	xdg_surface_add_listener(p->xs, &xs_listener, p);
	p->top = xdg_surface_get_toplevel(p->xs);
	xdg_toplevel_add_listener(p->top, &top_listener, p);
	xdg_toplevel_set_title(p->top, title);
	xdg_toplevel_set_app_id(p->top, app_id);
	if (min_w > 0 && min_h > 0) xdg_toplevel_set_min_size(p->top, min_w, min_h);
	if (start_fs) { xdg_toplevel_set_fullscreen(p->top, NULL); p->fullscreen = 1; p->pre_lw = lw; p->pre_lh = lh; }
	if (p->dm) {
		p->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(p->dm, p->top);
		zxdg_toplevel_decoration_v1_set_mode(p->deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
	look_watch(w);
	w->w = lw; w->h = lh;                    /* scale 1 until the compositor says otherwise */
	wl_surface_commit(p->surf);
	wl_display_roundtrip(p->dpy);            /* the first configure and the scale arrive here */
	if (!p->configured) wl_display_roundtrip(p->dpy);
	set_size(p, p->lw, p->lh);
	return w;
}

void vwin_set_fullscreen(struct vwin *w, int on)
{
	struct priv *p = w->priv;
	if (on && !p->fullscreen) {
		p->pre_lw = p->lw; p->pre_lh = p->lh;
		p->fullscreen = 1;
		xdg_toplevel_set_fullscreen(p->top, NULL);
	} else if (!on && p->fullscreen) {
		p->fullscreen = 0;
		xdg_toplevel_unset_fullscreen(p->top);
		if (p->pre_lw > 0 && p->pre_lh > 0) set_size(p, p->pre_lw, p->pre_lh);
	}
	wl_display_flush(p->dpy);
}

struct wl_display *vwin_display(struct vwin *w) { return ((struct priv *)w->priv)->dpy; }

void vwin_page(struct vwin *w)
{
	struct priv *p = w->priv;
	const char *check = getenv("VWIN_CHECK");
	if (!p->page && !p->whole) p->page = vk_page_new();                      /* (none: the old way) */
	p->check = check ? atoi(check) : 0;
}

/* ---- the look and the window buttons ------------------------------------------------------------------------------- */

static void look_changed(struct vwin *w, int fd, void *ud)
{
	struct priv *p = w->priv;
	(void)ud;
	char ev[4096];
	while (read(fd, ev, sizeof ev) > 0) {}              /* any change in the folder: read the file again */
	struct look l;
	look_read(p->look_dir, &l);
	if (!memcmp(&l, &p->look, sizeof l)) return;
	p->look = l;
	w->look_gen++;
	vwin_redraw(w);
}

/* (Called by vwin_create.) No folder (a test, a system without Settings' file yet): the defaults, and no watch. */
static void look_watch(struct vwin *w)
{
	struct priv *p = w->priv;
	p->look_dir = getenv("VWIN_LOOK_DIR") ? getenv("VWIN_LOOK_DIR") : LOOK_DIR;
	look_read(p->look_dir, &p->look);
	p->look_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (p->look_fd < 0) return;
	if (inotify_add_watch(p->look_fd, p->look_dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE) < 0
	    || vwin_watch_fd(w, p->look_fd, look_changed, NULL)) { close(p->look_fd); p->look_fd = -1; }
}

const struct look *vwin_look(struct vwin *w) { return &((struct priv *)w->priv)->look; }

static void dot_centre(struct vwin *w, int row_y, int row_h, int dot, int *cx, int *cy)
{
	*cx = (LOOK_DOT_X + dot * LOOK_DOT_STEP) * w->scale;
	*cy = row_y + row_h / 2;
}

void vwin_dots_draw(struct vwin *w, struct vk_canvas *c, int row_y, int row_h, int hover, int down)
{
	struct priv *p = w->priv;
	for (int i = 0; i < 3; i++) {
		int cx, cy;
		dot_centre(w, row_y, row_h, i, &cx, &cy);
		uint32_t col = look_dot_colour(&p->look, i, w->active, hover == i, down == i && hover == i);
		vk_circle(c, (float)cx, (float)cy, (float)(LOOK_DOT_D * w->scale) / 2, VK_RGB(col));
		if (look_symbols_on(&p->look, hover >= 0)) {          /* (Settings: the buttons' symbols, x - +) */
			float l[2][4], sc = (float)w->scale;
			int n = look_dot_symbol(i, l);
			for (int k = 0; k < n; k++)
				vk_line(c, cx + l[k][0] * sc, cy + l[k][1] * sc, cx + l[k][2] * sc, cy + l[k][3] * sc, LOOK_SYM_THICK * sc,
				        VK_RGB(look_symbol_colour(col)));
		}
	}
}

int vwin_dot_at(struct vwin *w, int row_y, int row_h, int x, int y)
{
	int half = LOOK_DOT_STEP * w->scale / 2;
	for (int i = 0; i < 3; i++) {
		int cx, cy;
		dot_centre(w, row_y, row_h, i, &cx, &cy);
		if (x >= cx - half && x < cx + half + (i == 2) && y >= cy - half && y < cy + half) return i;
	}
	return -1;
}

void vwin_close(struct vwin *w)
{
	struct priv *p = w->priv;
	if (!w->ops->close || w->ops->close(w)) p->quit = 1;
}

void vwin_dot_do(struct vwin *w, int dot)
{
	if (dot == LOOK_DOT_CLOSE) vwin_close(w);
	else if (dot == LOOK_DOT_MIN) vwin_minimize(w);
	else if (dot == LOOK_DOT_MAX) vwin_toggle_maximize(w);
}

/* For apps that draw their own top row ("titlebar = app" in their .app file): the window buttons and dragging. */
void vwin_move(struct vwin *w) { struct priv *p = w->priv; xdg_toplevel_move(p->top, p->seat, p->serial); wl_display_flush(p->dpy); }
void vwin_resize(struct vwin *w, unsigned edges) { struct priv *p = w->priv; xdg_toplevel_resize(p->top, p->seat, p->serial, edges); wl_display_flush(p->dpy); }
void vwin_minimize(struct vwin *w) { struct priv *p = w->priv; xdg_toplevel_set_minimized(p->top); wl_display_flush(p->dpy); }
void vwin_toggle_maximize(struct vwin *w)
{
	struct priv *p = w->priv;
	if (w->maximized) xdg_toplevel_unset_maximized(p->top); else xdg_toplevel_set_maximized(p->top);
	wl_display_flush(p->dpy);
}

void vwin_set_title(struct vwin *w, const char *title) { struct priv *p = w->priv; xdg_toplevel_set_title(p->top, title); wl_display_flush(p->dpy); }
void vwin_quit(struct vwin *w) { ((struct priv *)w->priv)->quit = 1; }
void vwin_wake_at(struct vwin *w, long long ms) { ((struct priv *)w->priv)->wake_at = ms; }
void vwin_wake_sooner(struct vwin *w, long long ms)
{
	struct priv *p = w->priv;
	if (ms && (!p->wake_at || ms < p->wake_at)) p->wake_at = ms;
}

int vwin_watch_fd(struct vwin *w, int fd, void (*cb)(struct vwin *, int, void *), void *ud)
{
	struct priv *p = w->priv;
	if (p->nwatch >= MAX_FDS) return -1;
	p->watches[p->nwatch++] = (struct watch){ fd, cb, ud, 0 };
	return 0;
}
void vwin_watch_out(struct vwin *w, int fd, int on)
{
	struct priv *p = w->priv;
	for (int i = 0; i < p->nwatch; i++) if (p->watches[i].fd == fd) p->watches[i].out = on ? POLLOUT : 0;
}

void vwin_unwatch_fd(struct vwin *w, int fd)
{
	struct priv *p = w->priv;
	for (int i = 0; i < p->nwatch; i++)
		if (p->watches[i].fd == fd) { p->watches[i] = p->watches[--p->nwatch]; return; }
}

/* The loop in pieces (vwin_run below):
     vwin_loop_prepare: 1 = wait until the display is readable, at most *timeout ms (-1: no limit), then call vwin_loop_read;
                        0 = there is something to do already: call vwin_loop_dispatch now;
     vwin_loop_read:    after the wait (only after a prepare that said 1);
     vwin_loop_dispatch: handles the events, the timer and the key repeat, makes the picture; 0 when the window is to end. */
static int vwin_loop_prepare(struct vwin *w, int *timeout)
{
	struct priv *p = w->priv;
	*timeout = 0;
	if (p->quit || p->broken) return 0;
	if (wants_picture(p) && !p->draw_tried) return 0;
	if (wl_display_prepare_read(p->dpy) != 0) return 0;      /* events are waiting to be handled */
	if (wl_display_flush(p->dpy) < 0 && errno != EAGAIN) { p->broken = 1; wl_display_cancel_read(p->dpy); return 0; }
	long long now = vwin_now_ms(), due = -1;
	if (p->wake_at && (due < 0 || p->wake_at < due)) due = p->wake_at;
	if (p->part_at && (due < 0 || p->part_at < due)) due = p->part_at;
	if (p->rep_code && p->rep_rate && (due < 0 || p->rep_next < due)) due = p->rep_next;
	*timeout = due < 0 ? -1 : due <= now ? 0 : (int)(due - now);
	return 1;
}

static void vwin_loop_read(struct vwin *w, int readable)
{
	struct priv *p = w->priv;
	if (readable) {
		if (wl_display_read_events(p->dpy) < 0) p->broken = 1;
	} else wl_display_cancel_read(p->dpy);
}

static int vwin_loop_dispatch(struct vwin *w)
{
	struct priv *p = w->priv;
	if (!p->broken && wl_display_dispatch_pending(p->dpy) < 0) p->broken = 1;
	long long now = vwin_now_ms();
	if (p->wake_at && now >= p->wake_at) {
		p->wake_at = 0;
		if (w->ops->timer) w->ops->timer(w);
	}
	if (p->part_at && now >= p->part_at) {
		p->part_at = 0;
		vwin_redraw_rows(w, p->part_at_y0, p->part_at_y1);
	}
	if (p->rep_code && p->rep_rate && now >= p->rep_next) {
		p->rep_next = now + 1000 / p->rep_rate;
		deliver_key(p, p->rep_code);
	}
	/* The picture, once per turn. A picture we could not make because the buffer was busy is retried when its release
	   arrives (that is an event); one asked for while drawing is made at the next event, as it always was. */
	if (wants_picture(p) && !p->quit && !p->broken) { do_draw(p); p->draw_tried = wants_picture(p); }
	if (wl_display_flush(p->dpy) < 0 && errno != EAGAIN) p->broken = 1;
	return !p->quit && !p->broken;
}

void vwin_run(struct vwin *w)
{
	struct priv *p = w->priv;
	for (;;) {
		struct pollfd pf[1 + MAX_FDS];
		int nwatch = 0, nready = 0, timeout;
		if (vwin_loop_prepare(w, &timeout)) {
			pf[0] = (struct pollfd){ wl_display_get_fd(p->dpy), POLLIN, 0 };
			for (int i = 0; i < p->nwatch; i++) pf[1 + i] = (struct pollfd){ p->watches[i].fd, (short)(POLLIN | p->watches[i].out), 0 };
			nwatch = p->nwatch;
			nready = poll(pf, (nfds_t)(1 + nwatch), timeout);
			vwin_loop_read(w, nready > 0 && (pf[0].revents & (POLLIN | POLLERR | POLLHUP)));
		}
		if (!vwin_loop_dispatch(w)) break;
		if (nready > 0) {
			/* a callback may remove watches: look at a copy of the list */
			struct watch copy[MAX_FDS];
			memcpy(copy, p->watches, sizeof copy);
			for (int i = 0; i < nwatch; i++)
				if (pf[1 + i].revents & (POLLIN | POLLOUT | POLLHUP | POLLERR)) copy[i].cb(w, copy[i].fd, copy[i].ud);
			if (wants_picture(p)) p->draw_tried = 0;
		}
	}
}


void vwin_destroy(struct vwin *w)
{
	struct priv *p = w->priv;
	buf_free(&p->buf);
	vk_page_free(p->page);
	free(p->cover[0].pix); free(p->cover[1].pix);
	if (p->frame) wl_callback_destroy(p->frame);
	if (p->seen) wl_callback_destroy(p->seen);
	if (p->drop) voidix_drop_v1_destroy(p->drop);
	if (p->scroll) voidix_scroll_v1_destroy(p->scroll);
	if (p->deco) zxdg_toplevel_decoration_v1_destroy(p->deco);
	xdg_toplevel_destroy(p->top);
	xdg_surface_destroy(p->xs);
	wl_surface_destroy(p->surf);
	/* Our side of the other objects (the connection is closed next, so nothing needs to be sent for them): without this
	   the memory checker reported ten of them at every exit of every app, and a real leak would have been lost among them. */
	struct wl_proxy *rest[] = { (struct wl_proxy *)p->pinch, (struct wl_proxy *)p->gestures, (struct wl_proxy *)p->offer, (struct wl_proxy *)p->src, (struct wl_proxy *)p->dd, (struct wl_proxy *)p->kb,
		(struct wl_proxy *)p->ptr, (struct wl_proxy *)p->dm, (struct wl_proxy *)p->ddm, (struct wl_proxy *)p->seat, (struct wl_proxy *)p->wm,
		(struct wl_proxy *)p->shm, (struct wl_proxy *)p->comp, (struct wl_proxy *)p->reg };
	for (size_t i = 0; i < sizeof rest / sizeof rest[0]; i++) if (rest[i]) wl_proxy_destroy(rest[i]);
	wl_display_disconnect(p->dpy);
	vk_font_close(w->font);
	if (p->look_fd >= 0) close(p->look_fd);
	free(p->clip);
	free(p);
	free(w);
}
