/* The home menu: a search field, the list of all apps (alphabetical) and the four power buttons. 360 wide, 16 corners, centred
   above the centre pill, from the mock-up. Opens from the home button or the Windows key; the keyboard goes to it (grab), so
   typing searches. See shell.h. */
#include "shell.h"
#include <ctype.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define HOME_W 360
#define INNER_X 17            /* 1 border + 16 padding */
#define INNER_W 326
#define ROW_H 40
#define MAX_ROWS 8
#define LIST_Y 70             /* 17 + 40 search + 13 */
#define BTN_W 75.5f
#define BTN_GAP LOOK_GAP

static struct home *H(struct shell *sh) { return &sh->home; }

static const struct { const char *label; int icon; const char *command; } power_buttons[4] = {
	{ "Lock", VK_ICON_LOCK, "lock" }, { "Sleep", VK_ICON_SLEEP, "sleep" },
	{ "Restart", VK_ICON_RESTART, "reboot" }, { "Shut down", VK_ICON_POWER, "poweroff" },
};

static int button_on(const struct shell *sh, int i) { return !sh->live || i >= 2; }          /* no lock and no sleep from the stick */

static int home_h(struct home *h) { return 170 + h->rows * ROW_H; }
static int footer_y(struct home *h) { return LIST_Y + h->rows * ROW_H + LOOK_INSET; }          /* the thin line */
static int btn_y(struct home *h) { return footer_y(h) + 1 + LOOK_INSET; }

/* ---- the list ---------------------------------------------------------------------------------------------------------- */

static int contains_nocase(const char *hay, const char *needle, int *prefix)
{
	size_t n = strlen(needle);
	*prefix = 0;
	if (!n) return 1;
	for (const char *p = hay; *p; p++)
		if (!strncasecmp(p, needle, n)) { *prefix = p == hay; return 1; }
	return 0;
}

void home_refilter(struct shell *sh)
{
	struct home *h = H(sh);
	/* the names that start with the query first, then the others that contain it (each in the apps' order): the first ones
	   fill the list from the front, the others from the back, which is then turned round and moved up */
	int *g = vk_grow(h->list, &h->list_cap, sh->napps, sizeof *h->list);
	int n = g ? sh->napps : 0;                       /* (no memory: an empty list) */
	if (g) h->list = g;
	int npre = 0, back = n;
	for (int i = 0; i < n; i++) {
		int prefix;
		if (!contains_nocase(sh->apps[i].name, h->query, &prefix)) continue;
		if (prefix) h->list[npre++] = i; else h->list[--back] = i;
	}
	for (int a = back, b = n - 1; a < b; a++, b--) { int t = h->list[a]; h->list[a] = h->list[b]; h->list[b] = t; }
	if (n > back) memmove(h->list + npre, h->list + back, sizeof *h->list * (size_t)(n - back));
	h->n = npre + n - back;
	/* Anchor search and the power row while filtering. Empty slots have no hit target. */
	h->rows = n < 1 ? 1 : n > MAX_ROWS ? MAX_ROWS : n;
	if (h->sel >= h->n) h->sel = h->n ? h->n - 1 : 0;
	int max = h->n > h->rows ? (h->n - h->rows) * ROW_H : 0;
	if (h->scroll > max) h->scroll = max;
	h->recoil.peak = 0;
}

/* Above the pill (centred), or above the home button at the left when the bar has its apps on the left (Personalisation). */
static void place(struct shell *sh)
{
	struct home *h = H(sh);
	panel_resize(h->p, HOME_W, home_h(h));
	int x = sh->look.bar && sh->look.left ? PILL_MARGIN : (sh->W - HOME_W) / 2;
	panel_move(h->p, x, shell_menu_bottom(sh) - home_h(h), 0);
	panel_damage(h->p);
}

static void keep_selected_visible(struct home *h)
{
	int top = h->sel * ROW_H;
	int bottom = top + ROW_H - h->rows * ROW_H;
	if (top < h->scroll) h->scroll = top;
	if (bottom > h->scroll) h->scroll = bottom;
	h->recoil.peak = 0;
}

static void draw_list(struct panel *p, struct vk_canvas *canvas)
{
	struct shell *sh = p->sh;
	struct home *h = H(sh);
	int sc = sh->scale;
	int shift = 0;
	if (h->recoil.peak)
		shift = look_rebound(&h->recoil, now_ms(), look_anim_ms(&sh->look), 0, LOOK_INSET);
	if (shift) panel_next_frame(p);
	h->offset = (int)(h->scroll + 0.5) - shift;
	/* Clip the two partial rows without copying the search field or footer. */
	struct vk_canvas list = { canvas->w, h->rows * ROW_H * sc, vk_row(canvas, LIST_Y * sc), canvas->w };
	int first = h->offset > 0 ? h->offset / ROW_H : 0;
	for (int r = first; r < h->n; r++) {
		int y = r * ROW_H - h->offset;
		if (y >= h->rows * ROW_H) break;
		struct app *app = &sh->apps[h->list[r]];
		if (r == h->sel)
			vk_soft_rect(&list, INNER_X * sc, y * sc, INNER_W * sc, ROW_H * sc, 13 * sc,
			         h->down_row == r ? C_PRESSED : C_ACTIVE);
		draw_app_icon(sh, &list, app, app->name, (INNER_X + 12) * sc, (y + 10) * sc, 20 * sc);
		draw_text(sh, &list, VK_REGULAR, 14, INNER_X + 44, y, ROW_H, app->name, C_TEXT, INNER_W - 64);
	}
}

/* ---- drawing ----------------------------------------------------------------------------------------------------------- */

static void home_draw(struct panel *p, struct vk_canvas *c)
{
	struct shell *sh = p->data;
	struct home *h = H(sh);
	int sc = sh->scale;
	vk_soft_border(c, 0, 0, (float)(HOME_W * sc), (float)(home_h(h) * sc), (float)(20 * sc), 1, C_MENU, C_EDGE);

	/* the search field */
	vk_soft_border(c, (float)(INNER_X * sc), (float)(17 * sc), (float)(INNER_W * sc), (float)(40 * sc), (float)(13 * sc), (float)sc, C_FIELD, C_LIGHT);
	vk_icon(c, VK_ICON_SEARCH, (INNER_X + 1 + 12) * sc, (17 + 11) * sc, 18 * sc, C_TEXT2);
	float tx = (float)(INNER_X + 1 + 12 + 18 + 10);
	if (h->query[0]) {
		int w = draw_text(sh, c, VK_REGULAR, 14, tx, 17, 40, h->query, C_TEXT, (float)(INNER_W - 1 - 12 - 18 - 10 - 12 - 4));
		vk_rrect(c, (tx + (float)w + 1) * (float)sc, (float)(28 * sc), (float)sc, (float)(18 * sc), 0, C_TEXT);
	} else {
		vk_rrect(c, tx * (float)sc, (float)(28 * sc), (float)sc, (float)(18 * sc), 0, C_TEXT);
		draw_text(sh, c, VK_REGULAR, 14, tx + 2, 17, 40, "Search apps", C_DISABLED, 200);
	}

	/* the apps */
	if (h->n == 0) {
		draw_text(sh, c, VK_REGULAR, 14, (float)(INNER_X + 12), (float)LIST_Y, ROW_H, "No apps found", C_TEXT2, 250);
	}
	draw_list(p, c);
	if (h->n > h->rows) {                                   /* where the visible part is, a thin bar at the right edge */
		float track = (float)(h->rows * ROW_H - 8), len = track * (float)h->rows / (float)h->n;
		float top = (float)(LIST_Y + 4) + (track - len) * (float)h->scroll / (float)((h->n - h->rows) * ROW_H);
		vk_rrect(c, (float)((INNER_X + INNER_W - 5) * sc), top * (float)sc, (float)(3 * sc), len * (float)sc, (float)sc * 1.5f, C_BORDER);
	}

	/* the line and the power buttons */
	vk_rrect(c, (float)(INNER_X * sc), (float)(footer_y(h) * sc), (float)(INNER_W * sc), 1, 0, C_QUIET);
	for (int i = 0; i < 4; i++) {
		float x = (float)INNER_X + (float)i * (BTN_W + BTN_GAP), y = (float)btn_y(h);
		uint32_t fill = h->down_btn == i && h->hover_btn == i ? C_PRESSED : h->hover_btn == i ? C_TILE : 0;
		if (fill) vk_rrect(c, x * (float)sc, y * (float)sc, BTN_W * (float)sc, (float)(56 * sc), (float)(8 * sc), fill);
		vk_icon(c, power_buttons[i].icon, (int)((x + (BTN_W - 18) / 2) * (float)sc), (int)((y + 9.5f) * (float)sc), 18 * sc, button_on(sh, i) ? C_TEXT : C_DISABLED);
		int w = text_w(sh, VK_REGULAR, 12, power_buttons[i].label);
		draw_text(sh, c, VK_REGULAR, 12, x + (BTN_W - (float)w) / 2, y + 31.5f, 15, power_buttons[i].label, button_on(sh, i) ? C_TEXT : C_DISABLED, BTN_W);
	}
}

/* ---- what is under the pointer ----------------------------------------------------------------------------------------------- */

static int row_at(struct shell *sh, int x, int y)
{
	struct home *h = H(sh);
	if (x < INNER_X || x >= INNER_X + INNER_W || y < LIST_Y || y >= LIST_Y + h->rows * ROW_H) return -1;
	int pos = y - LIST_Y + h->offset;
	if (pos < 0) return -1;
	int r = pos / ROW_H;
	return r < h->n ? r : -1;
}

static int button_at(struct shell *sh, int x, int y)
{
	struct home *h = H(sh);
	if (y < btn_y(h) || y >= btn_y(h) + 56) return -1;
	for (int i = 0; i < 4; i++) {
		float bx = (float)INNER_X + (float)i * (BTN_W + BTN_GAP);
		if ((float)x >= bx && (float)x < bx + BTN_W) return button_on(sh, i) ? i : -1;
	}
	return -1;
}

static void home_motion(struct panel *p, int x, int y)
{
	struct shell *sh = p->data;
	struct home *h = H(sh);
	int r = row_at(sh, x, y), b = button_at(sh, x, y);
	if (b != h->hover_btn) { h->hover_btn = b; panel_damage(p); }
	if (r >= 0 && r != h->sel) { h->sel = r; panel_damage(p); }            /* hovering moves the highlight */
}

static void home_leave(struct panel *p)
{
	struct shell *sh = p->data;
	struct home *h = H(sh);
	if (h->hover_btn != -1 || h->down_btn != -1 || h->down_row != -1) { h->hover_btn = -1; h->down_btn = -1; h->down_row = -1; panel_damage(p); }
}

void home_launch_selected(struct shell *sh)
{
	struct home *h = H(sh);
	if (h->sel < 0 || h->sel >= h->n) return;
	struct app *a = &sh->apps[h->list[h->sel]];
	char id[64];
	snprintf(id, sizeof id, "%s", a->id);
	home_close(sh);
	bar_activate_app(sh, id, app_index(sh, id));
}

static void home_button(struct panel *p, int x, int y, unsigned button, int down)
{
	struct shell *sh = p->data;
	struct home *h = H(sh);
	int r = row_at(sh, x, y), b = button_at(sh, x, y);
	if (down) {
		if (button == BTN_LEFT) { h->down_row = r; h->down_btn = b; panel_damage(p); }
		return;
	}
	int dr = h->down_row, db = h->down_btn;
	h->down_row = h->down_btn = -1;
	panel_damage(p);
	if (button == BTN_LEFT) {
		if (r >= 0 && r == dr) { h->sel = r; home_launch_selected(sh); }
		else if (b >= 0 && b == db) {
			home_close(sh);
			if (b >= 2) ask_power(sh, b == 2, 0);             /* restart or off: unsaved work is asked about first */
			else power_send(sh, "%s", power_buttons[b].command);
		}
	} else if (button == BTN_RIGHT && r >= 0) {
		h->sel = r;
		ctx_open_home_row(sh, h->list[r], x + p->x, y + p->y);
	}
}

static void home_axis(struct panel *p, int x, int y, double v)
{
	(void)x; (void)y;
	struct shell *sh = p->data;
	struct home *h = H(sh);
	if (h->n <= h->rows || !v) return;
	int max = (h->n - h->rows) * ROW_H;
	double wanted = h->scroll + (sh->scroll_wheel ? v * ROW_H / 10 : v);
	h->scroll = wanted < 0 ? 0 : wanted > max ? max : wanted;
	int excess = (int)(wanted - h->scroll);
	if (excess && !sh->scroll_wheel)
		look_rebound(&h->recoil, now_ms(), look_anim_ms(&sh->look), excess, LOOK_INSET);
	else h->recoil.peak = 0;
	panel_damage(p);
}

/* ---- the keyboard ------------------------------------------------------------------------------------------------------------ */

static void home_key(struct panel *p, unsigned code, int down)
{
	struct shell *sh = p->data;
	struct home *h = H(sh);
	if (!down) return;
	switch (code) {
	case KEY_ESC: home_close(sh); return;
	case KEY_ENTER: case KEY_KPENTER: home_launch_selected(sh); return;
	case KEY_UP: if (h->sel > 0) h->sel--; keep_selected_visible(h); break;
	case KEY_DOWN: if (h->sel + 1 < h->n) h->sel++; keep_selected_visible(h); break;
	case KEY_PAGEUP: h->sel -= h->rows; if (h->sel < 0) h->sel = 0; keep_selected_visible(h); break;
	case KEY_PAGEDOWN: h->sel += h->rows; if (h->sel >= h->n) h->sel = h->n ? h->n - 1 : 0; keep_selected_visible(h); break;
	case KEY_HOME: h->sel = 0; keep_selected_visible(h); break;
	case KEY_END: h->sel = h->n ? h->n - 1 : 0; keep_selected_visible(h); break;
	case KEY_BACKSPACE: {
		size_t n = strlen(h->query);
		if (!n) return;
		while (n > 1 && ((unsigned char)h->query[n - 1] & 0xc0) == 0x80) n--;      /* a whole UTF-8 character */
		h->query[n - 1] = 0;
		h->sel = 0;
		h->scroll = 0;
		home_refilter(sh);
		break;
	}
	default: {
		if (sh->mod_ctrl || sh->mod_alt) return;
		uint32_t cp = vk_key_char(code, sh->mod_shift, sh->caps, sh->mod_altgr);
		char u[5];
		int n = cp >= 32 ? vk_utf8(cp, u, sizeof u) : 0;
		size_t len = strlen(h->query);
		if (!n || len + (size_t)n >= sizeof h->query) return;
		memcpy(h->query + len, u, (size_t)n);
		h->query[len + (size_t)n] = 0;
		h->sel = 0;
		h->scroll = 0;
		home_refilter(sh);
		break;
	}
	}
	panel_damage(p);
}

static void home_dismissed(struct panel *p)
{
	struct shell *sh = p->data;
	if (H(sh)->open) home_close(sh);
}

static const struct panel_ops home_ops = {
	.draw = home_draw, .motion = home_motion, .enter = home_motion, .leave = home_leave, .button = home_button,
	.axis = home_axis, .key = home_key, .dismissed = home_dismissed,
};

/* ---- opening and closing ----------------------------------------------------------------------------------------------------- */

void home_init(struct shell *sh)
{
	struct home *h = H(sh);
	h->hover_btn = h->down_btn = h->down_row = -1;
	h->p = panel_new(sh, VOIDIX_SHELL_LAYER_MENU, &home_ops, sh);
	home_refilter(sh);
	place(sh);
}

void home_open(struct shell *sh)
{
	struct home *h = H(sh);
	if (h->open) return;
	shell_close_menus(sh, h->p);
	h->open = 1;
	h->query[0] = 0;
	h->sel = 0;
	h->scroll = 0;
	h->hover_btn = h->down_btn = h->down_row = -1;
	data_load_apps(sh);                              /* new app files show up without a restart */
	home_refilter(sh);
	place(sh);
	panel_show(h->p, VOIDIX_PANEL_EFFECT_RISE);
	panel_grab(h->p);
	panel_damage(sh->bar.mid);                       /* the home button is lit */
}

void home_close(struct shell *sh)
{
	struct home *h = H(sh);
	if (!h->open) return;
	h->open = 0;
	if (sh->ctx.open && sh->ctx.return_to_home) ctx_close(sh);
	panel_ungrab(h->p);
	panel_hide(h->p, VOIDIX_PANEL_EFFECT_RISE);
	panel_damage(sh->bar.mid);
}

void home_toggle(struct shell *sh)
{
	if (H(sh)->open) home_close(sh); else home_open(sh);
}

void home_place(struct shell *sh) { if (H(sh)->p) place(sh); }
