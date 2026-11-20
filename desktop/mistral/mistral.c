/* Mistral, the Voidix web browser (maintainer, 2026-11-15). This file is the browser itself: the window, the tabs row, the address
 * bar and the rules. The web pages are drawn by WebKit (engine_wpe.c; see engine.h).
 *
 * maintainer rules:
 *   - nothing typed is saved: no history, no suggestions from earlier typing, no saved form entries or passwords;
 *   - no location, no bookmarks;
 *   - only cookies and staying signed in are kept (the engine's data folder);
 *   - it opens with an empty page and the address bar ready;
 *   - what is typed into the address bar is an address if it looks like one, and a Brave Search otherwise;
 *   - dark grey ("Charcoal"): the tabs row on top with the window buttons on its right, the address bar below it.
 *
 * Kit 1 (this one): one page. Tabs come with kit 2 (the row already shows the page as its one tab), downloads and ad and
 * tracker blocking with kit 3.
 *
 * Keys: Ctrl+L address bar; Enter loads; Esc leaves the address bar (or stops loading); Ctrl+R / F5 reload; Alt+Left /
 * Alt+Right back / forward. Everything else goes to the page while it has the keys.
 */
#include <glib.h>
#include <glib-unix.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "engine.h"
#include "vui.h"

#define ROW_H 40                              /* the tabs row, logical px */
#define BAR_H 46                              /* the address row */
#define BTN_W 28                              /* a window button's slot (the compositor's size) */
#define BTN_D 18                              /* its round button */
#define EDGE 5                                /* the edge that resizes the window */
#define NAV_W 34                              /* a back / forward / reload button's slot */
#define TAB_W 220

/* Charcoal (see vui_theme_grey for the widgets' colours). */
#define G_ROW      0x1c1c1e                   /* the tabs row */
#define G_BAR      0x242426                   /* the address row and the current tab */
#define G_LINE     0x343437
#define G_TXT      0xe6e6e8
#define G_TXT2     0x8e8e93
#define G_DIM      0x5a5a5f                   /* a button that cannot be used now */
#define G_HOVER    0x343437
#define G_PAGE     0x1c1c1e                   /* behind the page before anything is loaded */
#define COL_BTN 0x353539                      /* the compositor's window button colours (vcomp/srv_priv.h) */
#define COL_BTN_IDLE 0x2d2d31
#define COL_BTN_HOVER 0x414146
#define COL_BTN_DOWN 0x4b4b51
#define COL_BTN_SYM 0xa9a9b0
#define COL_BTN_SYM_IDLE 0x7a7a81

struct rect { int x, y, w, h; };

static struct vwin *win;
static struct vui ui;
static struct engine *page;
static GMainLoop *loop;
static char addr[2048];                       /* the address bar's text */
static int addr_id = -1;                      /* the address field's widget number */
static int editing;                           /* the address bar has the keys (else the page has them) */
static int focus_addr;                        /* give the address bar the keys at the next picture */
enum { P_NONE, P_BTN, P_NAV, P_PAGE };
static int pjob, pjob_arg, hover_kind = -1, hover_arg = -1;
static long long last_row_click;
static int page_ptr_in;                       /* the pointer was over the page at the last event */

static int PX(int n) { return n * (win ? win->scale : 1); }
static uint32_t rgb(uint32_t c) { return 0xff000000u | c; }
static int in(struct rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

static struct rect btn_rect(int i) { return (struct rect){ win->w - PX(6) - (3 - i) * PX(BTN_W), 0, PX(BTN_W), PX(ROW_H) }; }   /* 0 min, 1 max, 2 close */
static struct rect tab_rect(void) { return (struct rect){ PX(8), PX(6), PX(TAB_W), PX(ROW_H) - PX(6) }; }
static struct rect nav_rect(int i) { return (struct rect){ PX(10) + i * PX(NAV_W), PX(ROW_H), PX(NAV_W), PX(BAR_H) }; }           /* 0 back, 1 forward, 2 reload */
static struct rect field_rect(void) { int x = PX(10) + 3 * PX(NAV_W) + PX(8); return (struct rect){ x, PX(ROW_H) + PX(8), win->w - x - PX(12), PX(BAR_H) - PX(16) }; }
static struct rect page_rect(void) { int y = PX(ROW_H) + PX(BAR_H) + PX(1); return (struct rect){ 0, y, win->w, win->h - y > 0 ? win->h - y : 0 }; }

/* ---- what the address bar's text means -------------------------------------------------------------------------------------- */

/* An address if it has a scheme, or no spaces and a dot (or is "localhost..."); anything else is searched for with Brave
   Search (maintainer, 2026-11-15). Returns a malloc'd address. */
static char *address_for(const char *typed)
{
	while (*typed == ' ') typed++;
	size_t n = strlen(typed);
	while (n && typed[n - 1] == ' ') n--;
	char *t = g_strndup(typed, n);
	char *out;
	const char *colon = strstr(t, "://");
	int has_space = strchr(t, ' ') != NULL;
	if (!*t) out = NULL;
	else if (colon && colon > t && !has_space) out = g_strdup(t);
	else if (!strncmp(t, "about:", 6) && !has_space) out = g_strdup(t);
	else if (!has_space && (strchr(t, '.') || !strncmp(t, "localhost", 9))) out = g_strconcat("https://", t, NULL);
	else {
		char *q = g_uri_escape_string(t, NULL, TRUE);
		out = g_strconcat("https://search.brave.com/search?q=", q, NULL);
		g_free(q);
	}
	g_free(t);
	return out;
}

/* What the bar shows while it is not being typed into: the page's address without "https://". */
static void show_address(void)
{
	const char *u = page ? engine_uri(page) : "";
	if (!strncmp(u, "https://", 8)) u += 8;
	if (!strcmp(u, "about:blank")) u = "";
	g_strlcpy(addr, u, sizeof addr);
}

static void set_editing(int on)
{
	if (editing == on) return;
	editing = on;
	engine_focus(page, !on && win->kbd);
	if (!on) { ui.focus = -1; show_address(); }
	vwin_redraw(win);
}

static void start_editing(void)                /* Ctrl+L or a click in the bar: the whole address, selected */
{
	const char *u = page ? engine_uri(page) : "";
	if (!strcmp(u, "about:blank")) u = "";
	g_strlcpy(addr, u, sizeof addr);
	focus_addr = 1;
	set_editing(1);
	vwin_redraw(win);
}

static void go(void)
{
	char *u = address_for(addr);
	if (!u) return;
	engine_load(page, u);
	g_free(u);
	set_editing(0);
}

static void on_engine_changed(void *ud)
{
	(void)ud;
	if (!editing) show_address();
	const char *t = engine_title(page);
	vwin_set_title(win, *t ? t : "Mistral");
	vwin_redraw(win);
}
static const struct engine_events engine_ev = { on_engine_changed };

/* ---- drawing ---------------------------------------------------------------------------------------------------------------- */

static void fill(struct vk_canvas *c, int x, int y, int w, int h, uint32_t col)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > c->w) w = c->w - x;
	if (y + h > c->h) h = c->h - y;
	for (int j = 0; j < h; j++) {
		uint32_t *row = vk_row(c, y + j) + x;
		for (int i = 0; i < w; i++) row[i] = rgb(col);
	}
}

static void draw_button(struct vk_canvas *c, int i, int focused)
{
	struct rect b = btn_rect(i);
	int s = win->scale, cx = b.x + b.w / 2, cy = b.y + b.h / 2, d = PX(BTN_D);
	int hover = hover_kind == P_BTN && hover_arg == i, down = pjob == P_BTN && pjob_arg == i && hover;
	vk_circle(c, (float)cx, (float)cy, (float)d / 2, rgb(down ? COL_BTN_DOWN : hover ? COL_BTN_HOVER : focused ? COL_BTN : COL_BTN_IDLE));
	uint32_t fg = focused ? COL_BTN_SYM : COL_BTN_SYM_IDLE;
	if (i == 0) fill(c, cx - 4 * s, cy, 8 * s, s, fg);
	else if (i == 1) {
		int o = win->maximized ? 2 * s : 0, q = win->maximized ? 6 * s : 8 * s;
		int x0 = cx - 4 * s, y0 = cy - 4 * s + o;
		if (win->maximized) {                     /* two squares, one behind the other, as the compositor draws it */
			int bx = cx - 2 * s, by = cy - 4 * s;
			fill(c, bx, by, q, s, fg); fill(c, bx + q - s, by, s, q, fg);
		}
		fill(c, x0, y0, q, s, fg); fill(c, x0, y0 + q - s, q, s, fg);
		fill(c, x0, y0, s, q, fg); fill(c, x0 + q - s, y0, s, q, fg);
	} else {
		vk_line(c, (float)(cx - 4 * s), (float)(cy - 4 * s), (float)(cx + 4 * s), (float)(cy + 4 * s), (float)s, rgb(fg));
		vk_line(c, (float)(cx - 4 * s), (float)(cy + 4 * s), (float)(cx + 4 * s), (float)(cy - 4 * s), (float)s, rgb(fg));
	}
}

/* Back, forward, and reload (a cross while a page is loading: stop). */
static void draw_nav(struct vk_canvas *c, int i)
{
	struct rect r = nav_rect(i);
	float s = (float)win->scale, cx = (float)(r.x + r.w / 2), cy = (float)(r.y + r.h / 2), t = 1.6f * s;
	int usable = i == 0 ? engine_can_back(page) : i == 1 ? engine_can_forward(page) : 1;
	int hover = usable && hover_kind == P_NAV && hover_arg == i;
	if (hover) vk_circle(c, cx, cy, 14 * s, rgb(pjob == P_NAV && pjob_arg == i ? COL_BTN_DOWN : G_HOVER));
	uint32_t col = rgb(usable ? G_TXT : G_DIM);
	if (i == 0 || i == 1) {
		float d = i == 0 ? 1 : -1;
		vk_line(c, cx - 6 * s, cy, cx + 6 * s, cy, t, col);
		vk_line(c, cx - 6 * s * d, cy, cx - 1 * s * d, cy - 5 * s, t, col);
		vk_line(c, cx - 6 * s * d, cy, cx - 1 * s * d, cy + 5 * s, t, col);
	} else if (engine_loading(page)) {
		vk_line(c, cx - 5 * s, cy - 5 * s, cx + 5 * s, cy + 5 * s, t, col);
		vk_line(c, cx - 5 * s, cy + 5 * s, cx + 5 * s, cy - 5 * s, t, col);
	} else {
		/* three quarters of a circle from short lines, and an arrow head at its end (top right) */
		static const float px[] = { 0.707f, 0.966f, 0.966f, 0.707f, 0.259f, -0.259f, -0.707f, -0.966f, -0.966f, -0.707f, -0.259f, 0.259f };
		static const float py[] = { -0.707f, -0.259f, 0.259f, 0.707f, 0.966f, 0.966f, 0.707f, 0.259f, -0.259f, -0.707f, -0.966f, -0.966f };
		float rad = 6 * s;
		for (int k = 1; k < 11; k++) vk_line(c, cx + px[k] * rad, cy + py[k] * rad, cx + px[k + 1] * rad, cy + py[k + 1] * rad, t, col);
		float ex = cx + px[11] * rad, ey = cy + py[11] * rad;
		vk_line(c, ex, ey, ex + 0.5f * s, ey - 4.5f * s, t, col);
		vk_line(c, ex, ey, ex + 4.5f * s, ey + 0.5f * s, t, col);
	}
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	int focused = win->active;
	struct rect pr = page_rect();
	fill(c, 0, 0, c->w, PX(ROW_H), G_ROW);
	fill(c, 0, PX(ROW_H), c->w, PX(BAR_H), G_BAR);
	fill(c, 0, PX(ROW_H) + PX(BAR_H), c->w, PX(1), G_LINE);
	/* Under the page: seen only until its first picture arrives. Filled once per buffer size; after that only the rows above
	   the page change (only_top), so vwin does not look at the rows the page covers at every caret blink. */
	static int filled_w, filled_h;
	if (c->w != filled_w || c->h != filled_h) { fill(c, 0, pr.y, c->w, pr.h, G_PAGE); filled_w = c->w; filled_h = c->h; }
	win->only_top = pr.y;

	/* the one tab (kit 1): the page's title */
	struct rect t = tab_rect();
	vk_rrect(c, (float)t.x, (float)t.y, (float)t.w, (float)(t.h + PX(8)), (float)PX(8), rgb(G_BAR));
	fill(c, t.x, PX(ROW_H), t.w, PX(2), G_BAR);
	const char *title = engine_title(page);
	if (!*title) title = *engine_uri(page) && strcmp(engine_uri(page), "about:blank") ? engine_uri(page) : "New tab";
	vk_text(c, win->font, VK_REGULAR, PX(13), t.x + PX(14), t.y, t.h, title, rgb(G_TXT), t.w - PX(28));
	for (int i = 0; i < 3; i++) draw_button(c, i, focused);

	/* the address bar; then the buttons on its left, over whatever a long address spilled there */
	vui_begin(&ui, c);
	addr_id = ui.nid;
	if (focus_addr) { vui_focus_next(&ui); focus_addr = 0; ui.cursor = 0; }
	int was = ui.focus == addr_id;
	struct rect f = field_rect();
	int r = vui_field(&ui, (struct vui_rect){ f.x, f.y, f.w, f.h }, addr, sizeof addr, 0, "Search with Brave or type an address");
	int now = ui.focus == addr_id;
	if (now && !was) {                            /* it just got the keys (a click, or Ctrl+L): the whole address, selected */
		if (!editing) { const char *u = engine_uri(page); g_strlcpy(addr, strcmp(u, "about:blank") ? u : "", sizeof addr); }
		ui.anchor = 0; ui.cursor = (int)strlen(addr);
		editing = 1;
		engine_focus(page, 0);
		vwin_redraw(win);
	} else if (!now && was && editing) { editing = 0; show_address(); engine_focus(page, win->kbd); vwin_redraw(win); }
	vui_end(&ui);
	if (r == 1) go();
	else if (r == -1) set_editing(0);
	fill(c, 0, PX(ROW_H), f.x - PX(1), PX(BAR_H), G_BAR);
	for (int i = 0; i < 3; i++) draw_nav(c, i);

	/* loading: a thin lighter line along the bottom of the address row, as long as the page is far */
	if (engine_loading(page)) {
		int p = engine_progress(page);
		if (p < 8) p = 8;
		fill(c, 0, PX(ROW_H) + PX(BAR_H) - PX(1), c->w * p / 100, PX(2), G_TXT2);
	}
}

/* ---- the pointer ------------------------------------------------------------------------------------------------------------ */

static void hit(int x, int y, int *kind, int *arg)
{
	*kind = -1; *arg = -1;
	for (int i = 0; i < 3; i++) if (in(btn_rect(i), x, y)) { *kind = P_BTN; *arg = i; return; }
	for (int i = 0; i < 3; i++) if (in(nav_rect(i), x, y)) { *kind = P_NAV; *arg = i; return; }
}

static unsigned edges_at(int x, int y)
{
	if (win->maximized) return 0;
	unsigned e = 0;
	int d = PX(EDGE);
	if (y < d) e |= 1;
	if (y >= win->h - d) e |= 2;
	if (x < d) e |= 4;
	if (x >= win->w - d) e |= 8;
	return e;
}

static void nav(int i)
{
	if (i == 0) engine_back(page);
	else if (i == 1) engine_forward(page);
	else if (engine_loading(page)) engine_stop(page);
	else engine_reload(page);
}

static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	(void)w;
	struct rect pr = page_rect();
	int k, a;
	/* The page: while a button that went down in it is held, everything goes to it (dragging a selection out of it). */
	int over_page = what != VW_PTR_LEAVE && in(pr, x, y) && !(what == VW_PTR_DOWN && edges_at(x, y));
	if (pjob == P_PAGE || (over_page && pjob == P_NONE)) {
		if (what == VW_PTR_DOWN) {
			pjob = P_PAGE; pjob_arg++;                /* (pjob_arg counts the buttons held) */
			if (editing) set_editing(0);
			else engine_focus(page, win->kbd);
		}
		page_ptr_in = 1;
		engine_pointer(page, what, x - pr.x, y - pr.y, button);
		if (what == VW_PTR_UP && pjob == P_PAGE && --pjob_arg <= 0) { pjob = P_NONE; pjob_arg = 0; }
		if (what == VW_PTR_LEAVE) { pjob = P_NONE; pjob_arg = 0; page_ptr_in = 0; }
		if (hover_kind != -1) { hover_kind = hover_arg = -1; vwin_redraw(win); }
		return;
	}
	if (page_ptr_in) { page_ptr_in = 0; engine_pointer(page, VW_PTR_LEAVE, 0, 0, 0); }
	vui_pointer(&ui, what, x, y, button);
	if (what == VW_PTR_LEAVE) { hover_kind = hover_arg = -1; vwin_redraw(win); return; }
	if (what == VW_PTR_MOVE) {
		hit(x, y, &k, &a);
		if (k != hover_kind || a != hover_arg) { hover_kind = k; hover_arg = a; vwin_redraw(win); }
		return;
	}
	if (button != BTN_LEFT) return;
	if (what == VW_PTR_DOWN) {
		unsigned e = edges_at(x, y);
		if (e) { ui.press = 0; ui.down = 0; vwin_resize(win, e); return; }
		hit(x, y, &k, &a);
		pjob = P_NONE;
		if (k == P_BTN || k == P_NAV) { pjob = k; pjob_arg = a; vwin_redraw(win); return; }
		if (y < PX(ROW_H)) {                       /* the free part of the tabs row: move; a double click maximises */
			long long now = vwin_now_ms();
			if (now - last_row_click < 400) { last_row_click = 0; vwin_toggle_maximize(win); return; }
			last_row_click = now;
			ui.down = 0;
			vwin_move(win);
		}
		return;
	}
	/* released */
	int job = pjob, arg = pjob_arg;
	pjob = P_NONE; pjob_arg = 0;
	hit(x, y, &k, &a);
	if (job == P_BTN && k == P_BTN && a == arg) {
		if (arg == 0) vwin_minimize(win);
		else if (arg == 1) vwin_toggle_maximize(win);
		else vwin_quit(win);
	} else if (job == P_NAV && k == P_NAV && a == arg) nav(arg);
	vwin_redraw(win);
}

static void on_scroll(struct vwin *w, int x, int y, int dy)
{
	(void)w;
	struct rect pr = page_rect();
	if (in(pr, x, y)) engine_scroll(page, x - pr.x, y - pr.y, 0, dy);
}
static void on_scroll_x(struct vwin *w, int x, int y, int dx)
{
	(void)w;
	struct rect pr = page_rect();
	if (in(pr, x, y)) engine_scroll(page, x - pr.x, y - pr.y, dx, 0);
}

/* ---- the keyboard ----------------------------------------------------------------------------------------------------------- */

static int is_modifier(unsigned code)
{
	return code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT || code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL ||
	       code == KEY_LEFTALT || code == KEY_RIGHTALT || code == KEY_LEFTMETA || code == KEY_RIGHTMETA || code == KEY_CAPSLOCK;
}

/* A key press or repeat (not the modifier keys). Our own keys first; the rest goes to the address bar or to the page. */
static void on_key(struct vwin *w, unsigned code, uint32_t ch, int m)
{
	(void)w;
	int ctrl = (m & VW_CTRL) && !(m & VW_ALT), alt = (m & VW_ALT) && !(m & VW_CTRL);
	if (ctrl && code == KEY_L) { start_editing(); return; }
	if ((ctrl && code == KEY_R) || code == KEY_F5) { engine_reload(page); return; }
	if (alt && code == KEY_LEFT) { engine_back(page); return; }
	if (alt && code == KEY_RIGHT) { engine_forward(page); return; }
	if (code == KEY_ESC && !editing && engine_loading(page)) { engine_stop(page); return; }
	if (editing) vui_key(&ui, code, ch, m);
	else engine_key(page, code, 1);
}

/* Every key as it goes down and up. The page needs the releases, and the modifier keys themselves (a game reads Shift). */
static void raw_key(struct vwin *w, unsigned code, int pressed)
{
	(void)w;
	if (editing) return;
	if (!pressed) engine_key(page, code, 0);
	else if (is_modifier(code)) engine_key(page, code, 1);
}
static void raw_keymap(struct vwin *w, int fd, uint32_t size) { (void)w; engine_keymap(fd, size); }
static void raw_mods(struct vwin *w, uint32_t d, uint32_t la, uint32_t lo, uint32_t g) { (void)w; engine_mods(d, la, lo, g); }
static void raw_selection(struct vwin *w, int has_text, int ours) { (void)w; engine_selection(has_text, ours); }
static const struct vwin_raw raw = { .keymap = raw_keymap, .key = raw_key, .mods = raw_mods, .scroll_x = on_scroll_x, .selection = raw_selection };

/* ---- the window ------------------------------------------------------------------------------------------------------------- */

static void place(void)
{
	if (!page) return;
	struct rect pr = page_rect();
	engine_scale(win->scale);
	engine_place(page, pr.x, pr.y, pr.w, pr.h);
}
static void on_resized(struct vwin *w) { win = w; place(); }      /* (also called inside vwin_create, before it returns) */
static void on_focus(struct vwin *w, int has)                     /* (may come while the window is being made: no page yet) */
{
	engine_window_active(has);
	engine_focus(page, has && !editing);
	vwin_redraw(w);
}
static void on_timer(struct vwin *w) { vwin_redraw(w); }   /* the caret's blinking */
static int on_close(struct vwin *w) { (void)w; return 1; }

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus, .close = on_close };

/* The window in GLib's main loop (WebKit needs that loop): the two halves of vwin's own loop around GLib's waiting. */
struct win_source { GSource base; GPollFD pfd; };
/* prepare: FALSE = wait (GLib then calls check after the wait); TRUE = dispatch at once (check is not called then).
   A prepare that said "wait" has started a Wayland read that must be finished (read or cancelled) exactly once: `reading`
   makes sure of that even if GLib should skip check for us (the source also has a high priority, so it is prepared and
   checked first). */
static int reading;
static void end_read(int readable) { if (reading) { reading = 0; vwin_loop_read(win, readable); } }
static gboolean src_prepare(GSource *s, gint *timeout)
{
	(void)s;
	end_read(0);
	reading = vwin_loop_prepare(win, timeout);
	return !reading;
}
/* check: ready only if the compositor sent something or the window has work due. (Always TRUE was the bug found before kit
   m13a was installed: GLib then dispatches only the highest priority that is ready, so WebKit's sources never ran.) */
static gboolean src_check(GSource *s)
{
	struct win_source *ws = (struct win_source *)s;
	int got = (ws->pfd.revents & (G_IO_IN | G_IO_ERR | G_IO_HUP)) != 0;
	end_read(got);
	ws->pfd.revents = 0;
	return got || vwin_loop_due(win);
}
static gboolean src_dispatch(GSource *s, GSourceFunc cb, gpointer ud)
{
	(void)s; (void)cb; (void)ud;
	end_read(0);
	if (!vwin_loop_dispatch(win)) g_main_loop_quit(loop);
	return G_SOURCE_CONTINUE;
}
static GSourceFuncs src_funcs = { src_prepare, src_check, src_dispatch, NULL, NULL, NULL };
static gboolean on_usr1(gpointer ud) { (void)ud; engine_report(); return G_SOURCE_CONTINUE; }

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	const char *first = argc > 1 ? argv[1] : NULL;
	vui_theme_grey();
	vwin_set_raw(&raw);                           /* before the window: the key map arrives while it is being made */
	win = vwin_create("Mistral", "mistral", 1200, 800, 480, 320, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	/* Cookies and sign-ins: the app's own folder (for a sandboxed app that is ~/.apps/mistral). */
	char *data = g_build_filename(g_get_home_dir(), ".mistral", NULL);
	mkdir(data, 0700);
	/* WebKit's own sandbox around every web page process (maintainer, 2026-11-20: both sandboxes). If it ever stops pages from
	   working, touching /etc/voidix/mistral-no-sandbox switches it off (as /etc/voidix/librewolf-no-sandbox does for LibreWolf). */
	if (!access("/etc/voidix/mistral-no-sandbox", F_OK)) setenv("WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS", "1", 1);
	if (engine_init(win, data)) return 1;
	page = engine_new(&engine_ev, NULL);
	if (!page) { fprintf(stderr, "mistral: cannot make a page\n"); return 1; }
	place();
	engine_show(page, 1);
	engine_window_active(win->active);
	if (first) {
		g_strlcpy(addr, first, sizeof addr);
		go();
		engine_focus(page, win->kbd);
	} else start_editing();                       /* an empty page, the address bar ready (maintainer) */
	vwin_redraw(win);

	loop = g_main_loop_new(NULL, FALSE);
	/* `pkill -USR1 mistral`: one line in /run/vapp/mistral.log about what the page has drawn since the last time. */
	g_unix_signal_add(SIGUSR1, on_usr1, NULL);
	struct win_source *ws = (struct win_source *)g_source_new(&src_funcs, sizeof *ws);
	ws->pfd.fd = vwin_fd(win);
	ws->pfd.events = G_IO_IN | G_IO_ERR | G_IO_HUP;
	g_source_add_poll(&ws->base, &ws->pfd);
	g_source_set_priority(&ws->base, G_PRIORITY_HIGH);
	g_source_attach(&ws->base, NULL);
	g_main_loop_run(loop);

	engine_free(page);
	engine_exit();
	g_source_destroy(&ws->base);
	g_source_unref(&ws->base);
	g_main_loop_unref(loop);
	vwin_destroy(win);
	g_free(data);
	return 0;
}
