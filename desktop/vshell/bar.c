/* The bottom of the screen: the centre pill (home button, pinned apps, open apps) and the right pill (status group and clock).
   Sizes from the mock-up: 56 high, fully rounded, 12 from the screen edges. See shell.h.
   Personalisation (maintainer, 2026-11-22; Settings writes the look, vcomp/look.h): instead of the pills, a bar across the bottom
   like Windows' (the apps centred or on the left, the status group and clock at the right); the height from 40 to 80, with
   everything inside it growing and shrinking with it; and how solid the background is (100% to 0%: only the background,
   icons and text stay solid). The bar is a third panel, full width, behind the centre and right panels, which then draw no
   background of their own. At 0% the background keeps an alpha of 1/255, so that the compositor still counts it as part of
   the panel (fully see-through pixels let the pointer through to the window behind). */
#include "shell.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#define DIV_W 9              /* 1 wide with 4 either side */

static struct bar *B(struct shell *sh) { return &sh->bar; }

static int rnd(float v) { return (int)(v + 0.5f); }

void bar_metrics(struct shell *sh)
{
	struct barm *m = &B(sh)->m;
	m->h = sh->look.size;
	m->k = (float)m->h / 56.0f;
	m->item = rnd(40 * m->k);
	m->icon = rnd(20 * m->k * (float)sh->look.icons / 100.0f);     /* (the Icons slider: 60..160% of normal; 160% fills the 40-wide button) */
	m->pad = rnd(8 * m->k);
	m->gap = rnd(4 * m->k);
	m->div_h = rnd(24 * m->k);
	m->grp_h = rnd(40 * m->k);
	m->sicon = rnd(18 * m->k);
	m->sgap = rnd(14 * m->k);
	m->bat = rnd(22 * m->k);
	m->t_time = rnd(14 * m->k);
	m->t_date = rnd(11 * m->k);
	m->t_bat = rnd(13 * m->k);
}

int shell_reserved(struct shell *sh)
{
	return sh->look.bar ? B(sh)->m.h : PILL_MARGIN + B(sh)->m.h + PILL_MARGIN;
}

int shell_menu_bottom(struct shell *sh)
{
	return sh->H - (sh->look.bar ? B(sh)->m.h + MENU_GAP : PILL_MARGIN + B(sh)->m.h + MENU_GAP);
}

/* The background of a pill or the bar: its colour with the look's opacity (at least 1/255: see the top of this file). */
static uint32_t back_col(struct shell *sh, uint32_t col)
{
	unsigned a = (unsigned)(sh->look.opacity * 255 + 50) / 100;
	if (a < 1) a = 1;
	return VK_RGBA(col, a);
}

/* ---- the items of the centre pill -------------------------------------------------------------------------------------- */

static void add_item(struct bar *b, int kind, int app, const char *app_id, int nwin, int focused, int pinned)
{
	struct bar_item *g = vk_grow(b->items, &b->items_cap, b->nitems + 1, sizeof *b->items);
	if (!g) return;
	b->items = g;
	struct bar_item *it = &b->items[b->nitems++];
	memset(it, 0, sizeof *it);
	it->kind = kind;
	it->app = app;
	if (app_id) snprintf(it->app_id, sizeof it->app_id, "%s", app_id);
	it->nwin = nwin;
	it->running = nwin > 0;
	it->focused = focused;
	it->pinned = pinned;
	it->w = kind == ITEM_DIVIDER ? DIV_W : b->m.item;
}

/* The compositor learns where each window's app button is (where Flow and Scale minimise it to): only what changed. Uses
   where the centre pill is going (not where a move animation has it now). */
static void send_icons(struct shell *sh)
{
	struct bar *b = B(sh);
	if (!sh->vs || wl_proxy_get_version((struct wl_proxy *)sh->vs) < 3) return;
	int mx = sh->look.bar && sh->look.left ? 4 : (sh->W - b->mid_w) / 2;
	int my = sh->H - (sh->look.bar ? 0 : PILL_MARGIN) - b->m.h + (b->m.h - b->m.item) / 2;
	for (int i = 0; i < sh->nwins; i++) {
		struct win *w = &sh->wins[i];
		if (!w->used) continue;
		int x = 0, y = 0, iw = 0, ih = 0;
		for (int k = 0; k < b->nitems; k++)
			if (b->items[k].kind == ITEM_APP && !strcmp(b->items[k].app_id, w->app_id)) {
				x = mx + b->items[k].x; y = my; iw = b->items[k].w; ih = b->m.item;
				break;
			}
		if (x == w->icon_x && y == w->icon_y && iw == w->icon_w && ih == w->icon_h) continue;
		w->icon_x = x; w->icon_y = y; w->icon_w = iw; w->icon_h = ih;
		voidix_shell_set_window_icon(sh->vs, w->id, x, y, iw, ih);
	}
}

void bar_rebuild(struct shell *sh, int force)
{
	struct bar *b = B(sh);
	if (!b->mid) return;
	/* the pills so far become prev, to compare with (the two tables swap: nothing is copied) */
	struct bar_item *t = b->prev; b->prev = b->items; b->items = t;
	int tc = b->prev_cap; b->prev_cap = b->items_cap; b->items_cap = tc;
	int nold = b->nitems;
	b->nitems = 0;
	struct win *act = window_active(sh);

	/* apps with windows that are not pinned, in the order their first window appeared (open_ids point into sh->wins, which
	   does not change while the pills are made) */
	static const char **open_ids;
	static uint32_t *open_first;
	static int ids_cap, first_cap;
	const char **gi = vk_grow(open_ids, &ids_cap, sh->nwins, sizeof *open_ids);
	if (gi) open_ids = gi;
	uint32_t *gf = vk_grow(open_first, &first_cap, sh->nwins, sizeof *open_first);
	if (gf) open_first = gf;
	int room = gi && gf ? sh->nwins : 0;
	int nopen = 0;
	for (int i = 0; i < sh->nwins; i++) {
		struct win *w = &sh->wins[i];
		if (!w->used || (is_pinned(sh, w->app_id) && app_index(sh, w->app_id) >= 0)) continue;      /* those are in the pinned group */
		int k;
		for (k = 0; k < nopen; k++) if (!strcmp(open_ids[k], w->app_id)) break;
		if (k == nopen) { if (nopen < room) { open_ids[nopen] = w->app_id; open_first[nopen++] = w->id; } }
		else if (w->id < open_first[k]) open_first[k] = w->id;
	}
	for (int i = 0; i < nopen; i++)                 /* by first window, oldest first */
		for (int j = i + 1; j < nopen; j++)
			if (open_first[j] < open_first[i]) {
				const char *s = open_ids[i]; uint32_t u = open_first[i];
				open_ids[i] = open_ids[j]; open_ids[j] = s;
				open_first[i] = open_first[j]; open_first[j] = u;
			}
	int npin = 0;
	for (int i = 0; i < sh->npinned; i++) if (app_index(sh, sh->pinned[i]) >= 0) npin++;

	add_item(b, ITEM_HOME, -1, NULL, 0, 0, 0);
	if (npin + nopen > 0) add_item(b, ITEM_DIVIDER, -1, NULL, 0, 0, 0);
	for (int i = 0; i < sh->npinned; i++) {
		int a = app_index(sh, sh->pinned[i]);
		if (a < 0) continue;
		add_item(b, ITEM_APP, a, sh->pinned[i], windows_of(sh, sh->pinned[i]), act && !strcmp(act->app_id, sh->pinned[i]), 1);
	}
	if (npin > 0 && nopen > 0) add_item(b, ITEM_DIVIDER, -1, NULL, 0, 0, 0);
	for (int i = 0; i < nopen; i++)
		add_item(b, ITEM_APP, app_index(sh, open_ids[i]), open_ids[i], windows_of(sh, open_ids[i]), act && !strcmp(act->app_id, open_ids[i]), 0);

	int x = b->m.pad + 1;
	for (int i = 0; i < b->nitems; i++) { b->items[i].x = x; x += b->items[i].w + b->m.gap; }
	int w = x - b->m.gap + b->m.pad + 1;
	b->mid_hover = b->mid_hover >= b->nitems ? -1 : b->mid_hover;
	b->mid_down = -1;

	int same = !force && w == b->mid_w && nold == b->nitems && (!nold || !memcmp(b->prev, b->items, sizeof(struct bar_item) * (size_t)nold));
	if (same) { send_icons(sh); return; }
	int animate = b->mid->shown && w != b->mid_w && !(sh->look.bar && sh->look.left);   /* (on the left it only grows to the right) */
	b->mid_w = w;
	panel_resize(b->mid, w, b->m.h);
	int mx = sh->look.bar && sh->look.left ? 4 : (sh->W - w) / 2;
	panel_move(b->mid, mx, sh->H - (sh->look.bar ? 0 : PILL_MARGIN) - b->m.h, animate);
	panel_damage(b->mid);
	send_icons(sh);
}

void bar_item_rect(struct shell *sh, int idx, int *x, int *y, int *w, int *h)
{
	struct bar *b = B(sh);
	*x = b->mid->x + b->items[idx].x;
	*y = b->mid->y + (b->m.h - b->m.item) / 2;
	*w = b->items[idx].w;
	*h = b->m.item;
}

/* ---- the right pill ---------------------------------------------------------------------------------------------------- */

/* The lightning bolt shown left of the battery while it charges (maintainer, 2026-11-24; small and solid since 2026-12-15):
   drawn at the battery's size, its shape is x 9..15 of the 24 units; this is its width plus a gap as wide as the one
   between the battery and its number, in logical pixels. */
static int bolt_w(const struct barm *m) { return rnd((float)m->bat * 6.0f / 24.0f) + rnd(4 * m->k); }

/* The battery's number as shown, and its width: the real text, not the widest ("100%"), so the space after it is the
   same as before the first icon (maintainer, 2026-12-15: "the right side looks weird ... and not symmetrical"). */
static void battery_text(const struct shell *sh, char *t, size_t n) { snprintf(t, n, "%d%%", sh->battery_pct); }

static void measure_right(struct shell *sh)
{
	struct bar *b = B(sh);
	const struct barm *m = &b->m;
	int p12 = rnd(12 * m->k), p8 = rnd(8 * m->k), p6 = rnd(6 * m->k), p10 = rnd(10 * m->k);
	char bt[16];
	battery_text(sh, bt, sizeof bt);
	/* the battery's outline is 20.2 of its 24 units wide (1.65 .. 21.85): the number starts p6 after the outline */
	int bat_vis = rnd((float)m->bat * 20.2f / 24.0f);
	int battery = sh->have_battery ? bat_vis + p6 + text_w(sh, VK_REGULAR, m->t_bat, bt) : 0;
	if (battery && sh->battery_charging) battery += bolt_w(m);       /* the lightning bolt left of the battery */
	/* the group: padding 12, icons 18, gaps 14 (at the mock-up's size); the battery block only where there is a battery */
	/* (the Wi-Fi drawing starts about 2.6 of its 24 units into its box: as much again after the number, for balance) */
	b->group_w = p12 + m->sicon + m->sgap + m->sicon + (battery ? m->sgap + battery + rnd((float)m->sicon * 2.6f / 24.0f) : 0) + p12;
	int tw = text_w(sh, VK_SEMIBOLD, m->t_time, "12:00 AM"), dw = text_w(sh, VK_REGULAR, m->t_date, "30/30/3030");
	b->clock_w = tw > dw ? tw : dw;
	b->right_w = 1 + p8 + b->group_w + p8 + b->clock_w + p6 + p10 + 1;
}

static void right_place(struct shell *sh, int animate)
{
	struct bar *b = B(sh);
	panel_resize(b->right, b->right_w, b->m.h);
	int bar = sh->look.bar;
	panel_move(b->right, sh->W - (bar ? 4 : PILL_MARGIN) - b->right_w, sh->H - (bar ? 0 : PILL_MARGIN) - b->m.h, animate);
	panel_damage(b->right);
}

void bar_redraw(struct shell *sh)
{
	struct bar *b = B(sh);
	if (!b->right) return;
	int old = b->right_w;
	measure_right(sh);
	if (b->right_w != old) right_place(sh, b->right->shown);
	panel_damage(b->right);             /* (the centre pill shows nothing of this: it was drawn again every minute too) */
}

/* ---- drawing ----------------------------------------------------------------------------------------------------------- */

static uint32_t button_fill(int lit, int hover, int down)
{
	return down ? C_PRESSED : (lit || hover) ? C_ACTIVE : 0;
}

static void mid_draw(struct panel *p, struct vk_canvas *c)
{
	struct shell *sh = p->data;
	struct bar *b = B(sh);
	int sc = sh->scale;
	const struct barm *m = &b->m;
	float k = m->k;
	if (!sh->look.bar)
		vk_rrect_border(c, 0, 0, (float)(p->w * sc), (float)(m->h * sc), (float)(m->h * sc) / 2, (float)sc, back_col(sh, C_PILL), back_col(sh, C_PEDGE));
	else vk_rrect(c, 0, 0, (float)(p->w * sc), (float)(m->h * sc), 0, VK_RGBA(C_PILL, 1));   /* (the bar behind draws; this keeps the panel's area) */
	for (int i = 0; i < b->nitems; i++) {
		struct bar_item *it = &b->items[i];
		float x = (float)(it->x * sc), y = (float)((m->h - m->item) / 2 * sc);
		if (it->kind == ITEM_DIVIDER) {
			vk_rrect(c, x + (float)(4 * sc), (float)((m->h - m->div_h) / 2 * sc), (float)sc, (float)(m->div_h * sc), 0, C_PBORDER);
			continue;
		}
		int lit = it->kind == ITEM_HOME ? sh->home.open : it->focused;
		uint32_t fill = button_fill(lit, b->mid_hover == i, b->mid_down == i && b->mid_hover == i);
		if (fill) vk_rrect(c, x, y, (float)(m->item * sc), (float)(m->item * sc), 12 * k * (float)sc, fill);
		int isz = m->icon * sc, ix = (int)x + (m->item * sc - isz) / 2, iy = (int)y + (m->item * sc - isz) / 2;
		if (it->kind == ITEM_HOME) {
			vk_icon(c, VK_ICON_HOME, ix, iy, isz, C_BTEXT);
			continue;
		}
		struct app *a = it->app >= 0 ? &sh->apps[it->app] : NULL;
		draw_app_icon(sh, c, a, it->app_id, ix, iy, isz);
		float it_s = (float)(m->item * sc), u = k * (float)sc;     /* the item's size and one mock-up pixel, physical */
		if (it->running) {
			if (it->focused) vk_rrect(c, x + (it_s - 14 * u) / 2, y + it_s - 6 * u, 14 * u, 3 * u, 1.5f * u, C_LIGHT);
			else vk_rrect(c, x + (it_s - 4 * u) / 2, y + it_s - 6 * u, 4 * u, 3 * u, 1.5f * u, C_BTEXT2);
		}
		if (it->nwin > 1) {                                   /* the number of windows (Claude's drawing: not in the mock-up) */
			char n[16];
			snprintf(n, sizeof n, "%d", it->nwin > 9 ? 9 : it->nwin);
			float bx = x + it_s - 15 * u, by = y + 1 * u;
			vk_rrect_border(c, bx, by, 14 * u, 14 * u, 7 * u, (float)sc, C_ACCENT, C_PILL);
			int fs = rnd(10 * u), bs = rnd(14 * u);
			int tw = vk_text_width(sh->font, VK_SEMIBOLD, fs, n);
			vk_text(c, sh->font, VK_SEMIBOLD, fs, (int)bx + (bs - tw) / 2, (int)by, bs, n, C_TEXT, bs);
		}
	}
}

static void right_draw(struct panel *p, struct vk_canvas *c)
{
	struct shell *sh = p->data;
	struct bar *b = B(sh);
	int sc = sh->scale;
	const struct barm *m = &b->m;
	float k = m->k;
	if (!sh->look.bar)
		vk_rrect_border(c, 0, 0, (float)(p->w * sc), (float)(m->h * sc), (float)(m->h * sc) / 2, (float)sc, back_col(sh, C_PILL), back_col(sh, C_PEDGE));
	else vk_rrect(c, 0, 0, (float)(p->w * sc), (float)(m->h * sc), 0, VK_RGBA(C_PILL, 1));
	float gx = (float)((1 + rnd(8 * k)) * sc), gy = (float)(((m->h - m->grp_h) / 2) * sc);
	uint32_t fill = button_fill(sh->quick.open, b->right_hover, b->right_down && b->right_hover);
	if (fill) vk_rrect(c, gx, gy, (float)(b->group_w * sc), (float)(m->grp_h * sc), (float)(m->grp_h * sc) / 2, fill);
	int x = (int)gx + rnd(12 * k) * sc, iy = (int)gy + (m->grp_h - m->sicon) / 2 * sc;
	/* Wi-Fi */
	int icon = VK_ICON_WIFI;
	uint32_t col = C_BTEXT;
	if (!strcmp(sh->wifi_state, "connected")) { }
	else if (!strcmp(sh->wifi_state, "connecting") || !strcmp(sh->wifi_state, "scanning")) col = C_BTEXT2;
	else if (!strcmp(sh->wifi_state, "unknown")) col = C_DISABLED;
	else { icon = VK_ICON_WIFI_OFF; col = C_BTEXT2; }
	vk_icon(c, icon, x, iy, m->sicon * sc, col);
	x += (m->sicon + m->sgap) * sc;
	/* volume */
	vk_icon(c, (sh->muted || sh->volume == 0) ? VK_ICON_VOLUME_MUTE : VK_ICON_VOLUME, x, iy, m->sicon * sc, C_BTEXT);
	x += (m->sicon + m->sgap) * sc;
	if (sh->have_battery) {
		if (sh->battery_charging) {                         /* the bolt's shape starts 9 of 24 units into its box */
			vk_icon(c, VK_ICON_BOLT, x - rnd((float)m->bat * 9.0f / 24.0f) * sc, (int)gy + (m->grp_h - m->bat) / 2 * sc, m->bat * sc, C_BTEXT);
			x += bolt_w(m) * sc;
		}
		/* the battery's outline starts 1.65 of its 24 units into its box: draw the box that much to the left */
		int bx = x - rnd((float)m->bat * 1.65f / 24.0f) * sc;
		vk_battery(c, bx, (int)gy + (m->grp_h - m->bat) / 2 * sc, m->bat * sc, sh->battery_pct, C_BTEXT);
		char t[16];
		battery_text(sh, t, sizeof t);
		draw_text(sh, c, VK_REGULAR, m->t_bat, (float)x / (float)sc + (float)rnd((float)m->bat * 20.2f / 24.0f) + 6 * k, gy / (float)sc, (float)m->grp_h, t, C_BTEXT, 60 * k);
	}
	/* clock and date, right-aligned (at the mock-up's 56: the time's box from 13.6, the date's from 29.7) */
	float cx_end = (float)(p->w - 1) - rnd(10 * k) - rnd(6 * k);
	int tw = text_w(sh, VK_SEMIBOLD, m->t_time, sh->clock_time), dw = text_w(sh, VK_REGULAR, m->t_date, sh->clock_date);
	draw_text(sh, c, VK_SEMIBOLD, m->t_time, cx_end - (float)tw, 13.6f * k, 16.1f * k, sh->clock_time, C_BTEXT, 80 * k);
	draw_text(sh, c, VK_REGULAR, m->t_date, cx_end - (float)dw, 29.7f * k, 12.65f * k, sh->clock_date, C_BTEXT2, 80 * k);
}

/* The bar across the bottom (style "bar"): only the background, with a line along its top. */
static void back_draw(struct panel *p, struct vk_canvas *c)
{
	struct shell *sh = p->data;
	int sc = sh->scale;
	vk_rrect(c, 0, 0, (float)(p->w * sc), (float)(p->h * sc), 0, back_col(sh, C_PILL));
	vk_rrect(c, 0, 0, (float)(p->w * sc), (float)sc, 0, back_col(sh, C_PEDGE));
}

/* ---- the pointer ----------------------------------------------------------------------------------------------------------- */

static int mid_hit(struct shell *sh, int x, int y)
{
	struct bar *b = B(sh);
	if (y < (b->m.h - b->m.item) / 2 || y >= (b->m.h + b->m.item) / 2) return -1;
	for (int i = 0; i < b->nitems; i++)
		if (b->items[i].kind != ITEM_DIVIDER && x >= b->items[i].x && x < b->items[i].x + b->items[i].w) return i;
	return -1;
}

static int group_hit(struct shell *sh, int x, int y)
{
	struct bar *b = B(sh);
	int gx = 1 + rnd(8 * b->m.k);
	return x >= gx && x < gx + b->group_w && y >= (b->m.h - b->m.grp_h) / 2 && y < (b->m.h + b->m.grp_h) / 2;
}

static void mid_motion(struct panel *p, int x, int y)
{
	struct shell *sh = p->data;
	int h = mid_hit(sh, x, y);
	if (h != sh->bar.mid_hover) { sh->bar.mid_hover = h; panel_damage(p); }
	preview_hover(sh, h);
}

static void mid_enter(struct panel *p, int x, int y) { mid_motion(p, x, y); }

static void mid_leave(struct panel *p)
{
	struct shell *sh = p->data;
	if (sh->bar.mid_hover != -1 || sh->bar.mid_down != -1) { sh->bar.mid_hover = -1; sh->bar.mid_down = -1; panel_damage(p); }
	preview_hover(sh, -1);
}

void bar_activate_app(struct shell *sh, const char *app_id, int app)
{
	int n = windows_of(sh, app_id);
	if (n == 0) {
		if (app_starting(sh, app_id)) return;                   /* still starting: a second click starts nothing */
		if (app >= 0 && launch_app(sh, &sh->apps[app]) != 0) {
			char t[160];
			snprintf(t, sizeof t, "Could not start %s", sh->apps[app].name);
			cards_notify(sh, "close", t, "The system would not start it. The reason is in the log.");
		}
		return;
	}
	struct win *act = window_active(sh);
	if (act && !strcmp(act->app_id, app_id)) voidix_shell_minimize_window(sh->vs, act->id);       /* only that window */
	else {
		struct win *w = window_latest_of(sh, app_id);
		if (w) voidix_shell_activate_window(sh->vs, w->id);
	}
}

static void mid_button(struct panel *p, int x, int y, unsigned button, int down)
{
	struct shell *sh = p->data;
	struct bar *b = B(sh);
	int h = mid_hit(sh, x, y);
	if (button == BTN_LEFT && down) {
		/* The left button acts the moment it is pressed (maintainer, 2026-10-18: on a clickpad, acting on release came
		   100 to 200 ms later and the animations felt late). The release only ends the pressed look. */
		b->mid_down = h;
		panel_damage(p);
		preview_close(sh);
		if (h < 0) return;
		struct bar_item *it = &b->items[h];
		if (it->kind == ITEM_HOME) { home_toggle(sh); return; }
		shell_close_menus(sh, NULL);
		bar_activate_app(sh, it->app_id, it->app);
		return;
	}
	if (down) return;
	b->mid_down = -1;
	panel_damage(p);
	if (h < 0) return;
	if (button == BTN_RIGHT && b->items[h].kind == ITEM_APP) {
		ctx_open_pill(sh, h, x, y);
	}
}

static void right_motion(struct panel *p, int x, int y)
{
	struct shell *sh = p->data;
	int h = group_hit(sh, x, y);
	if (h != sh->bar.right_hover) { sh->bar.right_hover = h; panel_damage(p); }
}

static void right_enter(struct panel *p, int x, int y) { right_motion(p, x, y); }

static void right_leave(struct panel *p)
{
	struct shell *sh = p->data;
	if (sh->bar.right_hover || sh->bar.right_down) { sh->bar.right_hover = 0; sh->bar.right_down = 0; panel_damage(p); }
}

static void right_button(struct panel *p, int x, int y, unsigned button, int down)
{
	struct shell *sh = p->data;
	struct bar *b = B(sh);
	int in = group_hit(sh, x, y);
	if (button != BTN_LEFT) return;
	if (down) {                                  /* acts on press, like the pill (decision of 2026-10-18) */
		b->right_down = in;
		panel_damage(p);
		if (in) quick_toggle(sh);          /* the clock and the date do nothing (decision of 2026-10-18) */
		return;
	}
	b->right_down = 0;
	panel_damage(p);
}

static const struct panel_ops mid_ops = { .draw = mid_draw, .enter = mid_enter, .leave = mid_leave, .motion = mid_motion, .button = mid_button };
static const struct panel_ops right_ops = { .draw = right_draw, .enter = right_enter, .leave = right_leave, .motion = right_motion, .button = right_button };
static const struct panel_ops back_ops = { .draw = back_draw };

/* ---- start and hide ---------------------------------------------------------------------------------------------------------- */

/* The bar's own panel (style "bar"): it must lie behind the centre and right panels, and panels of one layer are stacked in
   the order they were made, so it is made first (and when the style changes to "bar" later, the other two are made again
   after it). Dropped with the pills. */
static void back_place(struct shell *sh)
{
	struct bar *b = B(sh);
	if (!b->back) return;
	panel_resize(b->back, sh->W, b->m.h);
	panel_move(b->back, 0, sh->H - b->m.h, 0);
	panel_damage(b->back);
}

static void make_panels(struct shell *sh)
{
	struct bar *b = B(sh);
	if (sh->look.bar) { b->back = panel_new(sh, VOIDIX_SHELL_LAYER_BAR, &back_ops, sh); back_place(sh); }
	b->mid = panel_new(sh, VOIDIX_SHELL_LAYER_BAR, &mid_ops, sh);
	b->right = panel_new(sh, VOIDIX_SHELL_LAYER_BAR, &right_ops, sh);
	b->mid_hover = b->mid_down = -1;
	b->right_hover = b->right_down = 0;
	b->mid_w = -1;
	measure_right(sh);
	right_place(sh, 0);
	bar_rebuild(sh, 1);
	if (!b->hidden) {
		if (b->back) panel_show(b->back, VOIDIX_PANEL_EFFECT_FADE);
		panel_show(b->mid, VOIDIX_PANEL_EFFECT_FADE);
		panel_show(b->right, VOIDIX_PANEL_EFFECT_FADE);
	}
}

void bar_init(struct shell *sh)
{
	bar_metrics(sh);
	make_panels(sh);
}

void bar_apply_look(struct shell *sh)
{
	struct bar *b = B(sh);
	if (!b->mid) return;
	bar_metrics(sh);
	b->mid_hover = b->mid_down = -1;                         /* (the buttons move: what was under the pointer is not any more) */
	b->right_hover = b->right_down = 0;
	if (sh->look.bar && !b->back) {                          /* pills to bar: the bar first, then the other two again */
		panel_destroy(b->mid);
		panel_destroy(b->right);
		make_panels(sh);
	} else {
		if (!sh->look.bar && b->back) { panel_destroy(b->back); b->back = NULL; }
		back_place(sh);
		measure_right(sh);
		right_place(sh, 0);
		b->mid_w = -1;                                       /* (placed again even if its items are the same) */
		bar_rebuild(sh, 1);
		panel_damage(b->mid);
		panel_damage(b->right);
	}
	voidix_shell_set_reserved(sh->vs, (uint32_t)shell_reserved(sh));
}

void bar_set_hidden(struct shell *sh, int hidden)
{
	struct bar *b = B(sh);
	if (!b->mid || hidden == b->hidden) return;
	b->hidden = hidden;
	if (hidden) {
		if (b->back) panel_hide(b->back, VOIDIX_PANEL_EFFECT_FADE);
		panel_hide(b->mid, VOIDIX_PANEL_EFFECT_FADE);
		panel_hide(b->right, VOIDIX_PANEL_EFFECT_FADE);
	} else {
		if (b->back) panel_show(b->back, VOIDIX_PANEL_EFFECT_FADE);
		panel_show(b->mid, VOIDIX_PANEL_EFFECT_FADE);
		panel_show(b->right, VOIDIX_PANEL_EFFECT_FADE);
	}
}

struct shcol shcol;

static uint32_t shade(uint32_t base, int dr, int dg, int db)
{
	int r = (int)(base >> 16 & 255) + dr, g = (int)(base >> 8 & 255) + dg, b = (int)(base & 255) + db;
	r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
	return VK_RGB((uint32_t)(r << 16 | g << 8 | b));
}

static uint32_t mix(uint32_t a, uint32_t b, float t)   /* a to b, t 0..1 */
{
	uint32_t o = 0;
	for (int sh = 0; sh <= 16; sh += 8) {
		float x = (float)(a >> sh & 255) + ((float)(b >> sh & 255) - (float)(a >> sh & 255)) * t;
		o |= (uint32_t)(x + 0.5f) << sh;
	}
	return VK_RGB(o);
}

void shell_colours(const struct look *l)
{
	struct shcol *c = &shcol;
	c->pill = VK_RGB(l->pill);
	c->pborder = shade(l->pill, 0x20, 0x22, 0x28);
	/* outer edges dark, not light (maintainer, 2026-12-15: "light highlights look pretty bad") */
	c->pedge = mix(l->pill, 0x000000, 0.55f);
	c->btext = VK_RGB(l->pilltext);
	c->btext2 = l->pilltext == LOOK_PILLTEXT_DEFAULT && l->pill == LOOK_PILL_DEFAULT ? VK_RGB(0x8c93a3)   /* (as before) */
	          : mix(l->pilltext, l->pill, 0.42f);
	c->menu = VK_RGB(l->menus);
	c->card = shade(l->menus, -6, -6, -6);
	c->border = shade(l->menus, 0x1a, 0x1c, 0x22);
	c->edge = mix(l->menus, 0x000000, 0.55f);
	c->quiet = shade(l->menus, 0x0e, 0x10, 0x14);
	c->tile = shade(l->menus, 0x0a, 0x0b, 0x0d);
	c->tile_off = shade(l->menus, 2, 2, 1);
	c->field = shade(l->menus, -0x0b, -0x0c, -0x0e);
	c->accent = VK_RGB(l->accent);
	c->active = l->accent == LOOK_ACCENT_DEFAULT ? VK_RGB(0x1f3a5f) : mix(l->menus, l->accent, 0.42f);
	c->light = l->accent == LOOK_ACCENT_DEFAULT ? VK_RGB(0x8fb4ee) : mix(l->accent, 0xffffff, 0.45f);
}

/* Auto-hide (maintainer, 2026-12-15: in Settings, with the pill or bar fully see-through): while a maximised window is on the
   screen (it then reaches the bottom edge, vcomp's wm.c) the pill or bar is hidden, and it comes back while the pointer is
   where it sits (the compositor's "reveal") or the start menu or another of its menus is open (the Windows key opens the
   start menu). Called once per turn of the main loop: it only compares a few numbers unless something changed. */
void bar_autohide(struct shell *sh)
{
	struct bar *b = B(sh);
	if (!b->mid) return;
	int on = look_autohide(&sh->look), rv[4] = { 0, 0, 0, 0 };
	if (on) {
		int h = shell_reserved(sh);
		rv[1] = sh->H - h; rv[2] = sh->W; rv[3] = h;
	}
	if (memcmp(rv, b->rv, sizeof rv) && sh->vs && wl_proxy_get_version((struct wl_proxy *)sh->vs) >= 3) {
		memcpy(b->rv, rv, sizeof rv);
		voidix_shell_set_reveal(sh->vs, rv[0], rv[1], rv[2], rv[3]);
	}
	int covered = 0;
	for (int i = 0; on && i < sh->nwins && !covered; i++) {
		struct win *w = &sh->wins[i];
		covered = w->used && (w->flags & VOIDIX_SHELL_WINDOW_FLAG_MAXIMIZED) && !(w->flags & VOIDIX_SHELL_WINDOW_FLAG_MINIMIZED);
	}
	int menus = sh->home.open || sh->quick.open || sh->ctx.open || sh->preview.open;
	bar_set_hidden(sh, sh->fullscreen || (covered && !b->reveal_in && !menus));
}

/* ---- the look (Settings' Personalisation page) --------------------------------------------------------------------------- */

void look_init(struct shell *sh)
{
	look_read(sh->look_dir, &sh->look);
	shell_colours(&sh->look);
	mkdir(sh->look_dir, 0755);
	sh->look_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (sh->look_fd >= 0 && inotify_add_watch(sh->look_fd, sh->look_dir, IN_MOVED_TO | IN_CLOSE_WRITE) < 0) {
		shell_log("cannot watch %s: a new look shows after a restart", sh->look_dir);
		close(sh->look_fd);
		sh->look_fd = -1;
	}
}

void look_event(struct shell *sh)
{
	char buf[4096];
	while (read(sh->look_fd, buf, sizeof buf) > 0) {}
	struct look l;
	look_read(sh->look_dir, &l);
	if (l.pill != sh->look.pill || l.pilltext != sh->look.pilltext || l.accent != sh->look.accent || l.menus != sh->look.menus) {
		shell_colours(&l);
		panel_damage_all(sh);
	}
	if (l.bar == sh->look.bar && l.left == sh->look.left && l.size == sh->look.size && l.icons == sh->look.icons && l.opacity == sh->look.opacity) {
		sh->look = l;                                        /* (only the wallpaper changed: that is the compositor's) */
		return;
	}
	sh->look = l;
	shell_close_menus(sh, NULL);
	bar_apply_look(sh);
	home_place(sh);
	quick_place(sh);
	shell_log("look: %s, apps %s, size %d, opacity %d%%", l.bar ? "bar" : "pills", l.left ? "left" : "centre", l.size, l.opacity);
}
