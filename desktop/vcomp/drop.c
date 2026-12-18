/* Files keeps its normal grab, including folder moves. Only a real Files
   client can initiate an open. Never trust a window's self-reported app id. */
#include "srv_priv.h"
#include "voidix-drop-v1-server-protocol.h"
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct drop_peer {
	struct wl_list link;
	struct srv *srv;
	struct wl_resource *res;
	char id[64];
	uint32_t token;
	int empty;
};

static void highlight(struct seat *st, struct drop_peer *to)
{
	if (st->drop_hover == to) return;
	if (st->drop_hover) voidix_drop_v1_send_highlight(st->drop_hover->res, 0);
	st->drop_hover = to;
	if (to) voidix_drop_v1_send_highlight(to->res, 1);
}

void drop_cancel(struct srv *s)
{
	highlight(&s->seat, NULL);
	s->seat.drop_from = NULL;
}

void drop_pick(struct srv *s, int release)
{
	struct seat *st = &s->seat;
	struct drop_peer *from = st->drop_from;
	if (!from) return;
	struct surface *sf = seat_pick(s, st->px, st->py, NULL, NULL);
	struct window *w = sf ? surface_window(sf) : NULL;
	struct drop_peer *to = NULL;
	char id[64] = "";
	if (w && sf->client != wl_resource_get_client(from->res)) {
		if (w->xw) xwl_app_id(w, id, sizeof id);
		else apps_client_id(sf->client, id, sizeof id);
		if (strcmp(id, st->drop_app) && strcmp(id, st->drop_alt)) id[0] = 0;
		if (id[0]) {
			struct drop_peer *p;
			wl_list_for_each(p, &st->drop_peers, link)
				if (wl_resource_get_client(p->res) == sf->client && !strcmp(p->id, id)) { to = p; break; }
		}
	}
	if (!release) { highlight(st, to); return; }
	/* Files gets this before the ordinary button-up. A sandbox copy may finish
	   later, so identify this specific receiving connection with a one-use token. */
	if (w && sf->client != wl_resource_get_client(from->res)) {
		uint32_t token = 0;
		if (to && to->empty) to->token = token = srv_next_serial(s);
		voidix_drop_v1_send_destination(from->res, id, token);
	}
	drop_cancel(s);
}

static void begin(struct wl_client *c, struct wl_resource *r, uint32_t serial, const char *app, const char *alternate)
{
	struct drop_peer *p = wl_resource_get_user_data(r);
	struct seat *st = &p->srv->seat;
	if (strcmp(p->id, "files") || !st->ptr_focus || st->ptr_focus->client != c ||
	    !st->kb_focus || st->kb_focus->client != c || st->buttons_down != 1 ||
	    st->last_button != BTN_LEFT || serial != st->left_serial || st->wm_grab) return;
	st->drop_from = p;
	snprintf(st->drop_app, sizeof st->drop_app, "%s", app);
	snprintf(st->drop_alt, sizeof st->drop_alt, "%s", alternate);
	drop_pick(p->srv, 0);
}

static void cancel(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct drop_peer *p = wl_resource_get_user_data(r);
	if (p->srv->seat.drop_from == p) drop_cancel(p->srv);
}

static void ready(struct wl_client *c, struct wl_resource *r, uint32_t empty)
{
	(void)c;
	struct drop_peer *p = wl_resource_get_user_data(r);
	p->empty = !!empty;
}

static void deliver(struct wl_client *c, struct wl_resource *r, uint32_t token, const char *app, const char *path)
{
	(void)c;
	struct drop_peer *from = wl_resource_get_user_data(r), *p;
	struct srv *s = from->srv;
	if (strcmp(from->id, "files") || !token || path[0] != '/') return;
	wl_list_for_each(p, &s->seat.drop_peers, link) {
		if (p->token != token || strcmp(p->id, app)) continue;
		p->token = 0;
		if (!p->empty) break;
		struct window *w;
		wl_list_for_each(w, &s->windows, link) {
			if (!w->mapped || !w->surf || w->surf->client != wl_resource_get_client(p->res)) continue;
			p->empty = 0;
			voidix_drop_v1_send_open(p->res, path);
			if (!s->screen_away && !w->minimized && s->seat.kb_focus &&
			    s->seat.kb_focus->client == c) seat_focus_window(s, w);
			return;
		}
		break;
	}
	voidix_drop_v1_send_fallback(r, app, path);
}

static void destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct voidix_drop_v1_interface ops = { destroy, ready, begin, cancel, deliver };

static void gone(struct wl_resource *r)
{
	struct drop_peer *p = wl_resource_get_user_data(r);
	cancel(NULL, r);
	if (p->srv->seat.drop_hover == p) p->srv->seat.drop_hover = NULL;
	wl_list_remove(&p->link);
	free(p);
}

static void bind_drop(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
	struct srv *s = data;
	struct drop_peer *p = calloc(1, sizeof *p);
	if (!p || !(p->res = wl_resource_create(c, &voidix_drop_v1_interface, version, id))) {
		free(p);
		wl_client_post_no_memory(c);
		return;
	}
	p->srv = s;
	apps_client_id(c, p->id, sizeof p->id);
	wl_list_insert(&s->seat.drop_peers, &p->link);
	wl_resource_set_implementation(p->res, &ops, p, gone);
}

int drop_init(struct srv *s)
{
	wl_list_init(&s->seat.drop_peers);
	return wl_global_create(s->display, &voidix_drop_v1_interface, 1, s, bind_drop) ? 0 : -1;
}
