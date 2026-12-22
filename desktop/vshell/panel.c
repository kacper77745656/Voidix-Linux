/* Panels: a Wayland surface with the panel role, its shared-memory buffer, and what to draw. See shell.h.
   A panel that is shown is drawn completely whenever it is dirty, at most once per turn of the event loop. */
#define _GNU_SOURCE
#include "shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static void buffer_release(void *data, struct wl_buffer *buf)
{
	(void)buf;
	struct pbuf *b = data;
	b->busy = 0;
}

static const struct wl_buffer_listener buffer_listener = { buffer_release };

static void panel_dismissed(void *data, struct voidix_panel *vp)
{
	(void)vp;
	struct panel *p = data;
	p->grabbed = 0;
	if (p->sh->grab_panel == p) p->sh->grab_panel = NULL;
	if (p->ops->dismissed) p->ops->dismissed(p);
}

static const struct voidix_panel_listener panel_listener = { .dismissed = panel_dismissed };

static void free_buffer(struct panel *p)
{
	if (p->b.buf) wl_buffer_destroy(p->b.buf);
	p->b = (struct pbuf){ 0 };
	vk_dmg_free(&p->dmg);
	if (p->map) munmap(p->map, p->map_size);
	p->map = NULL;
	p->bw = p->bh = 0;
}

/* One buffer for each panel (review 2026-11; there were two): the compositor copies a panel's picture when it is committed and
   gives the buffer back at once, so the next picture can be drawn into the same one. */
static int make_buffer(struct panel *p, int pw, int ph)
{
	free_buffer(p);
	size_t stride = (size_t)pw * 4, total = stride * (size_t)ph;
	int fd = memfd_create("vshell-panel", MFD_CLOEXEC);
	if (fd < 0) return -1;
	if (ftruncate(fd, (off_t)total)) { close(fd); return -1; }
	void *m = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED) { close(fd); return -1; }
	struct wl_shm_pool *pool = wl_shm_create_pool(p->sh->shm, fd, (int32_t)total);
	p->b.p = p;
	p->b.pix = m;
	p->b.buf = wl_shm_pool_create_buffer(pool, 0, pw, ph, (int32_t)stride, WL_SHM_FORMAT_ARGB8888);
	wl_buffer_add_listener(p->b.buf, &buffer_listener, &p->b);
	wl_shm_pool_destroy(pool);
	close(fd);
	p->map = m;
	p->map_size = total;
	p->bw = pw;
	p->bh = ph;
	return 0;
}

struct panel *panel_new(struct shell *sh, int layer, const struct panel_ops *ops, void *data)
{
	struct panel *p = calloc(1, sizeof *p);
	if (!p) return NULL;
	p->sh = sh;
	p->layer = layer;
	p->ops = ops;
	p->data = data;
	p->surf = wl_compositor_create_surface(sh->comp);
	wl_surface_set_user_data(p->surf, p);
	wl_surface_set_buffer_scale(p->surf, sh->scale);
	p->vp = voidix_shell_get_panel(sh->vs, p->surf, (uint32_t)layer);
	voidix_panel_add_listener(p->vp, &panel_listener, p);
	return p;
}

static void frame_ready(void *data, struct wl_callback *cb, uint32_t time)
{
	(void)time;
	struct panel *p = data;
	wl_callback_destroy(cb);
	p->frame = NULL;
	panel_damage(p);
}

void panel_next_frame(struct panel *p)
{
	static const struct wl_callback_listener listener = { frame_ready };
	if (p->frame) return;
	p->frame = wl_surface_frame(p->surf);
	if (p->frame) wl_callback_add_listener(p->frame, &listener, p);
}

static void cancel_frame(struct panel *p)
{
	if (p->frame) wl_callback_destroy(p->frame);
	p->frame = NULL;
}

void panel_destroy(struct panel *p)
{
	if (!p) return;
	struct shell *sh = p->sh;
	if (sh->ptr_panel == p) sh->ptr_panel = NULL;
	if (sh->kbd_panel == p) { sh->kbd_panel = NULL; sh->rep_code = 0; }
	if (sh->grab_panel == p) sh->grab_panel = NULL;
	cancel_frame(p);
	voidix_panel_destroy(p->vp);
	wl_surface_destroy(p->surf);
	free_buffer(p);
	free(p);
}

void panel_resize(struct panel *p, int w, int h)
{
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	if (w == p->w && h == p->h) return;
	p->w = w;
	p->h = h;
	p->dirty = 1;                       /* the buffer of the new size is made when the panel is next drawn */
}

void panel_move(struct panel *p, int x, int y, int animate)
{
	if (x == p->x && y == p->y && !p->pend_move) return;
	p->pend_x = x;
	p->pend_y = y;
	p->pend_animate = animate;
	p->pend_move = 1;
	p->dirty = 1;                       /* set_position takes effect with the next commit */
}

void panel_damage(struct panel *p)
{
	p->dirty = 1;
}

void panel_flush(struct panel *p)
{
	/* A hidden panel is not drawn and has no buffer (review 2026-11): the menus, the level bar and, under a full-screen
	   window, the pills cost no memory and no drawing while they are away. It is drawn when it is shown. */
	if (!p->dirty || !p->shown) return;
	if (p->b.busy) return;              /* the buffer is with the compositor: drawn when it comes back (a release event) */
	int s = p->sh->scale;
	if ((!p->map || p->bw != p->w * s || p->bh != p->h * s) && make_buffer(p, p->w * s, p->h * s)) return;
	struct pbuf *b = &p->b;
	int moved = p->pend_move;
	if (p->pend_move) {
		voidix_panel_set_position(p->vp, p->pend_x, p->pend_y, (uint32_t)p->pend_animate);
		p->x = p->pend_x;
		p->y = p->pend_y;
		p->pend_move = 0;
	}
	struct vk_canvas c = { p->bw, p->bh, b->pix, 0 };
	vk_clear(&c);
	if (p->ops->draw) p->ops->draw(p, &c);
	p->dirty = 0;
	/* Only what changed goes to the compositor (2026-12-06, desktop review item 6: the whole panel was sent each time, for the
	   bar's clock once a minute and for every hover): boxes of whole tiles in the rows that changed (vkit/vk_dmg.c). Nothing
	   changed: no picture (a new place still needs a commit to take effect). */
	struct vk_box box[16];                     /* (vcomp takes 16 boxes a picture; more: all of it) */
	int n = vk_dmg_find(&p->dmg, b->pix, p->bw, p->bh, NULL, -1, 0, box, 16);
	if (n == 0) {
		/* Two animation frames can round to the same pixel. */
		if (moved || p->frame) wl_surface_commit(p->surf);
		return;
	}
	wl_surface_attach(p->surf, b->buf, 0, 0);
	if (n < 0) wl_surface_damage_buffer(p->surf, 0, 0, p->bw, p->bh);
	else for (int i = 0; i < n; i++) wl_surface_damage_buffer(p->surf, box[i].x, box[i].y, box[i].w, box[i].h);
	wl_surface_commit(p->surf);
	b->busy = 1;
}

static int panels_of(struct shell *sh, struct panel **all)
{
	int n = 0;
	struct panel *mine[] = { sh->bar.back, sh->bar.mid, sh->bar.right, sh->home.p, sh->quick.p, sh->ctx.p, sh->ask.p, sh->cards.level, sh->cards.more };
	for (size_t i = 0; i < sizeof mine / sizeof *mine && n < 96; i++) if (mine[i]) all[n++] = mine[i];
	for (int i = 0; i < sh->cards.n && n < 96; i++) if (sh->cards.c[i].used && sh->cards.c[i].p) all[n++] = sh->cards.c[i].p;
	return n;
}

void panel_flush_all(struct shell *sh)
{
	struct panel *all[96];
	int n = panels_of(sh, all);
	for (int i = 0; i < n; i++) panel_flush(all[i]);
}

void panel_damage_all(struct shell *sh)          /* new colours (the look): every panel is drawn again */
{
	struct panel *all[96];
	int n = panels_of(sh, all);
	for (int i = 0; i < n; i++) panel_damage(all[i]);
}

void panel_show(struct panel *p, unsigned effect)
{
	if (p->shown) return;
	p->shown = 1;
	p->dirty = 1;
	panel_flush(p);                     /* the content is there before the panel is */
	voidix_panel_show(p->vp, effect);
}

void panel_hide(struct panel *p, unsigned effect)
{
	if (!p->shown) return;
	voidix_panel_hide(p->vp, effect);
	p->shown = 0;
	cancel_frame(p);
	free_buffer(p);                     /* the compositor fades its own copy out, and forgets it when the panel is gone */
}

void panel_grab(struct panel *p)
{
	if (p->grabbed) return;
	if (p->sh->grab_panel && p->sh->grab_panel != p) p->sh->grab_panel->grabbed = 0;      /* the compositor has one grab: the new one replaces it */
	voidix_panel_grab(p->vp);
	p->grabbed = 1;
	p->sh->grab_panel = p;
}

void panel_ungrab(struct panel *p)
{
	if (!p->grabbed) return;
	voidix_panel_ungrab(p->vp);
	p->grabbed = 0;
	if (p->sh->grab_panel == p) p->sh->grab_panel = NULL;
}

/* ---- text in logical sizes ------------------------------------------------------------------------------------------------ */

int text_w(struct shell *sh, int weight, int px_logical, const char *s)
{
	int w = vk_text_width(sh->font, weight, px_logical * sh->scale, s);
	return (w + sh->scale - 1) / sh->scale;
}

int draw_text(struct shell *sh, struct vk_canvas *c, int weight, int px_logical, float x, float top, float box_h, const char *s,
              uint32_t col, float maxw)
{
	int sc = sh->scale;
	/* vk_text cuts text wider than maxw itself, with "..." (review 2026-12-06: this cut it here first, measuring the whole
	   text again for every letter taken off) */
	int w = vk_text(c, sh->font, weight, px_logical * sc, (int)(x * (float)sc + 0.5f), (int)(top * (float)sc + 0.5f),
	                (int)(box_h * (float)sc + 0.5f), s, col, (int)(maxw * (float)sc + 0.5f));
	return (w + sc - 1) / sc;
}
