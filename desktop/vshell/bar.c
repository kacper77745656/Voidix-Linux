/* The two pills at the bottom: the centre pill (home button, pinned apps, open apps) and the right pill (status group and
   clock). Sizes from the mock-up: 56 high, fully rounded, 12 from the screen edges. See shell.h. */
#include "shell.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ITEM 40
#define PAD 8
#define GAP 4
#define DIV_W 9              /* 1 wide with 4 either side */

static struct bar *B(struct shell *sh) { return &sh->bar; }

/* ---- the items of the centre pill -------------------------------------------------------------------------------------- */

static void add_item(struct bar *b, int kind, int app, const char *app_id, int nwin, int focused, int pinned)
{
	if (b->nitems >= (int)(sizeof b->items / sizeof b->items[0])) return;
	struct bar_item *it = &b->items[b->nitems++];
	memset(it, 0, sizeof *it);
	it->kind = kind;
	it->app = app;
	if (app_id) snprintf(it->app_id, sizeof it->app_id, "%s", app_id);
	it->nwin = nwin;
	it->running = nwin > 0;
	it->focused = focused;
	it->pinned = pinned;
	it->w = kind == ITEM_DIVIDER ? DIV_W : ITEM;
}

void bar_rebuild(struct shell *sh, int force)
{
	struct bar *b = B(sh);
	if (!b->mid) return;
	struct bar_item old[sizeof b->items / sizeof b->items[0]];
	int nold = b->nitems;
	memcpy(old, b->items, sizeof(struct bar_item) * (size_t)nold);
	b->nitems = 0;
	struct win *act = window_active(sh);

	/* apps with windows that are not pinned, in the order their first window appeared */
	char open_ids[MAX_WINDOWS][128];
	uint32_t open_first[MAX_WINDOWS];
	int nopen = 0;
	for (int i = 0; i < MAX_WINDOWS; i++) {
		struct win *w = &sh->wins[i];
		if (!w->used || (is_pinned(sh, w->app_id) && app_index(sh, w->app_id) >= 0)) continue;      /* those are in the pinned group */
		int k;
		for (k = 0; k < nopen; k++) if (!strcmp(open_ids[k], w->app_id)) break;
		if (k == nopen) { snprintf(open_ids[nopen], sizeof open_ids[0], "%s", w->app_id); open_first[nopen++] = w->id; }
		else if (w->id < open_first[k]) open_first[k] = w->id;
	}
	for (int i = 0; i < nopen; i++)                 /* by first window, oldest first */
		for (int j = i + 1; j < nopen; j++)
			if (open_first[j] < open_first[i]) {
				char t[128]; uint32_t u = open_first[i];
				memcpy(t, open_ids[i], sizeof t); memcpy(open_ids[i], open_ids[j], sizeof t); memcpy(open_ids[j], t, sizeof t);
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

	int x = PAD + 1;
	for (int i = 0; i < b->nitems; i++) { b->items[i].x = x; x += b->items[i].w + GAP; }
	int w = x - GAP + PAD + 1;
	b->mid_hover = b->mid_hover >= b->nitems ? -1 : b->mid_hover;
	b->mid_down = -1;

	int same = !force && w == b->mid_w && nold == b->nitems && !memcmp(old, b->items, sizeof(struct bar_item) * (size_t)nold);
	if (same) return;
	int animate = b->mid->shown && w != b->mid_w;
	b->mid_w = w;
	panel_resize(b->mid, w, PILL_H);
	panel_move(b->mid, (sh->W - w) / 2, sh->H - PILL_MARGIN - PILL_H, animate);
	panel_damage(b->mid);
}

void bar_item_rect(struct shell *sh, int idx, int *x, int *y, int *w, int *h)
{
	struct bar *b = B(sh);
	*x = b->mid->x + b->items[idx].x;
	*y = b->mid->y + (PILL_H - ITEM) / 2;
	*w = b->items[idx].w;
	*h = ITEM;
}

/* ---- the right pill ---------------------------------------------------------------------------------------------------- */

static void measure_right(struct shell *sh)
{
	struct bar *b = B(sh);
	int battery = sh->have_battery ? 22 + 6 + text_w(sh, VK_REGULAR, 13, "100%") : 0;
	/* the group: padding 12, icons 18, gaps 14; the battery block only where there is a battery */
	b->group_w = 12 + 18 + 14 + 18 + (battery ? 14 + battery : 0) + 12;
	int tw = text_w(sh, VK_SEMIBOLD, 14, "12:00 AM"), dw = text_w(sh, VK_REGULAR, 11, "30/30/3030");
	b->clock_w = tw > dw ? tw : dw;
	b->right_w = 1 + 8 + b->group_w + 8 + b->clock_w + 6 + 10 + 1;
}

static void right_place(struct shell *sh, int animate)
{
	struct bar *b = B(sh);
	panel_resize(b->right, b->right_w, PILL_H);
	panel_move(b->right, sh->W - PILL_MARGIN - b->right_w, sh->H - PILL_MARGIN - PILL_H, animate);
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
	vk_rrect_border(c, 0, 0, (float)(p->w * sc), (float)(PILL_H * sc), (float)(PILL_H * sc) / 2, (float)sc, C_PILL, C_BORDER);
	for (int i = 0; i < b->nitems; i++) {
		struct bar_item *it = &b->items[i];
		float x = (float)(it->x * sc), y = (float)((PILL_H - ITEM) / 2 * sc);
		if (it->kind == ITEM_DIVIDER) {
			vk_rrect(c, x + (float)(4 * sc), (float)((PILL_H - 24) / 2 * sc), (float)sc, (float)(24 * sc), 0, C_BORDER);
			continue;
		}
		int lit = it->kind == ITEM_HOME ? sh->home.open : it->focused;
		uint32_t fill = button_fill(lit, b->mid_hover == i, b->mid_down == i && b->mid_hover == i);
		if (fill) vk_rrect(c, x, y, (float)(ITEM * sc), (float)(ITEM * sc), (float)(12 * sc), fill);
		int isz = 20 * sc, ix = (int)x + (ITEM * sc - isz) / 2, iy = (int)y + (ITEM * sc - isz) / 2;
		if (it->kind == ITEM_HOME) {
			vk_icon(c, VK_ICON_HOME, ix, iy, isz, C_TEXT);
			continue;
		}
		struct app *a = it->app >= 0 ? &sh->apps[it->app] : NULL;
		draw_app_icon(sh, c, a, it->app_id, ix, iy, isz);
		if (it->running) {
			if (it->focused) vk_rrect(c, x + (float)((ITEM - 14) * sc) / 2, y + (float)((ITEM - 3 - 3) * sc), (float)(14 * sc), (float)(3 * sc), (float)sc * 1.5f, C_LIGHT);
			else vk_rrect(c, x + (float)((ITEM - 4) * sc) / 2, y + (float)((ITEM - 3 - 3) * sc), (float)(4 * sc), (float)(3 * sc), (float)sc * 1.5f, C_TEXT2);
		}
		if (it->nwin > 1) {                                   /* the number of windows (Claude's drawing: not in the mock-up) */
			char n[16];
			snprintf(n, sizeof n, "%d", it->nwin > 9 ? 9 : it->nwin);
			float bx = x + (float)(ITEM - 15) * (float)sc, by = y + (float)(1 * sc);
			vk_rrect_border(c, bx, by, (float)(14 * sc), (float)(14 * sc), (float)(7 * sc), (float)sc, C_ACCENT, C_PILL);
			int tw = vk_text_width(sh->font, VK_SEMIBOLD, 10 * sc, n);
			vk_text(c, sh->font, VK_SEMIBOLD, 10 * sc, (int)bx + (14 * sc - tw) / 2, (int)by, 14 * sc, n, C_TEXT, 14 * sc);
		}
	}
}

static void right_draw(struct panel *p, struct vk_canvas *c)
{
	struct shell *sh = p->data;
	struct bar *b = B(sh);
	int sc = sh->scale;
	vk_rrect_border(c, 0, 0, (float)(p->w * sc), (float)(PILL_H * sc), (float)(PILL_H * sc) / 2, (float)sc, C_PILL, C_BORDER);
	float gx = (float)((1 + 8) * sc), gy = (float)(((PILL_H - 40) / 2) * sc);
	uint32_t fill = button_fill(sh->quick.open, b->right_hover, b->right_down && b->right_hover);
	if (fill) vk_rrect(c, gx, gy, (float)(b->group_w * sc), (float)(40 * sc), (float)(20 * sc), fill);
	int x = (int)gx + 12 * sc, iy = (int)gy + 11 * sc;
	/* Wi-Fi */
	int icon = VK_ICON_WIFI;
	uint32_t col = C_TEXT;
	if (!strcmp(sh->wifi_state, "connected")) { }
	else if (!strcmp(sh->wifi_state, "connecting") || !strcmp(sh->wifi_state, "scanning")) col = C_TEXT2;
	else if (!strcmp(sh->wifi_state, "unknown")) col = C_DISABLED;
	else { icon = VK_ICON_WIFI_OFF; col = C_TEXT2; }
	vk_icon(c, icon, x, iy, 18 * sc, col);
	x += (18 + 14) * sc;
	/* volume */
	vk_icon(c, (sh->muted || sh->volume == 0) ? VK_ICON_VOLUME_MUTE : VK_ICON_VOLUME, x, iy, 18 * sc, C_TEXT);
	x += (18 + 14) * sc;
	if (sh->have_battery) {
		vk_battery(c, x, (int)gy + 9 * sc, 22 * sc, sh->battery_pct, C_TEXT);
		char t[16];
		snprintf(t, sizeof t, "%d%%", sh->battery_pct);
		draw_text(sh, c, VK_REGULAR, 13, (float)x / (float)sc + 22 + 6, gy / (float)sc, 40, t, C_TEXT, 60);
	}
	/* clock and date, right-aligned */
	float cx_end = (float)(p->w - 1 - 10 - 6);
	int tw = text_w(sh, VK_SEMIBOLD, 14, sh->clock_time), dw = text_w(sh, VK_REGULAR, 11, sh->clock_date);
	draw_text(sh, c, VK_SEMIBOLD, 14, cx_end - (float)tw, 13.6f, 16.1f, sh->clock_time, C_TEXT, 80);
	draw_text(sh, c, VK_REGULAR, 11, cx_end - (float)dw, 29.7f, 12.65f, sh->clock_date, C_TEXT2, 80);
}

/* ---- the pointer ----------------------------------------------------------------------------------------------------------- */

static int mid_hit(struct shell *sh, int x, int y)
{
	struct bar *b = B(sh);
	if (y < (PILL_H - ITEM) / 2 || y >= (PILL_H + ITEM) / 2) return -1;
	for (int i = 0; i < b->nitems; i++)
		if (b->items[i].kind != ITEM_DIVIDER && x >= b->items[i].x && x < b->items[i].x + b->items[i].w) return i;
	return -1;
}

static int group_hit(struct shell *sh, int x, int y)
{
	struct bar *b = B(sh);
	return x >= 1 + 8 && x < 1 + 8 + b->group_w && y >= (PILL_H - 40) / 2 && y < (PILL_H + 40) / 2;
}

static void mid_motion(struct panel *p, int x, int y)
{
	struct shell *sh = p->data;
	int h = mid_hit(sh, x, y);
	if (h != sh->bar.mid_hover) { sh->bar.mid_hover = h; panel_damage(p); }
}

static void mid_enter(struct panel *p, int x, int y) { mid_motion(p, x, y); }

static void mid_leave(struct panel *p)
{
	struct shell *sh = p->data;
	if (sh->bar.mid_hover != -1 || sh->bar.mid_down != -1) { sh->bar.mid_hover = -1; sh->bar.mid_down = -1; panel_damage(p); }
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

/* ---- start and hide ---------------------------------------------------------------------------------------------------------- */

void bar_init(struct shell *sh)
{
	struct bar *b = B(sh);
	b->mid_hover = b->mid_down = -1;
	b->mid = panel_new(sh, VOIDIX_SHELL_LAYER_BAR, &mid_ops, sh);
	b->right = panel_new(sh, VOIDIX_SHELL_LAYER_BAR, &right_ops, sh);
	measure_right(sh);
	right_place(sh, 0);
	bar_rebuild(sh, 1);
	panel_show(b->mid, VOIDIX_PANEL_EFFECT_FADE);
	panel_show(b->right, VOIDIX_PANEL_EFFECT_FADE);
}

void bar_set_hidden(struct shell *sh, int hidden)
{
	struct bar *b = B(sh);
	if (!b->mid || hidden == b->hidden) return;
	b->hidden = hidden;
	if (hidden) {
		panel_hide(b->mid, VOIDIX_PANEL_EFFECT_FADE);
		panel_hide(b->right, VOIDIX_PANEL_EFFECT_FADE);
	} else {
		panel_show(b->mid, VOIDIX_PANEL_EFFECT_FADE);
		panel_show(b->right, VOIDIX_PANEL_EFFECT_FADE);
	}
}
