/* voidix_scroll_v1 (protocol/voidix-scroll-v1.xml, 2026-11-22): an app says that rows of its next picture are the last
   picture's rows moved, so the compositor moves its own copy instead of taking the whole picture again (maintainer: scrolling a
   maximised Terminal kept the GPU at 40 %). The request only sets pending state of the surface; take_picture (srv.c) uses
   it at the commit, or ignores it and takes the rows from the buffer. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "voidix-scroll-v1-server-protocol.h"

static void sc_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void sc_moved(struct wl_client *c, struct wl_resource *r, struct wl_resource *surface, int32_t y, int32_t h, int32_t dy)
{
	(void)r;
	if (!surface || wl_resource_get_client(surface) != c) return;      /* only its own surfaces */
	struct surface *s = wl_resource_get_user_data(surface);
	if (!s) return;
	s->p.mv_set = 1;
	s->p.mv_y = y;
	s->p.mv_h = h;
	s->p.mv_dy = dy;
}

static const struct voidix_scroll_v1_interface sc_impl = { sc_destroy, sc_moved };

static void sc_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	(void)data;
	struct wl_resource *r = wl_resource_create(client, &voidix_scroll_v1_interface, (int)(version < 1 ? version : 1), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &sc_impl, NULL, NULL);
	srv_client_set_ours(client);                    /* (only our own apps know this protocol: vwin.c) */
}

int scroll_init(struct srv *s)
{
	return wl_global_create(s->display, &voidix_scroll_v1_interface, 1, s, sc_bind) ? 0 : -1;
}

/* Where buffer row y of the surface's picture lies in its texture: rows of the ring band are kept turned round by ring_off. */
int surface_tex_row(const struct surface *s, int y)
{
	if (s->ring_h <= 0 || y < s->ring_y || y >= s->ring_y + s->ring_h) return y;
	return s->ring_y + (y - s->ring_y + s->ring_off) % s->ring_h;
}

/* Buffer rows y0 .. y1 - 1 as at most 4 runs that lie together in the texture: out[i] = { first buffer row, rows, texture
   row of the first }. */
int surface_tex_runs(const struct surface *s, int y0, int y1, int out[][3])
{
	int cut[5], nc = 0, n = 0;
	if (s->ring_h > 0) {
		cut[nc++] = s->ring_y;
		if (s->ring_off) cut[nc++] = s->ring_y + s->ring_h - s->ring_off;       /* where the texture rows wrap round */
		cut[nc++] = s->ring_y + s->ring_h;
	}
	int a = y0;
	while (a < y1 && n < 4) {
		int b = y1;
		for (int i = 0; i < nc; i++) if (cut[i] > a && cut[i] < b) b = cut[i];
		out[n][0] = a; out[n][1] = b - a; out[n][2] = surface_tex_row(s, a);
		n++;
		a = b;
	}
	return n;
}
