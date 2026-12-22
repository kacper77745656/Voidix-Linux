/* vui: see vui.h. */
#define _GNU_SOURCE
#include "vui.h"
#include "look.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
uint32_t vui_theme[13] = {
	VK_RGB(LOOK_BG), VK_RGB(LOOK_PANEL), LOOK_DIVIDER, LOOK_HAIRLINE,
	VK_RGB(LOOK_SELECTED), VK_RGB(LOOK_ACCENT_DEFAULT), VK_RGB(LOOK_LIGHT), VK_RGB(LOOK_TEXT),
	VK_RGB(LOOK_MUTED), VK_RGB(LOOK_DISABLED), VK_RGB(LOOK_TILE), VK_RGB(LOOK_FIELD), VK_RGB(LOOK_ERROR),
};

void vui_init(struct vui *ui, struct vwin *w)
{
	struct vui_hit *hits = ui->hits;                    /* (ui starts zeroed, as a static; tables of an earlier vui_init are kept) */
	struct vui_key *keys = ui->keys;
	int hits_cap = ui->hits_cap, keys_cap = ui->keys_cap;
	memset(ui, 0, sizeof *ui);
	ui->hits = hits; ui->hits_cap = hits_cap;
	ui->keys = keys; ui->keys_cap = keys_cap;
	ui->win = w;
	ui->font = w->font;
	ui->s = w->scale;
	ui->mx = ui->my = -1;
	ui->focus = -1;
	ui->active = -1;
	ui->hover_id = -1;
}

/* ---- input ------------------------------------------------------------------------------------------------------------- */

static int hit_at(struct vui *ui, int x, int y)
{
	for (int i = ui->nhits - 1; i >= 0; i--) {
		struct vui_rect r = ui->hits[i].r;
		if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return ui->hits[i].id;
	}
	return -1;
}

/* The rows of the widget `id` in the last picture, for a picture of only those rows (a hover; with some room for what a
   widget draws around itself, such as a slider's knob). */
static void redraw_hit(struct vui *ui, int id)
{
	if (id < 0) return;
	for (int i = 0; i < ui->nhits; i++)
		if (ui->hits[i].id == id) {
			int pad = S(ui, 10);
			vwin_redraw_rows(ui->win, ui->hits[i].r.y - pad, ui->hits[i].r.y + ui->hits[i].r.h + pad);
			return;
		}
}

static const struct vui_hit *hit_of(struct vui *ui, int id)
{
	for (int i = 0; i < ui->nhits; i++) if (ui->hits[i].id == id) return &ui->hits[i];
	return NULL;
}

/* A press on a widget in the top row (vui_top_row) dragged more than 6 px: the window moves (not in a text field). */
static int top_drag(struct vui *ui, int x, int y)
{
	if (!ui->down || ui->active < 0 || ui->top_id < 0 || ui->active == ui->top_id) return 0;
	int dx = x - ui->click_x, dy = y - ui->click_y, far = S(ui, 6);
	if (dx * dx + dy * dy <= far * far) return 0;
	const struct vui_hit *t = hit_of(ui, ui->top_id), *a = hit_of(ui, ui->active);
	if (!t || !a || a->nodrag) return 0;
	struct vui_rect r = t->r;
	if (ui->click_x < r.x || ui->click_x >= r.x + r.w || ui->click_y < r.y || ui->click_y >= r.y + r.h) return 0;
	ui->active = -1;
	ui->down = 0;
	vwin_move(ui->win);
	vwin_redraw(ui->win);
	return 1;
}

void vui_pointer(struct vui *ui, int what, int x, int y, int button)
{
	switch (what) {
	case VW_PTR_LEAVE:
		if (ui->rows_ok && !ui->down && ui->active < 0) redraw_hit(ui, ui->hover_id);
		else vwin_redraw(ui->win);
		ui->mx = ui->my = -1;
		ui->down = 0;
		ui->active = -1;
		return;
	case VW_PTR_MOVE: {
		ui->mx = x; ui->my = y;
		if (top_drag(ui, x, y)) return;
		int id = hit_at(ui, x, y);
		if (ui->down || (id != ui->hover_id && !ui->rows_ok)) vwin_redraw(ui->win);
		else if (id != ui->hover_id) { redraw_hit(ui, ui->hover_id); redraw_hit(ui, id); }   /* (review 2026-12-06) */
		return;
	}
	case VW_PTR_DOWN:
		ui->mx = x; ui->my = y;
		if (button == BTN_LEFT) { ui->down = 1; ui->press = 1; ui->click_x = x; ui->click_y = y; }
		vwin_redraw(ui->win);
		return;
	case VW_PTR_UP:
		ui->mx = x; ui->my = y;
		if (button == BTN_LEFT) { ui->down = 0; ui->click = 1; }
		else if (button == BTN_RIGHT) ui->rclick = 1;
		vwin_redraw(ui->win);
		return;
	}
}

void vui_scroll(struct vui *ui, int dy)
{
	/* At the end of a list, or over one that fits, the picture would be the same: until 2026-12-22 each step of the wheel
	   drew the whole window there. (Past the end a touchpad stretches the list, see recoil.) */
	int over = 0, moves = 0;
	for (int i = 0; i < ui->nslides && i < 6; i++) {
		const struct vui_slide *a = &ui->slides[i];
		if (ui->mx < a->r.x || ui->my < a->r.y || ui->mx >= a->r.x + a->r.w || ui->my >= a->r.y + a->r.h) continue;
		over = 1;
		if (a->max && (!ui->win->scroll_wheel || (dy < 0 ? a->off > 0 : a->off < a->max))) moves = 1;
	}
	if (over && !moves && !ui->scroll && ui->nslides <= 6) return;
	ui->scroll += dy;
	vwin_redraw(ui->win);
}

void vui_slide(struct vui *ui, struct vui_rect r, int off, int max)
{
	r.x += ui->shx; r.y += ui->shy;
	if (ui->nslides < 6) ui->slides[ui->nslides] = (struct vui_slide){ r, off, max > 0 ? max : 0 };
	ui->nslides++;
}

void vui_key(struct vui *ui, unsigned code, uint32_t ch, int mods)
{
	struct vui_key *k = ui->nkeys < 4096 ? vk_grow(ui->keys, &ui->keys_cap, ui->nkeys + 1, sizeof *ui->keys) : NULL;
	if (k) {                                                /* (4096: a picture that never comes cannot make it grow for ever) */
		ui->keys = k;
		k[ui->nkeys++] = (struct vui_key){ code, ch, mods, ui->press };   /* after_press: typed after a click this frame has still to handle */
	}
	ui->blink0 = vwin_now_ms();
	vwin_redraw(ui->win);
}

/* The accent of Settings > Personalisation: the accent blue, its hover and pressed
   tones and the selection fill follow it; the default keeps the old fixed values. */
static uint32_t accent_seen = LOOK_ACCENT_DEFAULT, accent_hover = VK_RGB(0x43658b), accent_dim = VK_RGB(0x293f59);

static uint32_t mixc(uint32_t a, uint32_t b, float t)
{
	uint32_t o = 0;
	for (int sh = 0; sh <= 16; sh += 8) {
		float x = (float)(a >> sh & 255) + ((float)(b >> sh & 255) - (float)(a >> sh & 255)) * t;
		o |= (uint32_t)(x + 0.5f) << sh;
	}
	return VK_RGB(o);
}

static void follow_accent(struct vwin *w)
{
	const struct look *l = vwin_look(w);
	if (!l || l->accent == accent_seen) return;
	accent_seen = l->accent;
	int def = l->accent == LOOK_ACCENT_DEFAULT;
	C_ACCENT = VK_RGB(l->accent);
	C_HOVER = def ? VK_RGB(LOOK_SELECTED) : mixc(C_BG, l->accent, 0.38f);
	C_LIGHT = def ? VK_RGB(LOOK_LIGHT) : mixc(l->accent, 0xffffff, 0.45f);
	accent_hover = def ? VK_RGB(0x43658b) : mixc(l->accent, 0xffffff, 0.12f);
	accent_dim = def ? VK_RGB(0x293f59) : mixc(C_BG, l->accent, 0.45f);
}

void vui_begin(struct vui *ui, struct vk_canvas *c)
{
	follow_accent(ui->win);
	ui->s = ui->win->scale;
	ui->cv = c;
	ui->ox = ui->oy = 0;
	ui->shx = ui->shy = 0;
	ui->nid = 0;
	ui->nhits = 0;
	ui->nslides = 0;
	ui->top_id = -1;
	ui->clip_on = 0;
	ui->caret_y0 = ui->caret_y1 = 0;
	ui->had_input = ui->click || ui->rclick || ui->press || ui->nkeys;
}

void vui_end(struct vui *ui)
{
	ui->hover_id = hit_at(ui, ui->mx, ui->my);
	/* A press on the top row's free part (vui_top_row): no widget drawn after it was there. The second within 400 ms
	   maximises (a quick click may be let go before this picture: still counted); a held one moves the window. */
	if (ui->press && ui->top_id >= 0 && hit_at(ui, ui->click_x, ui->click_y) == ui->top_id) {
		long long now = vwin_now_ms();
		if (now - ui->top_click < 400) { ui->top_click = 0; vwin_toggle_maximize(ui->win); }
		else { ui->top_click = now; if (ui->down) vwin_move(ui->win); }
	}
	/* A click or key may have changed what the app shows (a page, a switch): one more picture shows the new state. */
	if (ui->had_input) vwin_redraw(ui->win);
	ui->click = ui->rclick = ui->press = 0;
	ui->scroll = 0;
	ui->nkeys = 0;
	if (!ui->down) ui->active = -1;
	/* A text field with the focus blinks its caret: ask for a picture at the next change (if the app has not asked for an
	   earlier time already); with rows_ok a picture of only the field's rows, made by vwin without the app's timer. */
	long long due = vui_caret_due(ui);
	if (!ui->rows_ok) vwin_wake_sooner(ui->win, due);
	else if (due && ui->caret_y1 > ui->caret_y0) vwin_redraw_rows_at(ui->win, due, ui->caret_y0, ui->caret_y1);
}

#define BLINK_MS 500
#define BLINK_FOR_MS 10000

int vui_caret_on(long long since)
{
	long long e = vwin_now_ms() - since;
	return e < 0 || e >= BLINK_FOR_MS || (e / BLINK_MS) % 2 == 0;
}

long long vui_caret_next(long long since)
{
	long long e = vwin_now_ms() - since;
	if (e < 0 || e >= BLINK_FOR_MS) return 0;
	return since + (e / BLINK_MS + 1) * BLINK_MS;
}

long long vui_caret_due(struct vui *ui)
{
	return ui->focus >= 0 && ui->win->kbd && !ui->caret_still ? vui_caret_next(ui->blink0) : 0;
}

/* The widget's place in the window, shifted for a scrolled area. */
static struct vui_rect screen_rect(struct vui *ui, struct vui_rect r)
{
	r.x += ui->shx; r.y += ui->shy;
	return r;
}

static int inside(struct vui_rect r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

int vui_over(struct vui *ui, struct vui_rect r)
{
	struct vui_rect sr = screen_rect(ui, r);
	if (!inside(sr, ui->mx, ui->my)) return 0;
	if (ui->clip_on && !inside(ui->clip, ui->mx, ui->my)) return 0;
	return 1;
}

/* Register the widget (for hover redraws) and give it a number. Returns the number. */
static int reg(struct vui *ui, struct vui_rect r)
{
	int id = ui->nid++;
	struct vui_rect sr = screen_rect(ui, r);
	if (ui->clip_on) {
		int x0 = sr.x > ui->clip.x ? sr.x : ui->clip.x, y0 = sr.y > ui->clip.y ? sr.y : ui->clip.y;
		int x1 = sr.x + sr.w < ui->clip.x + ui->clip.w ? sr.x + sr.w : ui->clip.x + ui->clip.w;
		int y1 = sr.y + sr.h < ui->clip.y + ui->clip.h ? sr.y + sr.h : ui->clip.y + ui->clip.h;
		if (x1 <= x0 || y1 <= y0) return id;
		sr = (struct vui_rect){ x0, y0, x1 - x0, y1 - y0 };
	}
	struct vui_hit *h = vk_grow(ui->hits, &ui->hits_cap, ui->nhits + 1, sizeof *ui->hits);
	if (h) { ui->hits = h; h[ui->nhits++] = (struct vui_hit){ sr, id, 0 }; }
	return id;
}

/* Hover, held and clicked for a widget that was registered. */
static void state(struct vui *ui, int id, struct vui_rect r, int *hover, int *held, int *clicked)
{
	int over = vui_over(ui, r);
	*hover = over && (ui->active < 0 || ui->active == id);
	if (ui->press && over) ui->active = id;
	*held = ui->active == id && ui->down;
	*clicked = 0;
	if (ui->click && ui->active == id) {
		*clicked = over;
		ui->active = -1;
	}
}

/* ---- drawing ----------------------------------------------------------------------------------------------------------- */

int vui_text(struct vui *ui, int x, int y, int h, const char *text, int px, uint32_t col, int weight, int maxw)
{
	/* Wholly above or below the picture being drawn (a long scrolled list): nothing would land, so the text is not even
	   shaped (2026-11-22: Activity shaped every row of its list for every picture). A letter stays within its size of its box. */
	int top = VY(ui, y);
	if (top + h + px <= vk_top(ui->cv) || top - px >= vk_bottom(ui->cv)) return 0;
	return vk_text(ui->cv, ui->font, weight, px, VX(ui, x), top, h, text, col, maxw);
}

void vui_divider(struct vui *ui, int x, int y, int w)
{
	vk_rrect(ui->cv, (float)VX(ui, x), (float)VY(ui, y), (float)w, 1, 0, C_LINE);
}

int vui_button(struct vui *ui, struct vui_rect r, const char *text, int kind, int enabled)
{
	int id = reg(ui, r), hover, held, clicked;
	state(ui, id, r, &hover, &held, &clicked);
	if (!enabled) hover = held = clicked = 0;
	uint32_t fill = kind == 1 ? (held ? accent_dim : hover ? accent_hover : C_ACCENT)
	              : kind == 2 ? (held ? VK_RGB(0x91343b) : hover ? VK_RGB(0xb94a50) : VK_RGB(LOOK_DANGER))
	              : (held ? C_HOVER : hover ? VK_RGB(LOOK_BORDER) : C_TILE);
	if (!enabled) fill = C_PANEL;
	vk_soft_border(ui->cv, VX(ui, r.x), VY(ui, r.y), r.w, r.h, S(ui, 11), 1, fill, C_BORDER);
	/* Icon buttons supply their own content. */
	if (!text[0]) return clicked;
	int px = S(ui, 14);
	int tw = vk_text_width(ui->font, VK_SEMIBOLD, px, text);
	if (tw > r.w - S(ui, 12)) tw = r.w - S(ui, 12);
	vui_text(ui, r.x + (r.w - tw) / 2, r.y, r.h, text, px, enabled ? C_TEXT : C_OFF, VK_SEMIBOLD, r.w - S(ui, 12));
	return clicked;
}

int vui_tile(struct vui *ui, struct vui_rect r, int radius)
{
	int id = reg(ui, r), hover, held, clicked;
	state(ui, id, r, &hover, &held, &clicked);
	int x = VX(ui, r.x), y = VY(ui, r.y), inset = S(ui, 1);
	vk_soft_rect(ui->cv, x, y, r.w, r.h, radius, VK_RGB(0x343539));
	vk_soft_rect(ui->cv, x + inset, y + inset, r.w - 2*inset, r.h - 2*inset, radius - inset,
	             held ? accent_dim : hover ? C_TILE : C_PANEL);
	return clicked;
}

int vui_choice(struct vui *ui, struct vui_rect r, const char *const *labels, int n, int sel, int enabled, uint32_t track)
{
	int picked = -1;
	int radius = r.h * 5 / 12;
	vk_soft_rect(ui->cv, VX(ui, r.x), VY(ui, r.y), r.w, r.h, radius, enabled ? track : C_PANEL);
	for (int i = 0; i < n; i++) {
		struct vui_rect p = { r.x + r.w * i / n, r.y, r.w * (i + 1) / n - r.w * i / n, r.h };
		int id = reg(ui, p), hover, held, clicked;
		state(ui, id, p, &hover, &held, &clicked);
		if (!enabled) hover = held = clicked = 0;
		if (i == sel || hover) {
			uint32_t fill = i == sel ? (enabled ? (hover ? accent_hover : C_ACCENT) : accent_dim) : VK_RGB(LOOK_BORDER);
			int in = S(ui, 3);
			vk_soft_rect(ui->cv, VX(ui, p.x + in), VY(ui, p.y + in), p.w - 2 * in, p.h - 2 * in, radius - in, fill);
		}
		int px = S(ui, r.h >= S(ui, 36) ? 13 : 12);
		int tw = vk_text_width(ui->font, VK_SEMIBOLD, px, labels[i]);
		if (tw > p.w - S(ui, 6)) tw = p.w - S(ui, 6);
		vui_text(ui, p.x + (p.w - tw) / 2, p.y, p.h, labels[i], px, !enabled ? C_OFF : i == sel ? C_TEXT : C_TEXT2, VK_SEMIBOLD, p.w - S(ui, 6));
		if (clicked) picked = i;
	}
	return picked;
}

int vui_toggle(struct vui *ui, int x, int y, int on, int enabled)
{
	struct vui_rect r = { x, y, S(ui, 44), S(ui, 24) };
	int id = reg(ui, r), hover, held, clicked;
	state(ui, id, r, &hover, &held, &clicked);
	if (!enabled) hover = held = clicked = 0;
	uint32_t track = !enabled ? (on ? accent_dim : C_PANEL) : on ? (hover ? accent_hover : C_ACCENT) : (hover ? VK_RGB(LOOK_BORDER) : C_TILE);
	vk_rrect_border(ui->cv, VX(ui, x), VY(ui, y), r.w, r.h, r.h / 2, 1, track, C_BORDER);
	int kx = on ? x + r.w - r.h + S(ui, 3) : x + S(ui, 3);
	vk_circle(ui->cv, (float)VX(ui, kx) + (float)(r.h - S(ui, 6)) / 2, (float)VY(ui, y) + (float)r.h / 2, (float)(r.h - S(ui, held ? 4 : 6)) / 2,
	          enabled ? C_TEXT : C_OFF);
	return clicked;
}

int vui_row(struct vui *ui, struct vui_rect r, int selected, float radius)
{
	int id = reg(ui, r), hover, held, clicked;
	state(ui, id, r, &hover, &held, &clicked);
	if (selected || hover || held)
		vk_soft_rect(ui->cv, VX(ui, r.x), VY(ui, r.y), r.w, r.h, radius, held ? C_ACCENT : selected ? C_HOVER : C_TILE);
	return clicked;
}

int vui_icon(struct vui *ui, struct vui_rect r, int icon, int enabled)
{
	int id = reg(ui, r), hover, held, clicked, size = S(ui, 20);
	state(ui, id, r, &hover, &held, &clicked);
	if (!enabled) hover = held = clicked = 0;
	if (hover || held) vk_soft_rect(ui->cv, VX(ui, r.x), VY(ui, r.y), r.w, r.h, S(ui, 8), held ? C_ACCENT : C_TILE);
	vk_icon(ui->cv, icon, VX(ui, r.x) + (r.w - size) / 2, VY(ui, r.y) + (r.h - size) / 2, size, enabled ? C_TEXT : C_OFF);
	return clicked;
}

int vui_kebab(struct vui *ui, struct vui_rect r, int open)
{
	int clicked = vui_row(ui, r, open, (float)S(ui, 8));
	float cx = (float)VX(ui, r.x + r.w / 2), cy = (float)VY(ui, r.y + r.h / 2), d = (float)S(ui, 6);
	for (int i = -1; i <= 1; i++) vk_circle(ui->cv, cx, cy + (float)i * d, (float)S(ui, 2), C_TEXT);
	return clicked;
}

int vui_slider(struct vui *ui, struct vui_rect r, int *value, int max)
{
	int id = reg(ui, r), hover, held, clicked;
	state(ui, id, r, &hover, &held, &clicked);
	int changed = 0, pad = S(ui, 8), track = r.w - 2 * pad;
	if ((held || clicked) && track > 0) {           /* (clicked: a tap is over before a picture sees it held) */
		struct vui_rect sr = screen_rect(ui, r);
		int v = (int)(((long long)(ui->mx - sr.x - pad) * max + track / 2) / track);
		v = v < 0 ? 0 : v > max ? max : v;
		if (v != *value) { *value = v; changed = 1; }
	}
	vui_track(ui, r.x + pad, r.y + r.h / 2, track, max ? (int)((long long)track * *value / max) : 0, held || hover);
	return changed;
}

void vui_track(struct vui *ui, int x, int cy, int w, int at, int held)
{
	int th = S(ui, 4);
	vk_rrect(ui->cv, (float)VX(ui, x), (float)VY(ui, cy - th / 2), (float)w, (float)th, (float)th / 2, C_BORDER);
	if (at > 0) vk_rrect(ui->cv, (float)VX(ui, x), (float)VY(ui, cy - th / 2), (float)at, (float)th, (float)th / 2, C_ACCENT);
	vk_circle(ui->cv, (float)VX(ui, x + at), (float)VY(ui, cy), (float)S(ui, held ? 8 : 7), C_TEXT);
}

/* ---- text field -------------------------------------------------------------------------------------------------------- */

static size_t prev_char(const char *b, size_t i) { if (i) i--; while (i && ((unsigned char)b[i] & 0xc0) == 0x80) i--; return i; }
static size_t next_char(const char *b, size_t i, size_t n) { if (i < n) i++; while (i < n && ((unsigned char)b[i] & 0xc0) == 0x80) i++; return i; }

/* Width in pixels of the text before byte index upto (a password shows one dot per character). */
static int width_upto(struct vui *ui, const char *buf, size_t n, int password, int px, size_t upto)
{
	if (password) {
		size_t cc = 0;
		for (size_t i = 0; i < n && i < upto; i = next_char(buf, i, n)) cc++;
		return (int)cc * vk_text_width(ui->font, VK_REGULAR, px, "\xe2\x80\xa2");
	}
	char tmp[2048];
	size_t cl = upto < sizeof tmp - 1 ? upto : sizeof tmp - 1;
	memcpy(tmp, buf, cl);
	tmp[cl] = 0;
	return vk_text_width(ui->font, VK_REGULAR, px, tmp);
}

void vui_focus_next(struct vui *ui) { ui->focus = -2; ui->blink0 = vwin_now_ms(); vwin_redraw(ui->win); }

void vui_focus(struct vui *ui, int id)
{
	ui->focus = id;
	ui->cursor = ui->anchor = 0;
	ui->blink0 = vwin_now_ms();
	vwin_redraw(ui->win);
}

static void delete_sel(struct vui *ui, char *buf, size_t *n)
{
	size_t a = (size_t)ui->cursor < (size_t)ui->anchor ? (size_t)ui->cursor : (size_t)ui->anchor;
	size_t b = (size_t)ui->cursor < (size_t)ui->anchor ? (size_t)ui->anchor : (size_t)ui->cursor;
	if (a == b) return;
	memmove(buf + a, buf + b, *n - b + 1);
	*n -= b - a;
	ui->cursor = ui->anchor = (int)a;
}

/* A field's text: *s with room for *cap bytes. max 0: that is all (a fixed buffer); otherwise *s is malloc'd (or vk_nothing
   with *cap 0) and grows as it is typed into, up to max bytes with its 0 (vui_field_grow, 2026-12-06). */
struct fbuf { char **s; size_t *cap; size_t max; };

static int fbuf_room(struct fbuf *f, size_t need)
{
	if (need <= *f->cap) return 1;
	if (!f->max || need > f->max) return 0;
	size_t nc = *f->cap * 2 > need ? *f->cap * 2 : need;
	if (nc < 32) nc = 32;
	if (nc > f->max) nc = f->max;
	char *p = realloc(*f->cap ? *f->s : NULL, nc);
	if (!p) return 0;
	if (!*f->cap) p[0] = 0;
	*f->s = p;
	*f->cap = nc;
	return 1;
}

static void insert_text(struct vui *ui, struct fbuf *f, size_t *n, const char *t, size_t tl)
{
	delete_sel(ui, *f->s, n);
	if (!fbuf_room(f, *n + tl + 1)) return;
	char *buf = *f->s;
	memmove(buf + ui->cursor + tl, buf + ui->cursor, *n - (size_t)ui->cursor + 1);
	memcpy(buf + ui->cursor, t, tl);
	*n += tl;
	ui->cursor += (int)tl;
	ui->anchor = ui->cursor;
}

/* The keys of this frame go into the field that has the focus: `which` -1 all of them, 0 only those that came before this
   frame's press of the mouse button, 1 only those after it (see vui_field). Returns 1 for Enter, -1 for Esc. */
static int field_keys(struct vui *ui, struct fbuf *f, int password, int which)
{
	int result = 0;
	char *buf = *f->s;
	size_t n = strlen(buf);
	if ((size_t)ui->cursor > n) ui->cursor = (int)n;
	if ((size_t)ui->anchor > n) ui->anchor = (int)n;
	for (int k = 0; k < ui->nkeys; k++) {
		if (which >= 0 && ui->keys[k].after_press != which) continue;
		unsigned code = ui->keys[k].code;
		uint32_t ch = ui->keys[k].ch;
		int mods = ui->keys[k].mods, shift = mods & VW_SHIFT, ctrl = mods & VW_CTRL;
		if (ctrl && code == KEY_A) { ui->anchor = 0; ui->cursor = (int)n; }
		else if (ctrl && (code == KEY_C || code == KEY_X) && !password) {
			size_t a = (size_t)ui->cursor < (size_t)ui->anchor ? (size_t)ui->cursor : (size_t)ui->anchor;
			size_t b = (size_t)ui->cursor < (size_t)ui->anchor ? (size_t)ui->anchor : (size_t)ui->cursor;
			if (b > a) {
				char *t = strndup(buf + a, b - a);
				if (t) { vwin_clip_set(ui->win, t); free(t); }
				if (code == KEY_X) { delete_sel(ui, buf, &n); }
			}
		} else if (ctrl && code == KEY_V) {
			char *t = vwin_clip_get(ui->win);
			if (t) {
				char *nl = strpbrk(t, "\r\n");
				if (nl) *nl = 0;
				insert_text(ui, f, &n, t, strlen(t));
				free(t);
			}
		} else if (code == KEY_ENTER || code == KEY_KPENTER) result = 1;
		else if (code == KEY_ESC) result = -1;
		else if (code == KEY_BACKSPACE) {
			if (ui->cursor != ui->anchor) delete_sel(ui, buf, &n);
			else if (ui->cursor > 0) { ui->anchor = (int)prev_char(buf, (size_t)ui->cursor); delete_sel(ui, buf, &n); }
		} else if (code == KEY_DELETE) {
			if (ui->cursor != ui->anchor) delete_sel(ui, buf, &n);
			else if ((size_t)ui->cursor < n) { ui->anchor = (int)next_char(buf, (size_t)ui->cursor, n); delete_sel(ui, buf, &n); }
		} else if (code == KEY_LEFT) {
			ui->cursor = ui->cursor != ui->anchor && !shift ? (ui->cursor < ui->anchor ? ui->cursor : ui->anchor) : (int)prev_char(buf, (size_t)ui->cursor);
			if (!shift) ui->anchor = ui->cursor;
		} else if (code == KEY_RIGHT) {
			ui->cursor = ui->cursor != ui->anchor && !shift ? (ui->cursor > ui->anchor ? ui->cursor : ui->anchor) : (int)next_char(buf, (size_t)ui->cursor, n);
			if (!shift) ui->anchor = ui->cursor;
		} else if (code == KEY_HOME) { ui->cursor = 0; if (!shift) ui->anchor = 0; }
		else if (code == KEY_END) { ui->cursor = (int)n; if (!shift) ui->anchor = (int)n; }
		else if (ch >= 32 && ch != 127) {
			char u[4];
			int ul = vk_utf8(ch, u, sizeof u);
			if (ul > 0) insert_text(ui, f, &n, u, (size_t)ul);
		}
		buf = *f->s;                               /* (insert_text may have moved it) */
		n = strlen(buf);
	}
	return result;
}

/* `left` and `right`: what is kept free beside the text (px). */
static int field(struct vui *ui, struct vui_rect r, struct fbuf *f, int password, const char *hint, int left, int right)
{
	char *buf = *f->s;
	int id = reg(ui, r), hover, held, clicked, result = 0;
	if (ui->nhits && ui->hits[ui->nhits - 1].id == id) ui->hits[ui->nhits - 1].nodrag = 1;   /* (a drag selects text) */
	state(ui, id, r, &hover, &held, &clicked);
	int took = 0;                                  /* got the focus from vui_focus_next in this very call */
	if (ui->focus == -2) { ui->focus = id; took = 1; ui->cursor = ui->anchor = (int)strlen(buf); ui->blink0 = vwin_now_ms(); }
	int gained = 0;                                /* got the focus from a click in this very call */
	if (ui->press && vui_over(ui, r)) {
		if (ui->focus != id) { ui->focus = id; gained = 1; ui->cursor = ui->anchor = (int)strlen(buf); }
		ui->blink0 = vwin_now_ms();
	} else if (ui->press && ui->focus == id && !took) {   /* (the click that opened the form is not a click outside) */
		/* A click somewhere else takes the focus away. What was typed before that click still belongs in here: when the
		   keys and the click come in the same picture (a busy machine, a quick hand) they were thrown away until the
		   review of 2026-11, and the field that the click gave the focus to got the keys typed before it. */
		result = field_keys(ui, f, password, 0);
		buf = *f->s;
		ui->focus = -1;
	}
	int focused = ui->focus == id;
	size_t n = strlen(buf);
	if (focused && (size_t)ui->cursor > n) ui->cursor = ui->anchor = (int)n;   /* only the focused field owns the caret */
	int px = S(ui, 14), tx = r.x + left, maxw = r.w - left - right;
	/* A click puts the caret at the character whose left edge is nearest. This happens before this frame's keys are
	   handled, so keys that arrive together with the click (fast typing) act on the caret in order. */
	if (ui->press && vui_over(ui, r) && n) {
		struct vui_rect sr = screen_rect(ui, r);
		int cw = width_upto(ui, buf, n, password, px, (size_t)ui->cursor);
		int sx0 = cw > maxw - S(ui, 4) ? cw - (maxw - S(ui, 4)) : 0;
		int want = ui->mx - sr.x - left + sx0, best = 0, bestd = 1 << 30;
		for (size_t i = 0;; i = next_char(buf, i, n)) {
			int w = width_upto(ui, buf, n, password, px, i);
			int d = w > want ? w - want : want - w;
			if (d < bestd) { bestd = d; best = (int)i; }
			if (i >= n) break;
		}
		ui->cursor = ui->anchor = best;
	}
	if (focused) {
		int kr = field_keys(ui, f, password, gained ? 1 : -1);
		buf = *f->s;
		if (kr) result = kr;
		n = strlen(buf);
		ui->nkeys = 0;
	}
	/* draw */
	int rad = S(ui, 11);
	vk_soft_border(ui->cv, (float)VX(ui, r.x), (float)VY(ui, r.y), (float)r.w, (float)r.h, (float)rad, focused ? S(ui, 1) : 1,
	                C_FIELD, focused ? C_ACCENT : hover ? C_OFF : C_BORDER);
	char shown[256];
	const char *text = buf;
	if (password) {
		size_t cnt = 0;
		for (size_t i = 0; i < n && cnt < sizeof shown / 3 - 1; i = next_char(buf, i, n)) cnt++;
		shown[0] = 0;
		for (size_t i = 0; i < cnt; i++) strcat(shown, "\xe2\x80\xa2");
		text = shown;
	}
	/* character positions for the caret and the selection (for a password the dots). ui->cursor and ui->anchor belong to the
	   field with the focus: any other shows its text from the start */
	int caret_x = 0, sel_a = 0, sel_b = 0;
	if (focused && password) {
		int dot = vk_text_width(ui->font, VK_REGULAR, px, "\xe2\x80\xa2");
		size_t ci = 0, cc = 0, ac = 0;
		for (size_t i = 0; i < n; i = next_char(buf, i, n)) { if (i < (size_t)ui->cursor) cc++; if (i < (size_t)ui->anchor) ac++; ci++; }
		(void)ci;
		caret_x = (int)cc * dot; sel_a = (int)ac * dot; sel_b = caret_x;
	} else if (focused) {
		char tmp[2048];
		size_t cl = (size_t)ui->cursor < sizeof tmp - 1 ? (size_t)ui->cursor : sizeof tmp - 1;
		memcpy(tmp, buf, cl); tmp[cl] = 0;
		caret_x = vk_text_width(ui->font, VK_REGULAR, px, tmp);
		size_t al = (size_t)ui->anchor < sizeof tmp - 1 ? (size_t)ui->anchor : sizeof tmp - 1;
		memcpy(tmp, buf, al); tmp[al] = 0;
		sel_a = vk_text_width(ui->font, VK_REGULAR, px, tmp); sel_b = caret_x;
	}
	int scroll_x = caret_x > maxw - S(ui, 4) ? caret_x - (maxw - S(ui, 4)) : 0;
	if (!n && !focused && hint) vui_text(ui, tx, r.y, r.h, hint, px, C_OFF, VK_REGULAR, maxw);
	else {
		if (focused && sel_a != sel_b) {
			int a = sel_a < sel_b ? sel_a : sel_b, b = sel_a < sel_b ? sel_b : sel_a;
			if (a < scroll_x) a = scroll_x;                /* (only what the field shows of it) */
			if (b > scroll_x + maxw) b = scroll_x + maxw;
			vk_rrect(ui->cv, (float)VX(ui, tx + a - scroll_x), (float)VY(ui, r.y + S(ui, 6)), (float)(b - a), (float)(r.h - S(ui, 12)), 2, C_HOVER);
		}
		if (!scroll_x) vui_text(ui, tx, r.y, r.h, text, px, C_TEXT, VK_REGULAR, maxw);
		else {                                         /* the end of a long text: cut at the field's left edge */
			int up, down;
			vk_text_metrics(ui->font, VK_REGULAR, px, &up, &down);
			vk_text_at(ui->cv, ui->font, VK_REGULAR, px, VX(ui, tx - scroll_x), VY(ui, r.y) + (r.h + up - down) / 2, text, C_TEXT,
			           VX(ui, tx), VY(ui, r.y), maxw, r.h);
		}
	}
	if (focused) {                                 /* the rows a blink of the caret changes (vui_end) */
		struct vui_rect sr = screen_rect(ui, r);
		int y0 = sr.y, y1 = sr.y + r.h;
		if (ui->clip_on && y0 < ui->clip.y) y0 = ui->clip.y;
		if (ui->clip_on && y1 > ui->clip.y + ui->clip.h) y1 = ui->clip.y + ui->clip.h;
		if (y1 > y0) { ui->caret_y0 = y0; ui->caret_y1 = y1; }
	}
	if (focused && ui->win->kbd && (ui->caret_still || vui_caret_on(ui->blink0)))
		vk_rrect(ui->cv, (float)VX(ui, tx + caret_x - scroll_x), (float)VY(ui, r.y + S(ui, 7)), (float)(S(ui, 1) < 1 ? 1 : S(ui, 1)),
		         (float)(r.h - S(ui, 14)), 0, C_TEXT);
	return result;
}

int vui_field(struct vui *ui, struct vui_rect r, char *buf, size_t cap, int password, const char *hint)
{
	struct fbuf f = { &buf, &cap, 0 };
	return field(ui, r, &f, password, hint, S(ui, 10), S(ui, 10));
}

int vui_field_grow(struct vui *ui, struct vui_rect r, char **buf, size_t *cap, size_t max, int password, const char *hint)
{
	struct fbuf f = { buf, cap, max };
	return field(ui, r, &f, password, hint, S(ui, 10), S(ui, 10));
}

int vui_search(struct vui *ui, struct vui_rect r, char *buf, size_t cap, const char *hint, const char *keys)
{
	int id = ui->nid, px = S(ui, 12), size = S(ui, 18);
	int kw = keys && r.w > S(ui, 170) ? vk_text_width(ui->font, VK_REGULAR, px, keys) + S(ui, 8) : 0;
	struct fbuf f = { &buf, &cap, 0 };
	int result = field(ui, r, &f, 0, hint, S(ui, 34), *buf ? S(ui, 32) : kw + S(ui, 10));
	vk_icon(ui->cv, VK_ICON_SEARCH, VX(ui, r.x + S(ui, 10)), VY(ui, r.y + (r.h - size) / 2), size, C_TEXT2);
	if (*buf) {
		struct vui_rect x = { r.x + r.w - S(ui, 30), r.y + (r.h - S(ui, 24)) / 2, S(ui, 24), S(ui, 24) };
		int xid = reg(ui, x), hover, held, clicked;
		state(ui, xid, x, &hover, &held, &clicked);
		vk_icon(ui->cv, VK_ICON_CLOSE, VX(ui, x.x + S(ui, 4)), VY(ui, x.y + S(ui, 4)), S(ui, 16), hover ? C_TEXT : C_TEXT2);
		if (clicked) { buf[0] = 0; vui_focus(ui, id); }
	} else {
		ui->nid++;                     /* (the cross has its number also when it is not there: the widgets after it keep theirs) */
		if (kw && ui->focus != id) vui_text(ui, r.x + r.w - kw - S(ui, 4), r.y, r.h, keys, px, C_OFF, VK_REGULAR, kw);
	}
	if (result < 0) { buf[0] = 0; vui_focus(ui, -1); }
	return result;
}

void vui_buf_set(char **buf, size_t *cap, size_t max, const char *s)
{
	size_t l = strlen(s);
	if (max && l >= max) {                         /* at most max - 1 bytes, not cutting a character in two */
		l = max - 1;
		while (l > 0 && ((unsigned char)s[l] & 0xc0) == 0x80) l--;
	}
	if (!l) { if (*cap) (*buf)[0] = 0; return; }
	if (l + 1 > *cap || (*cap > 64 && l + 1 < *cap / 4)) {  /* (a much shorter text gives the room back) */
		char *p = malloc(l + 1);
		if (!p) { if (*cap) (*buf)[0] = 0; return; }
		memcpy(p, s, l);                            /* (before the old one goes: s may be part of it) */
		p[l] = 0;
		vui_buf_free(buf, cap);
		*buf = p;
		*cap = l + 1;
		return;
	}
	memmove(*buf, s, l);
	(*buf)[l] = 0;
}

void vui_buf_free(char **buf, size_t *cap)
{
	if (*cap) free(*buf);
	*buf = vk_nothing;
	*cap = 0;
}

/* ---- scroll area ------------------------------------------------------------------------------------------------------- */

/* Only touchpad motion beyond a scrollable list's end stretches the view.
   Hit testing uses shy too. Wheel steps, dragging and animations Off stay exact. */
static int recoil(struct vui *ui, int excess, int moved)
{
	if (!excess && !ui->recoil.peak) return 0;
	int duration = look_anim_ms(vwin_look(ui->win));
	if (!duration || ui->win->scroll_wheel || ui->down || ui->had_input || moved) {
		ui->recoil.peak = 0;
		return 0;
	}
	int shift = look_rebound(&ui->recoil, vwin_now_ms(), duration, excess, S(ui, LOOK_INSET));
	if (shift) vwin_next_frame(ui->win);
	return shift;
}

void vui_scroll_begin(struct vui *ui, struct vui_rect r, int content_h, int *offset)
{
	int max = content_h > r.h ? content_h - r.h : 0;
	int delta = vui_over(ui, r) ? ui->scroll : 0;
	if (delta) ui->scroll = 0;
	int wanted = *offset + delta;
	*offset = wanted < 0 ? 0 : wanted > max ? max : wanted;
	vui_slide(ui, r, *offset, max);
	int shift = recoil(ui, max && delta ? wanted - *offset : 0,
	                   !max || (delta && wanted == *offset) || (*offset > 0 && *offset < max));
	/* The area is drawn straight into the window's picture, through a canvas that is the part of it inside r: what the
	   widgets draw until vui_scroll_end is cut off at the area's edges. (Until the review of 2026-11 every picture got a
	   copy of the area made, drawn into and copied back: 7 MB allocated and copied twice for each picture of a full window.) */
	struct vk_canvas *w = ui->cv;
	int sx = VX(ui, r.x), sy = VY(ui, r.y);
	int x0 = sx < 0 ? 0 : sx > w->w ? w->w : sx, y0 = sy < 0 ? 0 : sy > w->h ? w->h : sy;
	int x1 = sx + r.w < x0 ? x0 : sx + r.w > w->w ? w->w : sx + r.w, y1 = sy + r.h < y0 ? y0 : sy + r.h > w->h ? w->h : sy + r.h;
	ui->saved_ptr = w;
	ui->saved_ox = ui->ox; ui->saved_oy = ui->oy; ui->saved_shy = ui->shy;
	ui->area = (struct vk_canvas){ x1 - x0, y1 - y0, vk_row(w, y0) + x0, w->stride ? w->stride : w->w,
	                               w->clip_on, w->clip_y0 - y0, w->clip_y1 - y0 };
	ui->cv = &ui->area;
	ui->ox += x0;
	ui->oy += y0 - ui->shy;
	ui->shy = shift - *offset;
	ui->clip = r;
	ui->clip_on = 1;
}

void vui_scroll_part(struct vui *ui, struct vui_rect r, int y0, int y1, int offset)
{
	struct vk_canvas *w = ui->cv;
	int sx = VX(ui, r.x), sy = VY(ui, r.y);
	int top = sy > y0 ? sy : y0, bot = sy + r.h < y1 ? sy + r.h : y1;
	int x0 = sx < 0 ? 0 : sx > w->w ? w->w : sx, x1 = sx + r.w < x0 ? x0 : sx + r.w > w->w ? w->w : sx + r.w;
	if (top < 0) top = 0;
	if (bot > w->h) bot = w->h;
	if (bot < top) bot = top;
	ui->saved_ptr = w;
	ui->saved_ox = ui->ox; ui->saved_oy = ui->oy; ui->saved_shy = ui->shy;
	ui->area = (struct vk_canvas){ x1 - x0, bot - top, vk_row(w, top) + x0, w->stride ? w->stride : w->w,
	                               w->clip_on, w->clip_y0 - top, w->clip_y1 - top };
	ui->cv = &ui->area;
	ui->ox += x0;
	ui->oy += top - ui->shy;
	ui->shy = -offset;
	ui->clip = r;
	ui->clip_on = 1;
}

void vui_scroll_end(struct vui *ui)
{
	ui->cv = ui->saved_ptr;
	ui->ox = ui->saved_ox; ui->oy = ui->saved_oy; ui->shy = ui->saved_shy;
	ui->clip_on = 0;
}

void vui_top_row(struct vui *ui, struct vui_rect r) { vui_top_area(ui, r, r.h); }

void vui_top_area(struct vui *ui, struct vui_rect r, int dots_h)
{
	ui->top_id = reg(ui, r);
	int hover = -1, held = -1, half = LOOK_DOT_STEP * ui->s / 2, cy = r.y + dots_h / 2;
	for (int i = 0; i < 3; i++) {
		int cx = S(ui, LOOK_DOT_X + i * LOOK_DOT_STEP);
		struct vui_rect d = { cx - half, cy - half, 2 * half, 2 * half };
		int id = reg(ui, d), h, k, clicked;
		state(ui, id, d, &h, &k, &clicked);
		if (h) hover = i;
		if (k) held = i;
		if (clicked) vwin_dot_do(ui->win, i);
	}
	vwin_dots_draw(ui->win, ui->cv, VY(ui, r.y), dots_h, hover, held);
}

/* ---- the frame of an app ------------------------------------------------------------------------------------------------- */

void vui_header(struct vui *ui, const char *name, int head)
{
	vk_rrect(ui->cv, 0, 0, (float)ui->cv->w, (float)S(ui, LOOK_TOP), 0, C_PANEL);
	vui_title(ui, name, head);
}

void vui_title(struct vui *ui, const char *name, int head)
{
	int w = ui->cv->w, h = S(ui, LOOK_TOP);
	vui_top_area(ui, (struct vui_rect){ 0, 0, w, head > h ? head : h }, h);
	if (name) vui_text(ui, S(ui, LOOK_DOTS_W), 0, h, name, S(ui, 15), C_TEXT, VK_SEMIBOLD, w - S(ui, LOOK_DOTS_W));
}

int vui_tool(struct vui *ui, int *x, int y, int icon, const char *label, int enabled, int compact)
{
	int px = S(ui, compact ? 13 : 14), pad = S(ui, compact ? 6 : 10), space = compact || icon == VK_ICON_NONE ? 0 : S(ui, 24);
	int width = vk_text_width(ui->font, VK_REGULAR, px, label) + 2 * pad + space, mx = ui->mx, my = ui->my;
	struct vui_rect r = { *x, y, width, S(ui, 36) };
	if (!enabled) ui->mx = ui->my = -1;                       /* (nothing lights up, but it keeps its number) */
	int clicked = vui_row(ui, r, 0, (float)S(ui, 8)) && enabled;
	ui->mx = mx; ui->my = my;
	uint32_t col = !enabled ? C_OFF : icon == VK_ICON_TRASH && vui_over(ui, r) ? C_DANGER : C_TEXT;
	if (space) vk_icon(ui->cv, icon, VX(ui, r.x + pad), VY(ui, y + S(ui, 9)), S(ui, 18), enabled && icon == VK_ICON_PLUS ? C_LIGHT : col);
	vui_text(ui, r.x + pad + space, y, r.h, label, px, col, VK_REGULAR, width - 2 * pad - space);
	*x += width + S(ui, 4);
	return clicked;
}

void vui_tool_gap(struct vui *ui, int *x, int y)
{
	vk_rrect(ui->cv, (float)VX(ui, *x + S(ui, 4)), (float)VY(ui, y + S(ui, 8)), 1, (float)S(ui, 20), 0, C_LINE);
	*x += S(ui, 12);
}

void vui_popup(struct vui *ui, struct vui_rect r)
{
	int radius = S(ui, 12);
	for (int i = 6; i > 0; i--) {                                /* a soft shadow, a little lower than the box */
		int d = S(ui, 3 * i);
		vk_rrect(ui->cv, (float)VX(ui, r.x - d), (float)VY(ui, r.y - d + S(ui, 6)), (float)(r.w + 2 * d), (float)(r.h + 2 * d), (float)(radius + d), VK_RGBA(0x000000, 14));
	}
	vk_soft_border(ui->cv, (float)VX(ui, r.x), (float)VY(ui, r.y), (float)r.w, (float)r.h, (float)radius, 1, C_TILE, C_BORDER);
}

int vui_popup_row(struct vui *ui, struct vui_rect r, int icon, const char *label, int mark, int enabled)
{
	int mx = ui->mx, my = ui->my, x = r.x + S(ui, 12);
	if (!enabled) ui->mx = ui->my = -1;
	int clicked = vui_row(ui, r, 0, (float)S(ui, 8)) && enabled;
	ui->mx = mx; ui->my = my;
	uint32_t col = !enabled ? C_OFF : icon == VK_ICON_TRASH && vui_over(ui, r) ? C_DANGER : C_TEXT;
	if (mark > 0) vk_circle(ui->cv, (float)VX(ui, x + S(ui, 4)), (float)VY(ui, r.y + r.h / 2), (float)S(ui, 3), C_LIGHT);
	if (mark >= 0) x += S(ui, 18);
	if (icon != VK_ICON_NONE) {
		vk_icon(ui->cv, icon, VX(ui, x), VY(ui, r.y + (r.h - S(ui, 18)) / 2), S(ui, 18), col);
		x += S(ui, 28);
	}
	vui_text(ui, x, r.y, r.h, label, S(ui, 14), col, mark > 0 ? VK_SEMIBOLD : VK_REGULAR, r.x + r.w - x - S(ui, 8));
	return clicked;
}

void vui_side(struct vui *ui, int bottom)
{
	int y = S(ui, LOOK_TOP), w = S(ui, LOOK_SIDEBAR);
	vk_rrect(ui->cv, 0, (float)y, (float)w, (float)(bottom - y), 0, C_PANEL);
	vk_rrect(ui->cv, (float)w, (float)y, 1, (float)(bottom - y), 0, C_LINE);
}

struct vui_rect vui_side_rect(struct vui *ui, int y)
{
	return (struct vui_rect){ S(ui, 10), y, S(ui, LOOK_SIDEBAR - 20), S(ui, VUI_SIDE_ROW) };
}

void vui_side_label(struct vui *ui, int y, int icon, const char *name, const char *note, int selected)
{
	struct vui_rect r = vui_side_rect(ui, y);
	int size = S(ui, 20), x = r.x + S(ui, icon == VK_ICON_NONE ? 14 : 44), right = r.x + r.w - S(ui, 12);
	if (icon != VK_ICON_NONE)
		vk_icon(ui->cv, icon, VX(ui, r.x + S(ui, 13)), VY(ui, y + (r.h - size) / 2), size, selected ? C_LIGHT : C_TEXT2);
	if (note) {
		int w = vk_text_width(ui->font, VK_REGULAR, S(ui, 12), note);
		vui_text(ui, right - w, y, r.h, note, S(ui, 12), C_TEXT2, VK_REGULAR, w + S(ui, 2));
		right -= w + S(ui, 8);
	}
	vui_text(ui, x, y, r.h, name, S(ui, 14), C_TEXT, selected ? VK_SEMIBOLD : VK_REGULAR, right - x);
}

int vui_side_row(struct vui *ui, int y, int icon, const char *name, const char *note, int selected)
{
	int clicked = vui_row(ui, vui_side_rect(ui, y), selected, (float)S(ui, LOOK_INSET));
	vui_side_label(ui, y, icon, name, note, selected);
	return clicked;
}

void vui_side_title(struct vui *ui, int y, const char *name)
{
	vui_text(ui, S(ui, 24), y + S(ui, 6), S(ui, VUI_SIDE_TITLE - 6), name, S(ui, 13), C_TEXT2, VK_SEMIBOLD, S(ui, LOOK_SIDEBAR - 40));
}

void vui_section(struct vui *ui, int x, int y, int w, const char *name)
{
	vui_text(ui, x, y, S(ui, 24), name, S(ui, 14), C_TEXT2, VK_SEMIBOLD, w);
}

void vui_card(struct vui *ui, struct vui_rect r)
{
	vk_soft_rect(ui->cv, VX(ui, r.x), VY(ui, r.y), r.w, r.h, S(ui, 19), C_PANEL);
}
