/* The right-click menu: on an app in the pills (windows of the app, New window, Pin/Unpin, Close window) and on a row of the
   home menu (Pin/Unpin). One panel on the menu layer; it takes the keyboard while it is open. Look: the same family as the other
   menus (#181a20, border #323642, rows 34 high with a #1f3a5f selection). See shell.h. */
#include "shell.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

#define CTX_W 224
#define PAD 6
#define ROW_H 34
#define SEP_H 9
#define SHOW_WINDOWS 10

static struct ctx *C(struct shell *sh) { return &sh->ctx; }

static int content_h(struct ctx *c)
{
	int h = 0;
	for (int i = 0; i < c->n; i++) h += c->item[i].separator ? SEP_H : ROW_H;
	return h;
}

static void row_rect(struct ctx *c, int idx, int *y, int *h)
{
	int yy = 1 + PAD;
	for (int i = 0; i < idx; i++) yy += c->item[i].separator ? SEP_H : ROW_H;
	*y = yy;
	*h = c->item[idx].separator ? SEP_H : ROW_H;
}

static int hit(struct ctx *c, int x, int y)
{
	if (x < 1 + PAD || x >= CTX_W - 1 - PAD) return -1;
	for (int i = 0; i < c->n; i++) {
		int ry, rh;
		row_rect(c, i, &ry, &rh);
		if (y >= ry && y < ry + rh) return c->item[i].separator ? -1 : i;
	}
	return -1;
}

static void ctx_draw(struct panel *p, struct vk_canvas *cv)
{
	struct shell *sh = p->sh;
	struct ctx *c = C(sh);
	int sc = sh->scale;
	vk_rrect_border(cv, 0, 0, (float)(CTX_W * sc), (float)(p->h * sc), (float)(12 * sc), (float)sc, C_MENU, C_BORDER);
	for (int i = 0; i < c->n; i++) {
		int ry, rh;
		row_rect(c, i, &ry, &rh);
		struct ctx_item *it = &c->item[i];
		if (it->separator) {
			vk_rrect(cv, (float)((1 + PAD + 4) * sc), (float)((ry + SEP_H / 2) * sc), (float)((CTX_W - 2 - 2 * PAD - 8) * sc), (float)sc, 0, C_QUIET);
			continue;
		}
		if (i == c->hover) {
			uint32_t f = c->down == i ? C_PRESSED : C_ACTIVE;
			vk_rrect(cv, (float)((1 + PAD) * sc), (float)(ry * sc), (float)((CTX_W - 2 - 2 * PAD) * sc), (float)(rh * sc), (float)(8 * sc), f);
		}
		uint32_t col = it->active ? C_LIGHT : C_TEXT;                         /* the window that has the keyboard */
		draw_text(sh, cv, VK_REGULAR, 14, (float)(1 + PAD + 12), (float)ry, (float)rh, it->label, col, (float)(CTX_W - 2 - 2 * PAD - 24));
	}
}

static void set_hover(struct shell *sh, int h)
{
	struct ctx *c = C(sh);
	if (h != c->hover) { c->hover = h; panel_damage(c->p); }
}

static void ctx_motion(struct panel *p, int x, int y)
{
	set_hover(p->sh, hit(C(p->sh), x, y));
}

static void ctx_leave(struct panel *p)
{
	struct ctx *c = C(p->sh);
	if (c->down < 0) set_hover(p->sh, -1);
}

static void run_item(struct shell *sh, int i)
{
	struct ctx *c = C(sh);
	struct ctx_item it = c->item[i];                   /* copied: the menu is closed first */
	int from_home = c->return_to_home;
	int action = it.action;
	ctx_close(sh);
	switch (action) {
	case CTX_PIN: pin_app(sh, it.arg); break;
	case CTX_UNPIN: unpin_app(sh, it.arg); break;
	case CTX_CLOSE_WINDOW: voidix_shell_close_window(sh->vs, it.num); break;
	case CTX_ACTIVATE: voidix_shell_activate_window(sh->vs, it.num); break;
	case CTX_NEW_WINDOW: {
		struct app *a = app_by_id(sh, it.arg);
		if (a) launch_app(sh, a);
		break;
	}
	}
	if (from_home && (action == CTX_ACTIVATE || action == CTX_NEW_WINDOW)) home_close(sh);   /* leaving the menu for a window */
}

static void ctx_button(struct panel *p, int x, int y, unsigned button, int down)
{
	struct shell *sh = p->sh;
	struct ctx *c = C(sh);
	int h = hit(c, x, y);
	if (button != BTN_LEFT && button != BTN_RIGHT) return;
	if (down) { c->down = h; set_hover(sh, h); panel_damage(p); return; }
	int was = c->down;
	c->down = -1;
	panel_damage(p);
	if (h >= 0 && h == was) run_item(sh, h);
}

static void ctx_key(struct panel *p, unsigned code, int down)
{
	struct shell *sh = p->sh;
	struct ctx *c = C(sh);
	if (!down) return;
	int dir = 0;
	switch (code) {
	case KEY_ESC: ctx_close(sh); return;                 /* back to the home menu if the menu came from there */
	case KEY_DOWN: dir = 1; break;
	case KEY_UP: dir = -1; break;
	case KEY_ENTER: case KEY_KPENTER: if (c->hover >= 0) run_item(sh, c->hover); return;
	default: return;
	}
	int i = c->hover;
	for (int tries = 0; tries <= c->n; tries++) {
		i = i < 0 ? (dir > 0 ? 0 : c->n - 1) : (i + dir + c->n) % c->n;
		if (!c->item[i].separator) { set_hover(sh, i); return; }
	}
}

static void ctx_dismissed(struct panel *p)
{
	shell_close_menus(p->sh, NULL);                    /* a click outside the shell closes all menus */
}

static const struct panel_ops ctx_ops = { .draw = ctx_draw, .motion = ctx_motion, .enter = ctx_motion, .leave = ctx_leave,
                                          .button = ctx_button, .key = ctx_key, .dismissed = ctx_dismissed };

void ctx_init(struct shell *sh)
{
	struct ctx *c = C(sh);
	c->p = panel_new(sh, VOIDIX_SHELL_LAYER_MENU, &ctx_ops, sh);
	c->hover = c->down = -1;
}

static struct ctx_item *add(struct ctx *c, const char *label, int action, const char *arg, uint32_t num)
{
	if (c->n >= CTX_ITEMS) return NULL;
	struct ctx_item *g = vk_grow(c->item, &c->cap, c->n + 1, sizeof *c->item);
	if (!g) return NULL;
	c->item = g;
	struct ctx_item *it = &c->item[c->n++];
	memset(it, 0, sizeof *it);
	snprintf(it->label, sizeof it->label, "%s", label);
	it->action = action;
	snprintf(it->arg, sizeof it->arg, "%s", arg ? arg : "");
	it->num = num;
	return it;
}

static void add_sep(struct ctx *c)
{
	struct ctx_item *it = add(c, "", CTX_NONE, NULL, 0);
	if (it) it->separator = 1;
}

static void open_at(struct shell *sh, int x, int y, int from_home)
{
	struct ctx *c = C(sh);
	int h = content_h(c) + 2 + 2 * PAD;
	c->open = 1;
	c->hover = c->down = -1;
	c->return_to_home = from_home;
	panel_resize(c->p, CTX_W, h);
	if (x + CTX_W > sh->W - 12) x = sh->W - 12 - CTX_W;
	if (x < 12) x = 12;
	if (y + h > sh->H - 12) y = sh->H - 12 - h;
	if (y < 12) y = 12;
	panel_move(c->p, x, y, 0);
	panel_damage(c->p);
	panel_show(c->p, VOIDIX_PANEL_EFFECT_RISE);
	panel_grab(c->p);
}

void ctx_open_pill(struct shell *sh, int item, int x, int y)
{
	(void)x; (void)y;
	struct ctx *c = C(sh);
	if (item < 0 || item >= sh->bar.nitems || sh->bar.items[item].kind != ITEM_APP) return;
	struct bar_item it = sh->bar.items[item];          /* copied: closing the other menus rebuilds nothing, but be safe */
	shell_close_menus(sh, c->p);
	if (c->open) { c->return_to_home = 0; ctx_close(sh); }
	c->n = 0;
	struct app *a = app_by_id(sh, it.app_id);

	int nwin = windows_of(sh, it.app_id);
	if (nwin > 1) {                                    /* the windows of the app, in the order they appeared */
		int shown = 0;
		for (int i = 0; i < sh->nwins && shown < SHOW_WINDOWS; i++) {
			struct win *w = &sh->wins[i];
			if (!w->used || strcmp(w->app_id, it.app_id)) continue;
			struct ctx_item *ci = add(c, w->title[0] ? w->title : (a ? a->name : it.app_id), CTX_ACTIVATE, "", w->id);
			if (ci && (w->flags & VOIDIX_SHELL_WINDOW_FLAG_ACTIVE)) ci->active = 1;
			shown++;
		}
		add_sep(c);
	}
	if (a && a->many && (a->join || app_trusted(a->id))) add(c, "New window", CTX_NEW_WINDOW, a->id, 0);
	if (a) {
		if (is_pinned(sh, a->id)) add(c, "Unpin from bar", CTX_UNPIN, a->id, 0);
		else add(c, "Pin to bar", CTX_PIN, a->id, 0);
	}
	if (nwin > 0) {
		struct win *t = window_active(sh);
		if (!t || strcmp(t->app_id, it.app_id)) t = window_latest_of(sh, it.app_id);
		if (t) {
			if (c->n && !c->item[c->n - 1].separator) add_sep(c);
			add(c, "Close window", CTX_CLOSE_WINDOW, "", t->id);
		}
	}
	if (c->n == 0) return;                             /* an app that is neither known nor running: nothing to offer */
	while (c->n && c->item[c->n - 1].separator) c->n--;

	int ix, iy, iw, ih;
	bar_item_rect(sh, item, &ix, &iy, &iw, &ih);
	int w = CTX_W;
	int x0 = ix + iw / 2 - w / 2;
	int y0 = shell_menu_bottom(sh) - (content_h(c) + 2 + 2 * PAD);      /* sits 12 above the pills (or the bar) like the other menus */
	open_at(sh, x0, y0, 0);
}

void ctx_open_home_row(struct shell *sh, int app, int x, int y)
{
	struct ctx *c = C(sh);
	if (app < 0 || app >= sh->napps) return;
	if (c->open) { c->return_to_home = 0; ctx_close(sh); }
	c->n = 0;
	struct app *a = &sh->apps[app];
	if (is_pinned(sh, a->id)) add(c, "Unpin from bar", CTX_UNPIN, a->id, 0);
	else add(c, "Pin to bar", CTX_PIN, a->id, 0);
	if (a->many && (a->join || app_trusted(a->id)) && windows_of(sh, a->id) > 0) add(c, "New window", CTX_NEW_WINDOW, a->id, 0);
	open_at(sh, x, y, 1);
}

void ctx_close(struct shell *sh)
{
	struct ctx *c = C(sh);
	if (!c->open) return;
	c->open = 0;
	int back = c->return_to_home;
	c->return_to_home = 0;
	panel_ungrab(c->p);
	panel_hide(c->p, VOIDIX_PANEL_EFFECT_RISE);
	if (back && sh->home.open) panel_grab(sh->home.p);           /* typing goes on in the home menu */
}
