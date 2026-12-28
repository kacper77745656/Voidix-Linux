/* xclient: a small X11 app for the XWayland tests (tests/xwayland/run.sh). It opens a red 400x300 window titled
   "xtest window" that understands WM_DELETE_WINDOW, and after a second a green 200x100 menu-like window (override-redirect)
   at 100,100. It prints what happens to it, one line each, and ends when it is asked to close (or after 40 s):
     configure X Y W H | focus in | focus out | button B X Y | key CODE | delete | menu shown
   usage: DISPLAY=:N xclient
   With --app it is the "X11 test window" of the laptop test package (tests/xwayland/kit): an 800x500 window titled
   "X11 test window" that shows what to try, never times out, opens the green menu where the right button is pressed (a
   click anywhere closes it), and has the clipboard: c copies a line of text, v pastes (into the window's title). What it
   does is printed as above, plus: copied | pasted TEXT | nothing to paste | clipboard given away.
   With --game TITLE NUMBER W H [late] [grow] [deaf] it is a program Steam started (tests/xwayland/game.sh): a W x H window with
   STEAM_GAME = NUMBER; late: the number comes a second after the window; grow: it opens 800x600 and asks for W x H 1.5 s
   later; deaf: it hangs when asked to close (it said it answers _NET_WM_PING, and does not). */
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

static const char *const help[] = {
	"X11 test window (XWayland)",
	"",
	"Move it, resize it, maximise it, minimise it and close it like any window.",
	"Right click: a small green menu where you clicked (a click here closes it).",
	"c: copy the line \"Copied from the X11 test window\" to the clipboard.",
	"v: paste the clipboard; it is shown in this window's title.",
	"Try copying in Writer and pressing v here, or pressing c here and pasting",
	"in Writer.",
};

static void set_title(xcb_connection_t *c, xcb_window_t w, xcb_atom_t utf8, xcb_atom_t net_name, const char *t)
{
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, (uint32_t)strlen(t), t);
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, net_name, utf8, 8, (uint32_t)strlen(t), t);
}

int main(int argc, char **argv)
{
	int app = argc > 1 && !strcmp(argv[1], "--app"), game = argc > 5 && !strcmp(argv[1], "--game");
	int late = 0, grow = 0, deaf = 0, gw = game ? atoi(argv[4]) : 0, gh = game ? atoi(argv[5]) : 0;
	uint32_t number = game ? (uint32_t)atoi(argv[3]) : 0;
	for (int i = 6; game && i < argc; i++) {
		if (!strcmp(argv[i], "late")) late = 1;
		else if (!strcmp(argv[i], "grow")) grow = 1;
		else if (!strcmp(argv[i], "deaf")) deaf = 1;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	xcb_connection_t *c = xcb_connect(NULL, NULL);
	if (xcb_connection_has_error(c)) { printf("cannot connect\n"); return 1; }
	xcb_screen_t *scr = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
	printf("screen %dx%d\n", scr->width_in_pixels, scr->height_in_pixels);
	xcb_atom_t utf8 = atom(c, "UTF8_STRING"), net_name = atom(c, "_NET_WM_NAME"), clip = atom(c, "CLIPBOARD");
	xcb_atom_t targets = atom(c, "TARGETS"), text = atom(c, "TEXT"), pasted_prop = atom(c, "XTEST_PASTE");
	xcb_window_t w = xcb_generate_id(c);
	uint32_t vals[2] = { app ? 0x7a2a2a : 0xcc3333, XCB_EVENT_MASK_KEY_PRESS | XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_STRUCTURE_NOTIFY |
	                     XCB_EVENT_MASK_FOCUS_CHANGE | (app ? XCB_EVENT_MASK_EXPOSURE : 0) };
	xcb_create_window(c, XCB_COPY_FROM_PARENT, w, scr->root, 0, 0, (uint16_t)(app || grow ? 800 : game ? gw : 400),
	                  (uint16_t)(app ? 500 : grow ? 600 : game ? gh : 300), 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
	                  scr->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK, vals);
	xcb_atom_t steam_game = atom(c, "STEAM_GAME");
	if (game && !late) xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, steam_game, XCB_ATOM_CARDINAL, 32, 1, &number);
	if (app || game) set_title(c, w, utf8, net_name, game ? argv[2] : "X11 test window");
	else xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8, 12, "xtest window");
	/* The text: the X server's built-in font "fixed", drawn in white. */
	xcb_gcontext_t gc = XCB_NONE;
	if (app) {
		xcb_font_t font = xcb_generate_id(c);
		xcb_open_font(c, font, 5, "fixed");
		gc = xcb_generate_id(c);
		uint32_t gv[3] = { 0xffffff, 0x7a2a2a, font };
		xcb_create_gc(c, gc, w, XCB_GC_FOREGROUND | XCB_GC_BACKGROUND | XCB_GC_FONT, gv);
	}
	static const char copy_text[] = "Copied from the X11 test window";
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8, 12, "xtest\0Xtest\0");
	xcb_atom_t protos = atom(c, "WM_PROTOCOLS"), del = atom(c, "WM_DELETE_WINDOW");
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, protos, XCB_ATOM_ATOM, 32, deaf ? 2 : 1,
	                    (xcb_atom_t[2]){ del, atom(c, "_NET_WM_PING") });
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
			case XCB_EXPOSE:
				if (gc != XCB_NONE)
					for (size_t i = 0; i < sizeof help / sizeof help[0]; i++)
						xcb_image_text_8(c, (uint8_t)strlen(help[i]), w, gc, 20, (int16_t)(30 + 18 * i), help[i]);
				xcb_flush(c);
				break;
			case XCB_FOCUS_IN: printf("focus in\n"); break;
			case XCB_FOCUS_OUT: printf("focus out\n"); break;
			case XCB_BUTTON_PRESS: {
				xcb_button_press_event_t *e = (void *)ev;
				printf("button %d %d %d\n", e->detail, e->event_x, e->event_y);
				if (!app) break;
				if (menu != XCB_NONE) { xcb_destroy_window(c, menu); menu = XCB_NONE; printf("menu closed\n"); }
				else if (e->detail == 3) {
					menu = xcb_generate_id(c);
					uint32_t mv[2] = { 0x33cc33, 1 };
					xcb_create_window(c, XCB_COPY_FROM_PARENT, menu, scr->root, e->root_x, e->root_y, 300, 160, 0,
					                  XCB_WINDOW_CLASS_INPUT_OUTPUT, scr->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT, mv);
					xcb_map_window(c, menu);
					printf("menu shown\n");
				}
				xcb_flush(c);
				break;
			}
			case XCB_KEY_PRESS: {
				xcb_key_press_event_t *e = (void *)ev;
				printf("key %d\n", e->detail);
				if (app && e->detail == 54) {                 /* c */
					xcb_set_selection_owner(c, w, clip, e->time);
					printf("copied\n");
				} else if (app && e->detail == 55) {          /* v */
					xcb_convert_selection(c, w, clip, utf8, pasted_prop, e->time);
				}
				xcb_flush(c);
				break;
			}
			case XCB_SELECTION_REQUEST: {                    /* someone pastes what we copied */
				xcb_selection_request_event_t *e = (void *)ev;
				xcb_atom_t prop = e->property != XCB_NONE ? e->property : e->target;
				if (e->target == targets) {
					xcb_atom_t t[4] = { targets, utf8, text, XCB_ATOM_STRING };
					xcb_change_property(c, XCB_PROP_MODE_REPLACE, e->requestor, prop, XCB_ATOM_ATOM, 32, 4, t);
				} else if (e->target == utf8 || e->target == text || e->target == XCB_ATOM_STRING) {
					xcb_change_property(c, XCB_PROP_MODE_REPLACE, e->requestor, prop, e->target == XCB_ATOM_STRING ? XCB_ATOM_STRING : utf8, 8,
					                    sizeof copy_text - 1, copy_text);
				} else prop = XCB_NONE;
				xcb_selection_notify_event_t n = { .response_type = XCB_SELECTION_NOTIFY, .time = e->time, .requestor = e->requestor,
				                                   .selection = e->selection, .target = e->target, .property = prop };
				xcb_send_event(c, 0, e->requestor, XCB_EVENT_MASK_NO_EVENT, (const char *)&n);
				xcb_flush(c);
				break;
			}
			case XCB_SELECTION_CLEAR: printf("clipboard given away\n"); break;
			case XCB_SELECTION_NOTIFY: {                     /* what we asked to paste */
				xcb_selection_notify_event_t *e = (void *)ev;
				if (e->property == XCB_NONE) { printf("nothing to paste\n"); set_title(c, w, utf8, net_name, "X11 test window - nothing to paste"); xcb_flush(c); break; }
				xcb_get_property_reply_t *r = xcb_get_property_reply(c, xcb_get_property(c, 1, w, e->property, XCB_GET_PROPERTY_TYPE_ANY, 0, 64), NULL);
				char t[300], s[260];
				int n = r ? xcb_get_property_value_length(r) : 0;
				if (n > 255) n = 255;
				if (n > 0) memcpy(s, xcb_get_property_value(r), (size_t)n);
				s[n] = 0;
				for (int i = 0; i < n; i++) if ((unsigned char)s[i] < 32) s[i] = ' ';
				free(r);
				printf("pasted %s\n", s);
				snprintf(t, sizeof t, "X11 test window - pasted: %s", s);
				set_title(c, w, utf8, net_name, t);
				xcb_flush(c);
				break;
			}
			case XCB_CLIENT_MESSAGE: {
				xcb_client_message_event_t *e = (void *)ev;
				if (e->type == protos && e->data.data32[0] == del) {
					printf("delete\n");
					if (deaf) break;
					free(ev);
					xcb_disconnect(c);
					return 0;
				}
				break;
			}
			default: break;
			}
			free(ev);
		}
		if (xcb_connection_has_error(c)) { printf("connection lost\n"); return 1; }
		long now = ms() - start;
		if (late && now >= 1000) {
			late = 0;
			xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, steam_game, XCB_ATOM_CARDINAL, 32, 1, &number);
			xcb_flush(c);
		}
		if (grow && now >= 1500) {
			uint32_t size[2] = { (uint32_t)gw, (uint32_t)gh };
			grow = 0;
			xcb_configure_window(c, w, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, size);
			xcb_flush(c);
		}
		if (!app && !game && now >= 1000 && menu == XCB_NONE) {
			menu = xcb_generate_id(c);
			uint32_t mv[2] = { 0x33cc33, 1 };
			xcb_create_window(c, XCB_COPY_FROM_PARENT, menu, scr->root, 100, 100, 200, 100, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
			                  scr->root_visual, XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT, mv);
			xcb_map_window(c, menu);
			xcb_flush(c);
			printf("menu shown\n");
		}
		if (!app && now > 40000) { printf("timeout\n"); return 1; }
		poll(&p, 1, 100);
	}
}
