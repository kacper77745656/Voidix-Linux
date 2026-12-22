/* The question before the computer goes off or restarts while documents are not saved. Without such documents nothing is asked.
   It comes from the power buttons of the home menu (ask_power), and through vpower from Settings and the laptop's own power
   button ("ask poweroff"). Which documents are not saved is read from the windows' titles (mark_of).
     Save first         every such window is asked to close, one after the other, and its app asks what to do with the changes.
                        When the last one has closed the computer goes off after a short countdown that can still be stopped.
     Shut down anyway   at once.
     Cancel, Esc or a click outside: nothing happens. A click on a document brings its window to the front.
   See shell.h. */
#include "shell.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

#define ASK_W 440
#define PAD 22
#define ROWS_Y 84
#define ROW_H 44
#define BTN_H 38
#define BTN_GAP LOOK_GAP
#define COUNT_MS 5000            /* the countdown after everything was saved */
#define REVIEW_MS 120000         /* a document asked to close by "Save first" and closed later than this no longer counts */

#define C_SOLID (C_MENU | 0xff000000u)       /* a question is read, not looked through */

enum { B_CANCEL, B_ANYWAY, B_SAVE };       /* the buttons, from left to right */

static struct ask *A(struct shell *sh) { return &sh->ask; }

static const char *command_of(struct ask *a) { return a->restart ? "reboot" : "poweroff"; }

/* The document apps end their window's title so while there are changes: "Letter.vxd * - Writer". Only theirs count:
   a web page chooses the title of a browser's window. A new document app is added here. */
static const struct { const char *app_id, *mark; } documents[] = {
	{ "writer", " * - Writer" }, { "spreadsheet", " * - Spreadsheet" }, { "database", " * - Database" }, { "vmedia", " * - V-Media" },
};

/* Where the mark starts in the title; NULL: nothing to save. */
static const char *mark_of(const struct win *w)
{
	for (size_t i = 0; w->used && i < sizeof documents / sizeof *documents; i++) {
		size_t n = strlen(w->title), m = strlen(documents[i].mark);
		if (!strcmp(w->app_id, documents[i].app_id)) return n >= m && !strcmp(w->title + n - m, documents[i].mark) ? w->title + n - m : NULL;
	}
	return NULL;
}

/* The windows with unsaved work: the first ASK_ROWS in a->ids, all of them counted in a->n. */
static void collect(struct shell *sh)
{
	struct ask *a = A(sh);
	a->n = 0;
	for (int i = 0; i < sh->nwins; i++) {
		if (!mark_of(&sh->wins[i])) continue;
		if (a->n < ASK_ROWS) a->ids[a->n] = sh->wins[i].id;
		a->n++;
	}
}

static int rows(struct ask *a) { return a->go_at ? 0 : a->n < ASK_ROWS ? a->n : ASK_ROWS; }
static int more(struct ask *a) { return !a->go_at && a->n > ASK_ROWS; }
static int ask_h(struct ask *a) { return ROWS_Y + rows(a) * ROW_H + (more(a) ? 24 : 0) + (a->by_button && !a->go_at ? 24 : 0) + (a->go_at ? 0 : 14) + BTN_H + PAD; }
static int buttons(struct ask *a) { return a->go_at ? 2 : 3; }

static const char *label_of(struct ask *a, int b)
{
	if (a->go_at) return b == B_CANCEL ? "Cancel" : a->restart ? "Restart now" : "Shut down now";
	return b == B_CANCEL ? "Cancel" : b == B_SAVE ? "Save first" : a->restart ? "Restart anyway" : "Shut down anyway";
}

/* The buttons stand at the right, the one that Enter presses last. */
static void button_rect(struct shell *sh, int b, int *x, int *y, int *w)
{
	struct ask *a = A(sh);
	int right = ASK_W - PAD;
	for (int i = buttons(a) - 1; i >= 0; i--) {
		*w = text_w(sh, VK_SEMIBOLD, 14, label_of(a, i)) + 32;
		*x = right - *w;
		if (i == b) break;
		right = *x - BTN_GAP;
	}
	*y = ask_h(a) - PAD - BTN_H;
}

/* What is under the pointer: a document (0..), a button (ASK_ROWS + 0..2) or nothing (-1). */
static int hit(struct shell *sh, int x, int y)
{
	struct ask *a = A(sh);
	if (x >= PAD - 10 && x < ASK_W - PAD + 10 && y >= ROWS_Y && y < ROWS_Y + rows(a) * ROW_H) return (y - ROWS_Y) / ROW_H;
	for (int b = 0; b < buttons(a); b++) {
		int bx, by, bw;
		button_rect(sh, b, &bx, &by, &bw);
		if (x >= bx && x < bx + bw && y >= by && y < by + BTN_H) return ASK_ROWS + b;
	}
	return -1;
}

static int seconds_left(struct ask *a)
{
	long long d = a->go_at - now_ms();
	return d <= 0 ? 0 : (int)((d + 999) / 1000);
}

static void ask_draw(struct panel *p, struct vk_canvas *cv)
{
	struct shell *sh = p->sh;
	struct ask *a = A(sh);
	int sc = sh->scale, h = ask_h(a);
	char t[200];
	vk_soft_border(cv, 0, 0, (float)(ASK_W * sc), (float)(h * sc), (float)(20 * sc), 1, C_SOLID, C_EDGE);
	if (a->go_at) snprintf(t, sizeof t, "%s in %d s", a->restart ? "Restarting" : "Shutting down", seconds_left(a));
	else snprintf(t, sizeof t, a->restart ? "Restart?" : "Shut down?");
	draw_text(sh, cv, VK_SEMIBOLD, 18, PAD, 20, 26, t, C_TEXT, ASK_W - 2 * PAD);
	if (a->go_at) snprintf(t, sizeof t, "Everything is saved.");
	else if (a->n == 1) snprintf(t, sizeof t, "This document has changes that are not saved.");
	else snprintf(t, sizeof t, "These %d documents have changes that are not saved.", a->n);
	draw_text(sh, cv, VK_REGULAR, 14, PAD, 48, 22, t, C_TEXT2, ASK_W - 2 * PAD);
	for (int i = 0; i < rows(a); i++) {
		struct win *w = window_find(sh, a->ids[i]);
		if (!w) continue;
		int y = ROWS_Y + i * ROW_H;
		if (a->hover == i)
			vk_rrect(cv, (float)((PAD - 10) * sc), (float)(y * sc), (float)((ASK_W - 2 * PAD + 20) * sc), (float)(ROW_H * sc), (float)(10 * sc),
			         a->down == i ? C_PRESSED : C_TILE);
		struct app *app = app_by_id(sh, w->app_id);
		const char *name = app ? app->name : w->app_id, *mark = mark_of(w);
		draw_app_icon(sh, cv, app, name, PAD * sc, (y + (ROW_H - 24) / 2) * sc, 24 * sc);
		int nw = text_w(sh, VK_REGULAR, 13, name);
		if (nw > 130) nw = 130;
		draw_text(sh, cv, VK_REGULAR, 13, (float)(ASK_W - PAD - nw), (float)y, ROW_H, name, C_TEXT2, (float)nw);
		snprintf(t, sizeof t, "%.*s", mark ? (int)(mark - w->title) : (int)strlen(w->title), w->title);
		draw_text(sh, cv, VK_REGULAR, 15, PAD + 36, (float)y, ROW_H, t, C_TEXT, (float)(ASK_W - 2 * PAD - 36 - nw - 14));
	}
	int y = ROWS_Y + rows(a) * ROW_H;
	if (more(a)) {
		snprintf(t, sizeof t, "and %d more", a->n - ASK_ROWS);
		draw_text(sh, cv, VK_REGULAR, 13, PAD + 36, (float)y, 20, t, C_TEXT2, 200);
		y += 24;
	}
	if (a->by_button && !a->go_at)
		draw_text(sh, cv, VK_REGULAR, 13, PAD, (float)(y + 4), 20, "Press the power button again to shut down anyway.", C_TEXT2, ASK_W - 2 * PAD);
	for (int b = 0; b < buttons(a); b++) {
		int bx, by, bw, over = a->hover == ASK_ROWS + b, held = over && a->down == a->hover, first = b == buttons(a) - 1;
		button_rect(sh, b, &bx, &by, &bw);
		uint32_t fill = first ? (over ? C_LIGHT : C_ACCENT) : held ? C_PRESSED : over ? C_ACTIVE : C_TILE;
		if (a->key == b) vk_rrect(cv, (float)((bx - 3) * sc), (float)((by - 3) * sc), (float)((bw + 6) * sc), (float)((BTN_H + 6) * sc), (float)(13 * sc), C_LIGHT);
		if (a->key == b) vk_rrect(cv, (float)((bx - 2) * sc), (float)((by - 2) * sc), (float)((bw + 4) * sc), (float)((BTN_H + 4) * sc), (float)(12 * sc), C_SOLID);
		vk_rrect(cv, (float)(bx * sc), (float)(by * sc), (float)(bw * sc), (float)(BTN_H * sc), (float)(10 * sc), fill);
		draw_text(sh, cv, VK_SEMIBOLD, 14, (float)(bx + 16), (float)by, BTN_H, label_of(a, b), fill == C_LIGHT ? VK_RGB(LOOK_BG) : C_TEXT, (float)(bw - 16));
	}
}

/* ---- opening, closing, what follows ------------------------------------------------------------------------------------------ */

static void lay_out(struct shell *sh)
{
	struct ask *a = A(sh);
	int h = ask_h(a);
	panel_resize(a->p, ASK_W, h);
	panel_move(a->p, (sh->W - ASK_W) / 2, (sh->H - h) / 2, 0);
	panel_damage(a->p);
}

/* counting: everything is saved, the countdown; else the question. */
static void show(struct shell *sh, int counting)
{
	struct ask *a = A(sh);
	a->go_at = counting ? now_ms() + COUNT_MS : 0;
	a->hover = a->down = -1;
	a->key = -1;
	lay_out(sh);
	if (a->open) return;
	shell_close_menus(sh, NULL);
	a->open = 1;
	panel_show(a->p, VOIDIX_PANEL_EFFECT_RISE);
	panel_grab(a->p);
}

void ask_close(struct shell *sh)
{
	struct ask *a = A(sh);
	if (!a->open) return;
	a->open = 0;
	a->go_at = 0;
	panel_ungrab(a->p);
	panel_hide(a->p, VOIDIX_PANEL_EFFECT_RISE);
	power_send(sh, "asked");                             /* vpower: the power button asks again from now on */
}

static void go(struct shell *sh)
{
	ask_close(sh);
	A(sh)->review = 0;
	power_send(sh, "%s", command_of(A(sh)));
}

/* The next document of "Save first": its window comes to the front and is asked to close. None left: the countdown. */
static void review_next(struct shell *sh)
{
	struct ask *a = A(sh);
	collect(sh);
	a->review = a->n ? a->ids[0] : 0;
	if (!a->review) { a->by_button = 0; show(sh, 1); return; }
	a->review_until = now_ms() + REVIEW_MS;
	voidix_shell_activate_window(sh->vs, a->review);
	voidix_shell_close_window(sh->vs, a->review);
}

/* Asked to go off or restart. by_button: the laptop's power button (vpower waits for "asking"; pressed again, it goes ahead). */
void ask_power(struct shell *sh, int restart, int by_button)
{
	struct ask *a = A(sh);
	a->restart = restart;
	a->review = 0;
	collect(sh);
	if (!a->n) { go(sh); return; }
	a->by_button = by_button;
	show(sh, 0);
	power_send(sh, "asking");
}

/* A window closed. */
void ask_window_closed(struct shell *sh, uint32_t id)
{
	struct ask *a = A(sh);
	if (a->review == id && id) {
		if (now_ms() < a->review_until) review_next(sh);
		else a->review = 0;
	}
	ask_windows_changed(sh);
}

/* A title changed or a window came or went while the question is open. */
void ask_windows_changed(struct shell *sh)
{
	struct ask *a = A(sh);
	if (!a->open) return;
	int had = a->n;
	uint32_t was[ASK_ROWS];
	memcpy(was, a->ids, sizeof was);
	collect(sh);
	if (a->n && (a->go_at || a->n != had || memcmp(was, a->ids, sizeof was[0] * (size_t)rows(a)))) show(sh, 0);
	else if (!a->n && !a->go_at) { a->by_button = 0; show(sh, 1); }
}

long long ask_next_deadline(struct shell *sh)
{
	struct ask *a = A(sh);
	if (!a->open || !a->go_at) return 1LL << 60;
	int s = seconds_left(a);
	return a->go_at - (s > 0 ? s - 1 : 0) * 1000LL;      /* when the number changes */
}

void ask_tick(struct shell *sh, long long now)
{
	struct ask *a = A(sh);
	if (!a->open || !a->go_at) return;
	if (now >= a->go_at) go(sh);
	else if (seconds_left(a) != a->shown_s) { a->shown_s = seconds_left(a); panel_damage(a->p); }
}

/* ---- the pointer and the keyboard ---------------------------------------------------------------------------------------------- */

static void press(struct shell *sh, int b)
{
	if (b == B_CANCEL) ask_close(sh);
	else if (b == B_SAVE) { ask_close(sh); review_next(sh); }
	else go(sh);                                         /* "anyway", or "now" in the countdown */
}

static void ask_motion(struct panel *p, int x, int y)
{
	struct ask *a = A(p->sh);
	int h = hit(p->sh, x, y);
	if (h != a->hover) { a->hover = h; panel_damage(p); }
}

static void ask_leave(struct panel *p)
{
	struct ask *a = A(p->sh);
	if (a->hover != -1 || a->down != -1) { a->hover = a->down = -1; panel_damage(p); }
}

static void ask_button(struct panel *p, int x, int y, unsigned button, int down)
{
	struct shell *sh = p->sh;
	struct ask *a = A(sh);
	int h = hit(sh, x, y);
	if (button != BTN_LEFT) return;
	panel_damage(p);
	if (down) { a->down = a->hover = h; return; }
	int was = a->down;
	a->down = -1;
	if (h < 0 || h != was) return;
	if (h >= ASK_ROWS) { press(sh, h - ASK_ROWS); return; }
	uint32_t id = a->ids[h];
	ask_close(sh);
	voidix_shell_activate_window(sh->vs, id);
}

static void ask_key(struct panel *p, unsigned code, int down)
{
	struct shell *sh = p->sh;
	struct ask *a = A(sh);
	int n = buttons(a), at = a->key < 0 ? n - 1 : a->key;       /* Enter presses the last one unless another was chosen */
	if (!down) return;
	switch (code) {
	case KEY_ESC: ask_close(sh); return;
	case KEY_ENTER: case KEY_KPENTER: press(sh, at); return;
	case KEY_LEFT: a->key = at > 0 ? at - 1 : 0; break;
	case KEY_RIGHT: a->key = at < n - 1 ? at + 1 : at; break;
	case KEY_TAB: a->key = (at + (sh->mod_shift ? n - 1 : 1)) % n; break;
	default: return;
	}
	panel_damage(p);
}

static void ask_dismissed(struct panel *p) { ask_close(p->sh); }

static const struct panel_ops ask_ops = { .draw = ask_draw, .motion = ask_motion, .enter = ask_motion, .leave = ask_leave,
                                          .button = ask_button, .key = ask_key, .dismissed = ask_dismissed };

void ask_init(struct shell *sh)
{
	struct ask *a = A(sh);
	a->p = panel_new(sh, VOIDIX_SHELL_LAYER_MENU, &ask_ops, sh);
	a->hover = a->down = a->key = -1;
}
