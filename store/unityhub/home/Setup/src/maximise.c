/* Opens Unity's main window maximised, as Voidix does with its own apps. Without this Unity comes back a little lower and
   shorter at every start (it remembers its height without the menu bar). Started by bin/run just before Unity: it waits for
   the window without polling, asks for it to be maximised once, and ends. It ends after 2 minutes in any case.
   Build: gcc -O2 -Wall -o ../../App/bin/maximise maximise.c -lxcb */
#define _GNU_SOURCE
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

static xcb_connection_t *c;
static xcb_window_t root;

static xcb_atom_t atom(const char *n)
{
	xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, (uint16_t)strlen(n), n), NULL);
	xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
	free(r);
	return a;
}

/* The editor's main window: its title ends in "... - Unity 6.3 LTS (6000.3.31f1)", and it is on the screen. */
static int is_main(xcb_window_t w, xcb_atom_t name)
{
	xcb_get_property_cookie_t pc = xcb_get_property(c, 0, w, name, XCB_ATOM_ANY, 0, 128);
	xcb_get_window_attributes_cookie_t ac = xcb_get_window_attributes(c, w);
	xcb_get_property_reply_t *p = xcb_get_property_reply(c, pc, NULL);
	xcb_get_window_attributes_reply_t *a = xcb_get_window_attributes_reply(c, ac, NULL);
	int yes = p && a && !a->override_redirect && a->map_state == XCB_MAP_STATE_VIEWABLE &&
	          memmem(xcb_get_property_value(p), (size_t)xcb_get_property_value_length(p), " - Unity 6", 10) != NULL;
	free(p);
	free(a);
	return yes;
}

int main(void)
{
	alarm(120);
	c = xcb_connect(NULL, NULL);
	if (xcb_connection_has_error(c)) return 1;
	root = xcb_setup_roots_iterator(xcb_get_setup(c)).data->root;
	xcb_atom_t name = atom("_NET_WM_NAME"), state = atom("_NET_WM_STATE");
	xcb_atom_t vert = atom("_NET_WM_STATE_MAXIMIZED_VERT"), horz = atom("_NET_WM_STATE_MAXIMIZED_HORZ");
	uint32_t mask = XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, prop = XCB_EVENT_MASK_PROPERTY_CHANGE;
	xcb_change_window_attributes(c, root, XCB_CW_EVENT_MASK, &mask);
	xcb_flush(c);
	xcb_generic_event_t *e;
	while ((e = xcb_wait_for_event(c))) {
		xcb_window_t w = XCB_NONE;
		int t = e->response_type & 0x7f;
		if (t == XCB_MAP_NOTIFY) {
			w = ((xcb_map_notify_event_t *)e)->window;
			xcb_change_window_attributes(c, w, XCB_CW_EVENT_MASK, &prop);   /* its title may come later */
		} else if (t == XCB_PROPERTY_NOTIFY && ((xcb_property_notify_event_t *)e)->atom == name) {
			w = ((xcb_property_notify_event_t *)e)->window;
		}
		free(e);
		if (w == XCB_NONE || !is_main(w, name)) { xcb_flush(c); continue; }
		usleep(300000);                                    /* its first picture: Voidix shows the window from then on */
		xcb_client_message_event_t m = { .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = w, .type = state };
		m.data.data32[0] = 1;                              /* add */
		m.data.data32[1] = vert;
		m.data.data32[2] = horz;
		m.data.data32[3] = 1;
		xcb_send_event(c, 0, root, XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT, (const char *)&m);
		xcb_flush(c);
		free(xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL));   /* (it has arrived) */
		break;
	}
	xcb_disconnect(c);
	return 0;
}
