/* The pill's window previews (maintainer, 2026-11-24: "hovering over an app in the bar/pill opens a small preview of them to
   choose from just like Windows"; his answers: only for an app with 2 or more windows, each preview with the window's title
   and a ×). After PREVIEW_DELAY ms over such an app, a panel rises above it with one card per window: the title, a × that
   closes that window, and the window's live picture, which the compositor draws into the card (voidix-shell-v1
   show_window: the shell never sees the pixels). Clicking a card brings that window up. The panel goes PREVIEW_GRACE ms
   after the pointer has left both the app's button and the panel, at once when the app's button is pressed or a menu
   opens. See shell.h. */
#include "shell.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

#define PREVIEW_DELAY 400
#define PREVIEW_GRACE 300
#define CARD_W 232            /* largest card; narrower when many windows would not fit on the screen */
#define PAD 8
#define TITLE_H 32
#define THUMB_H 124
#define CLOSE 22
#define PANEL_H (PAD + TITLE_H + THUMB_H + 10 + PAD)

#define PV(sh) (&(sh)->preview)

static int card_w(struct shell *sh)
{
	int n = PV(sh)->n, w = CARD_W;
	if (n > 0 && n * (w + PAD) + PAD > sh->W - 16) w = (sh->W - 16 - PAD) / n - PAD;
	return w < 80 ? 80 : w;
}

/* The card under x, y (logical, in the panel), and whether that is its ×; -1 for none. */
static int card_hit(struct shell *sh, int x, int y, int *on_close)
{
	int cw = card_w(sh);
	*on_close = 0;
	if (y < PAD || y >= PANEL_H - PAD || x < PAD) return -1;
	int i = (x - PAD) / (cw + PAD), cx = PAD + i * (cw + PAD);
	if (i >= PV(sh)->n || x >= cx + cw) return -1;
	int bx = cx + cw - 6 - CLOSE, by = PAD + (TITLE_H - CLOSE) / 2;
	*on_close = x >= bx && x < bx + CLOSE && y >= by && y < by + CLOSE;
	return i;
}

static void pv_draw(struct panel *p, struct vk_canvas *c)
{
	struct shell *sh = p->data;
	struct preview *v = PV(sh);
	int sc = sh->scale, cw = card_w(sh);
	vk_rrect_border(c, 0, 0, (float)(p->w * sc), (float)(p->h * sc), (float)(14 * sc), (float)sc, C_CARD, C_EDGE);
	for (int i = 0; i < v->n; i++) {
		struct win *w = window_find(sh, v->ids[i]);
		int x = PAD + i * (cw + PAD);
		if (i == v->hover) vk_rrect(c, (float)(x * sc), (float)(PAD * sc), (float)(cw * sc), (float)((PANEL_H - 2 * PAD) * sc), (float)(10 * sc), v->down == i ? C_PRESSED : C_ACTIVE);
		draw_text(sh, c, VK_REGULAR, 12, (float)(x + 10), (float)PAD, (float)TITLE_H, w && w->title[0] ? w->title : "Window", C_TEXT, (float)(cw - 20 - CLOSE - 6));
		int bx = x + cw - 6 - CLOSE, by = PAD + (TITLE_H - CLOSE) / 2;
		if (i == v->hover && v->hover_close) vk_rrect(c, (float)(bx * sc), (float)(by * sc), (float)(CLOSE * sc), (float)(CLOSE * sc), (float)(6 * sc), VK_RGB(LOOK_DANGER));
		vk_icon(c, VK_ICON_CLOSE, (bx + 3) * sc, (by + 3) * sc, (CLOSE - 6) * sc, C_TEXT);
		/* behind the live picture (seen when the app has not drawn yet): a dark box and the app's icon */
		int tx = x + 10, ty = PAD + TITLE_H, tw = cw - 20;
		vk_rrect(c, (float)(tx * sc), (float)(ty * sc), (float)(tw * sc), (float)(THUMB_H * sc), (float)(6 * sc), VK_RGB(LOOK_FIELD));
		if (w) draw_app_icon(sh, c, app_by_id(sh, w->app_id), w->app_id, (tx + tw / 2 - 16) * sc, (ty + THUMB_H / 2 - 16) * sc, 32 * sc);
	}
}

static void pv_motion(struct panel *p, int x, int y)
{
	struct shell *sh = p->data;
	struct preview *v = PV(sh);
	int cl, h = card_hit(sh, x, y, &cl);
	v->close_at = 0;                                     /* over the panel: it stays */
	if (h != v->hover || cl != v->hover_close) { v->hover = h; v->hover_close = cl; panel_damage(p); }
}

static void pv_leave(struct panel *p)
{
	struct shell *sh = p->data;
	struct preview *v = PV(sh);
	v->hover = v->down = -1;
	v->hover_close = 0;
	panel_damage(p);
	if (v->open) v->close_at = now_ms() + PREVIEW_GRACE;
}

static void pv_button(struct panel *p, int x, int y, unsigned button, int down)
{
	struct shell *sh = p->data;
	struct preview *v = PV(sh);
	if (button != BTN_LEFT) return;
	int cl, h = card_hit(sh, x, y, &cl);
	if (down) { v->down = h; panel_damage(p); return; }
	int was = v->down;
	v->down = -1;
	panel_damage(p);
	if (h < 0 || h != was) return;
	uint32_t id = v->ids[h];
	if (cl) voidix_shell_close_window(sh->vs, id);      /* the window goes; window_closed then takes its card away */
	else { preview_close(sh); voidix_shell_activate_window(sh->vs, id); }
}

static const struct panel_ops pv_ops = { .draw = pv_draw, .enter = pv_motion, .motion = pv_motion, .leave = pv_leave, .button = pv_button };

/* The windows of the app, oldest first; 0 if fewer than 2 (then there is no preview). */
static int collect(struct shell *sh, const char *app_id, uint32_t *ids)
{
	int n = 0;
	for (int i = 0; i < sh->nwins && n < PREVIEW_MAX; i++)
		if (sh->wins[i].used && !strcmp(sh->wins[i].app_id, app_id)) ids[n++] = sh->wins[i].id;
	for (int i = 1; i < n; i++)                          /* window ids only grow: oldest first */
		for (int k = i; k > 0 && ids[k] < ids[k - 1]; k--) { uint32_t t = ids[k]; ids[k] = ids[k - 1]; ids[k - 1] = t; }
	return n >= 2 ? n : 0;
}

/* Size, place and fill the panel for the windows in v->ids, above the app's button. */
static void place(struct shell *sh)
{
	struct preview *v = PV(sh);
	int cw = card_w(sh), w = PAD + v->n * (cw + PAD);
	int ix, iy, iw, ih;
	if (v->item < 0 || v->item >= sh->bar.nitems) return;
	bar_item_rect(sh, v->item, &ix, &iy, &iw, &ih);
	int x = ix + iw / 2 - w / 2, y = sh->bar.mid->y - 10 - PANEL_H;
	if (x > sh->W - 8 - w) x = sh->W - 8 - w;
	if (x < 8) x = 8;
	panel_resize(v->p, w, PANEL_H);
	panel_move(v->p, x, y, v->p->shown);
	voidix_panel_clear_windows(v->p->vp);
	for (int i = 0; i < v->n; i++)
		voidix_panel_show_window(v->p->vp, (uint32_t)i, v->ids[i], PAD + i * (cw + PAD) + 10, PAD + TITLE_H, cw - 20, THUMB_H);
	panel_damage(v->p);
}

static void open_for(struct shell *sh, int item)
{
	struct preview *v = PV(sh);
	if (item < 0 || item >= sh->bar.nitems || sh->bar.items[item].kind != ITEM_APP) return;
	uint32_t ids[PREVIEW_MAX];
	int n = collect(sh, sh->bar.items[item].app_id, ids);
	if (!n) return;
	if (!v->p && !(v->p = panel_new(sh, VOIDIX_SHELL_LAYER_MENU, &pv_ops, sh))) return;
	if (voidix_panel_get_version(v->p->vp) < 2) return;  /* an older compositor: no live pictures */
	v->item = item;
	snprintf(v->app_id, sizeof v->app_id, "%s", sh->bar.items[item].app_id);
	memcpy(v->ids, ids, sizeof ids[0] * (size_t)n);
	v->n = n;
	v->hover = v->down = -1;
	v->hover_close = 0;
	place(sh);
	if (!v->p->shown) panel_show(v->p, VOIDIX_PANEL_EFFECT_RISE);
	v->open = 1;
	v->open_at = v->close_at = 0;
}

void preview_close(struct shell *sh)
{
	struct preview *v = PV(sh);
	v->open_at = v->close_at = 0;
	if (!v->open) return;
	v->open = 0;
	v->n = 0;
	if (v->p) {
		voidix_panel_clear_windows(v->p->vp);
		panel_hide(v->p, VOIDIX_PANEL_EFFECT_RISE);
	}
}

/* The pointer is over the pill's item `item` (-1: over none, or it left the pill). */
void preview_hover(struct shell *sh, int item)
{
	struct preview *v = PV(sh);
	uint32_t ids[PREVIEW_MAX];
	int ok = item >= 0 && item < sh->bar.nitems && sh->bar.items[item].kind == ITEM_APP && collect(sh, sh->bar.items[item].app_id, ids);
	if (!ok) {
		v->open_at = 0;
		if (v->open && !(v->p && v->p->ptr_in) && !v->close_at) v->close_at = now_ms() + PREVIEW_GRACE;
		return;
	}
	if (v->open) {
		v->close_at = 0;
		if (strcmp(v->app_id, sh->bar.items[item].app_id)) open_for(sh, item);   /* moved to another app: switch at once */
		return;
	}
	if (!v->open_at || v->item != item) { v->item = item; v->open_at = now_ms() + PREVIEW_DELAY; }
}

/* The windows changed: the open preview follows (a window closed with its × goes; fewer than 2 left: it closes). */
void preview_windows_changed(struct shell *sh)
{
	struct preview *v = PV(sh);
	if (!v->open) return;
	int item = -1;
	for (int i = 0; i < sh->bar.nitems; i++)
		if (sh->bar.items[i].kind == ITEM_APP && !strcmp(sh->bar.items[i].app_id, v->app_id)) item = i;
	uint32_t ids[PREVIEW_MAX];
	int n = item >= 0 ? collect(sh, v->app_id, ids) : 0;
	if (!n) { preview_close(sh); return; }
	v->item = item;
	if (n == v->n && !memcmp(ids, v->ids, sizeof ids[0] * (size_t)n)) { panel_damage(v->p); return; }   /* only a title changed */
	memcpy(v->ids, ids, sizeof ids[0] * (size_t)n);
	v->n = n;
	v->hover = v->down = -1;
	place(sh);
}

long long preview_next_deadline(struct shell *sh)
{
	struct preview *v = PV(sh);
	long long d = 1LL << 60;
	if (v->open_at && v->open_at < d) d = v->open_at;
	if (v->close_at && v->close_at < d) d = v->close_at;
	return d;
}

void preview_tick(struct shell *sh, long long now)
{
	struct preview *v = PV(sh);
	if (v->open_at && now >= v->open_at) {
		v->open_at = 0;
		if (sh->bar.mid_hover == v->item && !sh->fullscreen && !sh->home.open && !sh->quick.open && !sh->ctx.open) open_for(sh, v->item);
	}
	if (v->close_at && now >= v->close_at) {
		v->close_at = 0;
		if (!(v->p && v->p->ptr_in) && sh->bar.mid_hover != v->item) preview_close(sh);
	}
}
