/* The top right corner: the level bar (volume and brightness) and the notification cards. The level bar takes the top place
   and the cards move down under it (and back up); newest card on top, at most 4 shown and the rest folded into one
   "+ N more" bar that expands when clicked; each card has its own ×; a plain card closes by itself after CARD_MS (maintainer,
   2026-11-24: one minute), an "Allow internet?" card stays until answered. Sizes from the mock-up.
   See shell.h. */
#include "shell.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CARD_W 300
#define LEVEL_H 56
#define EDGE 12
#define GAP 8
#define SHOWN_MAX 4
#define MORE_H 40
#define TEXT_W 202            /* the space for the title and the detail lines */
#define LEVEL_MS 1500
#define CARD_MS 60000         /* a plain card's life */
#define ASK_H 30              /* the buttons of a question card */
#define ASK_GAP 10

struct cref { struct shell *sh; unsigned id; };
struct dying { struct panel *p; long long at; };
static struct dying dying[24];
static const struct panel_ops card_ops;

static void free_panel(struct panel *p)               /* only a card's panel owns its data (the small cref) */
{
	if (p->ops == &card_ops) free(p->data);
	panel_destroy(p);
}

static struct cards *K(struct shell *sh) { return &sh->cards; }

static void retire(struct shell *sh, struct panel *p)
{
	if (!p) return;
	panel_hide(p, VOIDIX_PANEL_EFFECT_DROP);
	for (int i = 0; i < 24; i++)
		if (!dying[i].p) { dying[i].p = p; dying[i].at = now_ms() + 400; return; }
	free_panel(p);                                   /* no room in the list: remove it at once */
	(void)sh;
}

static int card_index(struct cards *k, unsigned id)
{
	for (int i = 0; i < k->n; i++) if (k->c[i].id == id) return i;
	return -1;
}

/* ---- the text of a card -------------------------------------------------------------------------------------------------------- */

static void wrap(struct shell *sh, struct card *c)
{
	c->line_n = 0;
	const char *p = c->detail;
	char line[128] = "";
	int more = 0;
	while (*p) {
		while (*p == ' ') p++;
		if (!*p) break;
		const char *e = strchr(p, ' ');
		size_t wl = e ? (size_t)(e - p) : strlen(p);
		char word[128];
		snprintf(word, sizeof word, "%.*s", (int)(wl < 127 ? wl : 127), p);
		char trial[256];
		snprintf(trial, sizeof trial, "%s%s%s", line, line[0] ? " " : "", word);
		if (line[0] && text_w(sh, VK_REGULAR, 12, trial) > TEXT_W) {
			if (c->line_n == 2) { more = 1; break; }                 /* the third line is full and there is more */
			snprintf(c->lines[c->line_n++], sizeof c->lines[0], "%s", line);
			snprintf(line, sizeof line, "%s", word);
		} else snprintf(line, sizeof line, "%.127s", trial);
		p += wl;
	}
	if (line[0]) snprintf(c->lines[c->line_n++], sizeof c->lines[0], "%s", line);
	if (more) {                                                      /* end the third line with an ellipsis */
		char *l = c->lines[2];
		for (;;) {
			char t[140];
			snprintf(t, sizeof t, "%s\xe2\x80\xa6", l);
			if (text_w(sh, VK_REGULAR, 12, t) <= TEXT_W || !*l) { snprintf(l, sizeof c->lines[2], "%.127s", t); break; }
			size_t n = strlen(l);
			while (n > 1 && ((unsigned char)l[n - 1] & 0xc0) == 0x80) n--;      /* whole UTF-8 characters */
			l[n - 1] = 0;
		}
	}
	c->h = 2 + 28 + 19 + (c->line_n ? 2 + 16 * c->line_n : 0);
	if (c->ask) c->h += ASK_GAP + ASK_H + 12;                   /* the row of buttons */
}

/* The two buttons of an "Allow internet?" card: 1 Allow, 2 Don't allow (logical, relative to the card). */
static const struct { int x, w; } ask_btn[3] = { { 0, 0 }, { 49, 92 }, { 149, 116 } };

static int btn_hit(const struct card *c, int x, int y)
{
	if (!c->ask) return 0;
	int top = c->h - 12 - ASK_H;
	if (y < top || y >= top + ASK_H) return 0;
	for (int b = 1; b <= 2; b++) if (x >= ask_btn[b].x && x < ask_btn[b].x + ask_btn[b].w) return b;
	return 0;
}

static void card_draw(struct panel *p, struct vk_canvas *cv)
{
	struct cref *r = p->data;
	struct shell *sh = r->sh;
	struct cards *k = K(sh);
	int i = card_index(k, r->id);
	if (i < 0) return;
	struct card *c = &k->c[i];
	int sc = sh->scale;
	vk_rrect_border(cv, 0, 0, (float)(CARD_W * sc), (float)(c->h * sc), (float)(LOOK_INSET * sc), 1, C_CARD, C_EDGE);
	int ic = vk_icon_by_name(c->icon);
	if (!strcmp(c->icon, "battery")) vk_battery(cv, 17 * sc, 15 * sc, 20 * sc, 30, C_LIGHT);       /* as drawn for "Battery low" */
	else vk_icon(cv, ic == VK_ICON_NONE ? VK_ICON_APP : ic, 17 * sc, 15 * sc, 20 * sc, C_LIGHT);
	draw_text(sh, cv, VK_REGULAR, 14, 49, 15, 19, c->title, C_TEXT, TEXT_W);
	for (int l = 0; l < c->line_n; l++)
		draw_text(sh, cv, VK_REGULAR, 12, 49, (float)(15 + 19 + 2 + 16 * l), 16, c->lines[l], C_TEXT2, TEXT_W);
	if (c->ask) {
		int top = c->h - 12 - ASK_H;
		for (int b = 1; b <= 2; b++) {
			uint32_t fill = b == 1 ? (c->down_btn == 1 ? C_LIGHT : C_ACCENT) : (c->down_btn == 2 ? C_PRESSED : c->hover_btn == 2 ? C_ACTIVE : C_TILE);
			if (b == 1 && c->hover_btn == 1 && c->down_btn != 1) fill = C_LIGHT;
			vk_rrect(cv, (float)(ask_btn[b].x * sc), (float)(top * sc), (float)(ask_btn[b].w * sc), (float)(ASK_H * sc), (float)(10 * sc), fill);
			const char *label = b == 1 ? "Allow" : "Don\xe2\x80\x99t allow";
			int tw = text_w(sh, VK_REGULAR, 13, label);
			draw_text(sh, cv, VK_REGULAR, 13, (float)(ask_btn[b].x + (ask_btn[b].w - tw) / 2), (float)top, ASK_H, label,
			          fill == C_LIGHT ? VK_RGB(LOOK_BG) : C_TEXT, (float)ask_btn[b].w);
		}
	}
	float bx = (float)(CARD_W - 1 - 12 - 24), by = 15;
	if (c->hover_close) vk_rrect(cv, bx * (float)sc, by * (float)sc, (float)(24 * sc), (float)(24 * sc), (float)(8 * sc), c->down_close ? C_PRESSED : C_ACTIVE);
	vk_icon(cv, VK_ICON_CLOSE, (int)((bx + 5) * (float)sc), (int)((by + 5) * (float)sc), 14 * sc, C_TEXT2);
}

static int close_hit(int x, int y)
{
	return x >= CARD_W - 1 - 12 - 24 && x < CARD_W - 1 - 12 && y >= 15 && y < 15 + 24;
}

static void card_motion(struct panel *p, int x, int y)
{
	struct cref *r = p->data;
	int i = card_index(K(r->sh), r->id);
	if (i < 0) return;
	int h = close_hit(x, y), b = btn_hit(&K(r->sh)->c[i], x, y);
	if (h != K(r->sh)->c[i].hover_close || b != K(r->sh)->c[i].hover_btn) {
		K(r->sh)->c[i].hover_close = h;
		K(r->sh)->c[i].hover_btn = b;
		panel_damage(p);
	}
}

static void card_leave(struct panel *p)
{
	struct cref *r = p->data;
	int i = card_index(K(r->sh), r->id);
	if (i >= 0 && (K(r->sh)->c[i].hover_close || K(r->sh)->c[i].down_close || K(r->sh)->c[i].hover_btn || K(r->sh)->c[i].down_btn)) {
		K(r->sh)->c[i].hover_close = K(r->sh)->c[i].down_close = 0;
		K(r->sh)->c[i].hover_btn = K(r->sh)->c[i].down_btn = 0;
		panel_damage(p);
	}
}

static void cards_layout(struct shell *sh);

static void card_drop(struct shell *sh, int i)          /* takes card i away (its panel fades out) and lays out the rest */
{
	struct cards *k = K(sh);
	struct panel *gone = k->c[i].p;
	k->c[i].p = NULL;
	memmove(&k->c[i], &k->c[i + 1], sizeof k->c[0] * (size_t)(k->n - i - 1));
	k->c[--k->n].used = 0;
	if (gone) retire(sh, gone);
	if (k->n <= SHOWN_MAX) k->expanded = 0;
	cards_layout(sh);
}

static void card_button(struct panel *p, int x, int y, unsigned button, int down)
{
	struct cref *r = p->data;
	struct shell *sh = r->sh;
	struct cards *k = K(sh);
	int i = card_index(k, r->id);
	if (i < 0 || button != BTN_LEFT) return;
	struct card *c = &k->c[i];
	int in = close_hit(x, y), b = btn_hit(c, x, y);
	if (down) { c->down_close = in; c->down_btn = b; panel_damage(p); return; }
	int was = c->down_close, wasb = c->down_btn;
	c->down_close = 0;
	c->down_btn = 0;
	panel_damage(p);
	if (b && b == wasb) {                                 /* an answer to "Allow internet for APP?" */
		char app_id[64];
		snprintf(app_id, sizeof app_id, "%s", c->ask_app);
		card_drop(sh, i);
		net_decide(app_id, b == 1);
		for (int a = 0; a < sh->napps; a++)
			if (!strcmp(sh->apps[a].id, app_id)) {
				if (launch_app_now(sh, &sh->apps[a]) != 0) {
					char t[160];
					snprintf(t, sizeof t, "Could not start %s", sh->apps[a].name);
					cards_notify(sh, "close", t, "The system would not start it. The reason is in the log.");
				}
				break;
			}
		return;
	}
	if (in && was) card_drop(sh, i);                    /* the ×; clicking elsewhere on the card does nothing */
}

static const struct panel_ops card_ops = { .draw = card_draw, .motion = card_motion, .enter = card_motion, .leave = card_leave, .button = card_button };

/* ---- the "+ N more" bar ----------------------------------------------------------------------------------------------------- */

static void more_draw(struct panel *p, struct vk_canvas *cv)
{
	struct shell *sh = p->data;
	struct cards *k = K(sh);
	int sc = sh->scale;
	uint32_t fill = k->more_down && k->more_hover ? C_PRESSED : k->more_hover ? C_ACTIVE : C_CARD;
	vk_rrect_border(cv, 0, 0, (float)(CARD_W * sc), (float)(MORE_H * sc), (float)(LOOK_INSET * sc), 1, fill, C_EDGE);
	char t[32];
	snprintf(t, sizeof t, "+ %d more", k->n > SHOWN_MAX ? k->n - SHOWN_MAX : 0);
	int w = text_w(sh, VK_REGULAR, 12, t);
	draw_text(sh, cv, VK_REGULAR, 12, (float)(CARD_W - w) / 2, 0, MORE_H, t, C_TEXT2, CARD_W);
}

static void more_motion(struct panel *p, int x, int y)
{
	(void)x; (void)y;
	struct cards *k = K(p->data);
	if (!k->more_hover) { k->more_hover = 1; panel_damage(p); }
}

static void more_leave(struct panel *p)
{
	struct cards *k = K(p->data);
	if (k->more_hover || k->more_down) { k->more_hover = k->more_down = 0; panel_damage(p); }
}

static void more_button(struct panel *p, int x, int y, unsigned button, int down)
{
	(void)x; (void)y;
	struct shell *sh = p->data;
	struct cards *k = K(sh);
	if (button != BTN_LEFT) return;
	if (down) { k->more_down = 1; panel_damage(p); return; }
	int was = k->more_down;
	k->more_down = 0;
	panel_damage(p);
	if (was) { k->expanded = 1; cards_layout(sh); }       /* expands; there is no close button on this bar */
}

static const struct panel_ops more_ops = { .draw = more_draw, .motion = more_motion, .enter = more_motion, .leave = more_leave, .button = more_button };

/* ---- the level bar -------------------------------------------------------------------------------------------------------------- */

static void level_draw(struct panel *p, struct vk_canvas *cv)
{
	struct shell *sh = p->data;
	struct cards *k = K(sh);
	int sc = sh->scale;
	vk_rrect_border(cv, 0, 0, (float)(CARD_W * sc), (float)(LEVEL_H * sc), (float)(LOOK_INSET * sc), 1, C_CARD, C_EDGE);
	int pct = k->level_max > 0 ? (k->level_value * 100 + k->level_max / 2) / k->level_max : 0;
	if (pct > 100) pct = 100;
	vk_icon(cv, k->level_icon == VK_ICON_VOLUME && pct == 0 ? VK_ICON_VOLUME_MUTE : k->level_icon, (1 + 16) * sc, (1 + 11) * sc, 18 * sc, C_TEXT);
	draw_text(sh, cv, VK_REGULAR, 13, (float)(1 + 16 + 18 + 8), 12, 18, k->level_text, C_TEXT, 180);
	char v[16];
	snprintf(v, sizeof v, "%d", pct);
	int w = text_w(sh, VK_SEMIBOLD, 13, v);
	draw_text(sh, cv, VK_SEMIBOLD, 13, (float)(CARD_W - 1 - 16 - w), 12, 18, v, C_TEXT, 60);
	float tx = 1 + 16, tw = (float)(CARD_W - 2 - 32), ty = 12 + 18 + 10;
	vk_rrect(cv, tx * (float)sc, ty * (float)sc, tw * (float)sc, (float)(5 * sc), (float)(2.5f * (float)sc), C_BORDER);
	if (pct > 0) vk_rrect(cv, tx * (float)sc, ty * (float)sc, tw * (float)pct / 100.0f * (float)sc, (float)(5 * sc), (float)(2.5f * (float)sc), C_ACCENT);
}

static const struct panel_ops level_ops = { .draw = level_draw };

void cards_level(struct shell *sh, const char *text, int value, int max)
{
	struct cards *k = K(sh);
	if (!k->level) return;
	snprintf(k->level_text, sizeof k->level_text, "%s", text);
	k->level_value = value;
	k->level_max = max > 0 ? max : 100;
	k->level_icon = !strncasecmp(text, "bright", 6) ? VK_ICON_BRIGHTNESS : VK_ICON_VOLUME;
	k->level_hide_at = now_ms() + LEVEL_MS;
	panel_damage(k->level);
	if (!k->level->shown) {
		panel_show(k->level, VOIDIX_PANEL_EFFECT_DROP);
		cards_layout(sh);                                  /* the cards move down */
	}
}

/* ---- where everything goes ----------------------------------------------------------------------------------------------------- */

static void cards_layout(struct shell *sh)
{
	struct cards *k = K(sh);
	int x = sh->W - EDGE - CARD_W;
	int y = EDGE + (k->level && k->level->shown ? LEVEL_H + GAP : 0);
	int shown = k->expanded ? k->n : (k->n > SHOWN_MAX ? SHOWN_MAX : k->n);
	for (int i = 0; i < k->n; i++) {
		struct card *c = &k->c[i];
		if (i < shown) {
			if (!c->p) {
				struct cref *r = malloc(sizeof *r);
				if (!r) continue;
				r->sh = sh;
				r->id = c->id;
				c->p = panel_new(sh, VOIDIX_SHELL_LAYER_TOAST, &card_ops, r);
				if (!c->p) { free(r); continue; }
				panel_resize(c->p, CARD_W, c->h);
				panel_move(c->p, x, y, 0);
				panel_show(c->p, VOIDIX_PANEL_EFFECT_DROP);
			} else panel_move(c->p, x, y, 1);
			y += c->h + GAP;
		} else if (c->p) {                                  /* folded away now */
			struct panel *gone = c->p;
			c->p = NULL;
			retire(sh, gone);
		}
	}
	if (k->n > shown) {
		if (!k->more && !(k->more = panel_new(sh, VOIDIX_SHELL_LAYER_TOAST, &more_ops, sh))) return;
		if (!k->more->w) {
			panel_resize(k->more, CARD_W, MORE_H);
			panel_move(k->more, x, y, 0);
			panel_show(k->more, VOIDIX_PANEL_EFFECT_DROP);
		} else {
			panel_move(k->more, x, y, 1);
			panel_damage(k->more);
			if (!k->more->shown) panel_show(k->more, VOIDIX_PANEL_EFFECT_DROP);
		}
	} else if (k->more && k->more->shown) {
		panel_hide(k->more, VOIDIX_PANEL_EFFECT_DROP);
	}
}

/* A new card at the front (index 0), empty; NULL if memory ran out. k->n is raised by the caller once it is filled in. */
static struct card *card_new(struct shell *sh)
{
	struct cards *k = K(sh);
	if (k->n == MAX_CARDS) {                                 /* the oldest goes */
		struct panel *gone = k->c[k->n - 1].p;
		retire(sh, gone);
		k->n--;
	}
	struct card *g = vk_grow(k->c, &k->cap, k->n + 1, sizeof *k->c);
	if (!g) return NULL;
	k->c = g;
	memmove(&k->c[1], &k->c[0], sizeof k->c[0] * (size_t)k->n);
	struct card *c = &k->c[0];
	memset(c, 0, sizeof *c);
	c->used = 1;
	c->id = ++k->next_id;
	return c;
}

void cards_notify(struct shell *sh, const char *icon, const char *title, const char *detail)
{
	struct cards *k = K(sh);
	struct card *c = card_new(sh);
	if (!c) return;
	snprintf(c->icon, sizeof c->icon, "%s", icon && icon[0] ? icon : "app");
	snprintf(c->title, sizeof c->title, "%s", title ? title : "");
	snprintf(c->detail, sizeof c->detail, "%s", detail ? detail : "");
	c->expire_at = now_ms() + CARD_MS;
	wrap(sh, c);
	k->n++;
	cards_layout(sh);
}

void cards_ask_network(struct shell *sh, struct app *a)
{
	struct cards *k = K(sh);
	for (int i = 0; i < k->n; i++) if (k->c[i].ask && !strcmp(k->c[i].ask_app, a->id)) return;   /* already asking */
	struct card *c = card_new(sh);
	if (!c) return;
	c->ask = 1;
	snprintf(c->ask_app, sizeof c->ask_app, "%s", a->id);
	snprintf(c->icon, sizeof c->icon, "wifi");
	snprintf(c->title, sizeof c->title, "Allow internet?");
	snprintf(c->detail, sizeof c->detail, "%.60s wants to use the internet. Asked once; you can change it later in Settings.",
	         a->name[0] ? a->name : a->id);
	wrap(sh, c);
	k->n++;
	cards_layout(sh);
}

void cards_init(struct shell *sh)
{
	struct cards *k = K(sh);
	k->level = panel_new(sh, VOIDIX_SHELL_LAYER_TOAST, &level_ops, sh);
	if (!k->level) return;
	panel_resize(k->level, CARD_W, LEVEL_H);
	panel_move(k->level, sh->W - EDGE - CARD_W, EDGE, 0);
	k->level_icon = VK_ICON_VOLUME;
	k->level_max = 100;
}

long long cards_next_deadline(struct shell *sh)
{
	struct cards *k = K(sh);
	long long d = 1LL << 60;
	if (k->level && k->level->shown && k->level_hide_at < d) d = k->level_hide_at;
	for (int i = 0; i < 24; i++) if (dying[i].p && dying[i].at < d) d = dying[i].at;
	for (int i = 0; i < k->n; i++) if (k->c[i].expire_at && k->c[i].expire_at < d) d = k->c[i].expire_at;
	return d;
}

void cards_tick(struct shell *sh, long long now)
{
	struct cards *k = K(sh);
	if (k->level && k->level->shown && now >= k->level_hide_at) {
		panel_hide(k->level, VOIDIX_PANEL_EFFECT_DROP);
		cards_layout(sh);                                    /* the cards move back up */
	}
	for (int i = k->n - 1; i >= 0; i--)                     /* oldest first; card_drop moves only the ones after i */
		if (k->c[i].expire_at && now >= k->c[i].expire_at) card_drop(sh, i);
	for (int i = 0; i < 24; i++)
		if (dying[i].p && now >= dying[i].at) {
			free_panel(dying[i].p);
			dying[i].p = NULL;
		}
}
