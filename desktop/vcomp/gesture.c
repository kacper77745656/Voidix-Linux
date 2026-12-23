/* zwp_pointer_gestures_v1 (protocol/pointer-gestures-unstable-v1.xml): two fingers on the touchpad move apart or together, and
   the app under the pointer zooms. A pinch belongs to the surface it began on until the fingers lift, wherever the pointer or
   the windows go meanwhile. Swipes are not sent: an app may ask for them and hears nothing. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "pointer-gestures-unstable-v1-server-protocol.h"

static void destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct zwp_pointer_gesture_pinch_v1_interface pinch_impl = { destroy_req };
static const struct zwp_pointer_gesture_swipe_v1_interface swipe_impl = { destroy_req };

static void unlink_resource(struct wl_resource *r) { wl_list_remove(wl_resource_get_link(r)); }

static void get_swipe(struct wl_client *c, struct wl_resource *res, uint32_t id, struct wl_resource *pointer)
{
	(void)pointer;
	struct wl_resource *r = wl_resource_create(c, &zwp_pointer_gesture_swipe_v1_interface, wl_resource_get_version(res), id);
	if (!r) { wl_client_post_no_memory(c); return; }
	wl_resource_set_implementation(r, &swipe_impl, NULL, NULL);
}

static void get_pinch(struct wl_client *c, struct wl_resource *res, uint32_t id, struct wl_resource *pointer)
{
	(void)pointer;
	struct srv *s = wl_resource_get_user_data(res);
	struct wl_resource *r = wl_resource_create(c, &zwp_pointer_gesture_pinch_v1_interface, wl_resource_get_version(res), id);
	if (!r) { wl_client_post_no_memory(c); return; }
	wl_resource_set_implementation(r, &pinch_impl, s, unlink_resource);
	wl_list_insert(&s->seat.pinches, wl_resource_get_link(r));
}

static const struct zwp_pointer_gestures_v1_interface gestures_impl = { get_swipe, get_pinch, destroy_req, NULL };

static void gestures_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &zwp_pointer_gestures_v1_interface, (int)version, id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &gestures_impl, data, NULL);
}

int gesture_init(struct srv *s)
{
	wl_list_init(&s->seat.pinches);
	return wl_global_create(s->display, &zwp_pointer_gestures_v1_interface, 2, s, gestures_bind) ? 0 : -1;
}

#define FOR_PINCH(res, s, sf) wl_resource_for_each(res, &(s)->seat.pinches) if (wl_resource_get_client(res) == (sf)->client)

void srv_pinch_begin(struct srv *s, int fingers, uint32_t time_ms)
{
	struct seat *st = &s->seat;
	if (st->pinch) srv_pinch_end(s, 1, time_ms);             /* (the end of the last one got lost) */
	st->pinch = st->ptr_focus;
	if (!st->pinch) return;
	struct wl_resource *r;
	uint32_t serial = srv_next_serial(s);
	FOR_PINCH(r, s, st->pinch) zwp_pointer_gesture_pinch_v1_send_begin(r, serial, time_ms, st->pinch->res, (uint32_t)fingers);
	srv_flush(s);
}

/* scale: how far the fingers are apart compared to the begin. rotation: degrees clockwise since the last event. */
void srv_pinch_update(struct srv *s, double dx, double dy, double scale, double rotation, uint32_t time_ms)
{
	struct surface *sf = s->seat.pinch;
	if (!sf) return;
	double k = surface_units(sf);
	struct wl_resource *r;
	FOR_PINCH(r, s, sf) zwp_pointer_gesture_pinch_v1_send_update(r, time_ms, wl_fixed_from_double(dx * k), wl_fixed_from_double(dy * k),
	                                                             wl_fixed_from_double(scale), wl_fixed_from_double(rotation));
	srv_flush(s);
}

void srv_pinch_end(struct srv *s, int cancelled, uint32_t time_ms)
{
	struct surface *sf = s->seat.pinch;
	if (!sf) return;
	s->seat.pinch = NULL;
	struct wl_resource *r;
	uint32_t serial = srv_next_serial(s);
	FOR_PINCH(r, s, sf) zwp_pointer_gesture_pinch_v1_send_end(r, serial, time_ms, cancelled);
	srv_flush(s);
}
