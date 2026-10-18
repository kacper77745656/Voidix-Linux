/* Panels: a Wayland surface with the panel role, its two shared-memory buffers, and what to draw. See shell.h.
   A panel is drawn completely whenever it is dirty, at most once per turn of the event loop. */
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

static void free_buffers(struct panel *p)
{
	for (int i = 0; i < 2; i++) {
		if (p->b[i].buf) wl_buffer_destroy(p->b[i].buf);
		p->b[i] = (struct pbuf){ 0 };
	}
	if (p->map) munmap(p->map, p->map_size);
	p->map = NULL;
	p->bw = p->bh = 0;
}

static int make_buffers(struct panel *p, int pw, int ph)
{
	free_buffers(p);
	size_t stride = (size_t)pw * 4, one = stride * (size_t)ph, total = one * 2;
	int fd = memfd_create("vshell-panel", MFD_CLOEXEC);
	if (fd < 0) return -1;
	if (ftruncate(fd, (off_t)total)) { close(fd); return -1; }
	void *m = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED) { close(fd); return -1; }
	struct wl_shm_pool *pool = wl_shm_create_pool(p->sh->shm, fd, (int32_t)total);
	for (int i = 0; i < 2; i++) {
		p->b[i].p = p;
		p->b[i].pix = (uint32_t *)((char *)m + (size_t)i * one);
		p->b[i].buf = wl_shm_pool_create_buffer(pool, (int32_t)((size_t)i * one), pw, ph, (int32_t)stride, WL_SHM_FORMAT_ARGB8888);
		wl_buffer_add_listener(p->b[i].buf, &buffer_listener, &p->b[i]);
	}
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

void panel_destroy(struct panel *p)
{
	if (!p) return;
	struct shell *sh = p->sh;
	if (sh->ptr_panel == p) sh->ptr_panel = NULL;
	if (sh->kbd_panel == p) { sh->kbd_panel = NULL; sh->rep_code = 0; }
	if (sh->grab_panel == p) sh->grab_panel = NULL;
	voidix_panel_destroy(p->vp);
	wl_surface_destroy(p->surf);
	free_buffers(p);
	free(p);
}

void panel_resize(struct panel *p, int w, int h)
{
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	int s = p->sh->scale;
	if (w == p->w && h == p->h && p->bw == w * s && p->bh == h * s) return;
	p->w = w;
	p->h = h;
	make_buffers(p, w * s, h * s);
	p->dirty = 1;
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
	if (!p->dirty || !p->map) return;
	struct pbuf *b = !p->b[0].busy ? &p->b[0] : !p->b[1].busy ? &p->b[1] : NULL;
	if (!b) return;                     /* both are with the compositor: try again next turn */
	if (p->pend_move) {
		voidix_panel_set_position(p->vp, p->pend_x, p->pend_y, (uint32_t)p->pend_animate);
		p->x = p->pend_x;
		p->y = p->pend_y;
		p->pend_move = 0;
	}
	struct vk_canvas c = { p->bw, p->bh, b->pix };
	vk_clear(&c);
	if (p->ops->draw) p->ops->draw(p, &c);
	wl_surface_attach(p->surf, b->buf, 0, 0);
	wl_surface_damage_buffer(p->surf, 0, 0, p->bw, p->bh);
	wl_surface_commit(p->surf);
	b->busy = 1;
	p->dirty = 0;
}

void panel_flush_all(struct shell *sh)
{
	struct panel *all[96];
	int n = 0;
	struct panel *mine[] = { sh->bar.mid, sh->bar.right, sh->home.p, sh->quick.p, sh->ctx.p, sh->cards.level, sh->cards.more };
	for (size_t i = 0; i < sizeof mine / sizeof *mine && n < 96; i++) if (mine[i]) all[n++] = mine[i];
	for (int i = 0; i < MAX_CARDS && n < 96; i++) if (sh->cards.c[i].used && sh->cards.c[i].p) all[n++] = sh->cards.c[i].p;
	for (int i = 0; i < n; i++) panel_flush(all[i]);
}

void panel_show(struct panel *p, unsigned effect)
{
	if (p->shown) return;
	p->dirty = 1;
	panel_flush(p);                     /* the content is there before the panel is */
	voidix_panel_show(p->vp, effect);
	p->shown = 1;
}

void panel_hide(struct panel *p, unsigned effect)
{
	if (!p->shown) return;
	voidix_panel_hide(p->vp, effect);
	p->shown = 0;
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

/* The text, or the start of it with "..." (an ellipsis) when it is wider than maxw (logical). */
static const char *fit(struct shell *sh, int weight, int px, const char *s, float maxw, char *tmp, size_t n)
{
	int lim = (int)(maxw * (float)sh->scale + 0.5f);
	if (lim <= 0 || vk_text_width(sh->font, weight, px, s) <= lim) return s;
	snprintf(tmp, n - 4, "%s", s);
	size_t len = strlen(tmp);
	while (len > 0) {
		len--;
		while (len > 0 && ((unsigned char)tmp[len] & 0xc0) == 0x80) len--;       /* whole UTF-8 characters */
		memcpy(tmp + len, "\xe2\x80\xa6", 4);                                    /* the ellipsis and the end of the string */
		if (vk_text_width(sh->font, weight, px, tmp) <= lim) return tmp;
	}
	return "\xe2\x80\xa6";
}

int draw_text(struct shell *sh, struct vk_canvas *c, int weight, int px_logical, float x, float top, float box_h, const char *s,
              uint32_t col, float maxw)
{
	int sc = sh->scale;
	char tmp[512];
	s = fit(sh, weight, px_logical * sc, s, maxw, tmp, sizeof tmp);
	int w = vk_text(c, sh->font, weight, px_logical * sc, (int)(x * (float)sc + 0.5f), (int)(top * (float)sc + 0.5f),
	                (int)(box_h * (float)sc + 0.5f), s, col, (int)(maxw * (float)sc + 0.5f));
	return (w + sc - 1) / sc;
}
