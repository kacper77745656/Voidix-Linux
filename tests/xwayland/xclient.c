/* xclient: a small X11 app for the XWayland tests (tests/xwayland/run.sh). It opens a red 400x300 window titled
   "xtest window" that understands WM_DELETE_WINDOW, and after a second a green 200x100 menu-like window (override-redirect)
   at 100,100. It prints what happens to it, one line each, and ends when it is asked to close (or after 40 s):
     configure X Y W H | focus in | focus out | button B X Y | key CODE | delete | menu shown
   usage: DISPLAY=:N xclient */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <xcb/xcb.h>

static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }

static xcb_atom_t atom(xcb_connection_t *c, const char *n)
{
	xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, (uint16_t)strlen(n), n), NULL);
	xcb_atom_t a = r ? r->atom : XCB_NONE;
	free(r);
	return a;
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	xcb_connection_t *c = xcb_connect(NULL, NULL);
	if (xcb_connection_has_error(c)) { printf("cannot connect\n"); return 1; }
	xcb_screen_t *scr = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
	printf("screen %dx%d\n", scr->width_in_pixels, scr->height_in_pixels);
	xcb_window_t w = xcb_generate_id(c);
	uint32_t vals[2] = { 0xcc3333, XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_FOCUS_CHANGE };
	xcb_create_window(c, XCB_COPY_FROM_PARENT, w, scr->root, 0, 0, 400, 300, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, scr->root_visual,
	                  XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, vals);
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, 12, "xtest window");
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, 12, "xtest\0Xtest\0");
	xcb_atom_t protos = atom(c, "WM_PROTOCOLS"), del = atom(c, "WM_DELETE_WINDOW");
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, protos, XCB_ATOM_ATOM, 32, 1, &del);
	xcb_map_window(c, w);
	xcb_flush(c);
	xcb_window_t menu = XCB_NONE;
	long start = ms();
	struct pollfd p = { xcb_get_file_descriptor(c), POLLIN, 0 };
	for (;;) {
		xcb_generic_event_t *ev;
		while ((ev = xcb_poll_for_event(c))) {
			switch (ev->response_type & 0x7f) {
			case XCB_CONFIGURE_NOTIFY: {
				xcb_configure_notify_event_t *e = (void *)ev;
				if (e->window == w) printf("configure %d %d %d %d\n", e->x, e->y, e->width, e->height);
				break;
			}
			case XCB_FOCUS_IN: printf("focus in\n"); break;
			case XCB_FOCUS_OUT: printf("focus out\n"); break;
			case XCB_BUTTON_PRESS: { xcb_button_press_event_t *e = (void *)ev; printf("button %d %d %d\n", e->detail, e->event_x, e->event_y); break; }
			case XCB_KEY_PRESS: { xcb_key_press_event_t *e = (void *)ev; printf("key %d\n", e->detail); break; }
			case XCB_CLIENT_MESSAGE: {
				xcb_client_message_event_t *e = (void *)ev;
				if (e->type == protos && e->data.data32[0] == del) { printf("delete\n"); free(ev); xcb_disconnect(c); return 0; }
				break;
			}
			default: break;
			}
			free(ev);
		}
		if (xcb_connection_has_error(c)) { printf("connection lost\n"); return 1; }
		long now = ms() - start;
		if (now >= 1000 && menu == XCB_NONE) {
			menu = xcb_generate_id(c);
			uint32_t mv[2] = { 0x33cc33, 1 };
			xcb_create_window(c, XCB_COPY_FROM_PARENT, menu, scr->root, 100, 100, 200, 100, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
			                  scr->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT, mv);
			xcb_map_window(c, menu);
			xcb_flush(c);
			printf("menu shown\n");
		}
		if (now > 40000) { printf("timeout\n"); return 1; }
		poll(&p, 1, 100);
	}
}
