/* Workshop: the window. At the left the manager and its team, in the middle the chat with one of them, and under it the box to
 * write in. What there is to show is in `team` (workshop.h); the texts are laid out by workshop_text.c.
 *
 * Every picture is drawn whole from top to bottom (vui.h), vwin sends what changed. Nothing here runs by itself: a picture is
 * made after something the user did, after something a Claude said, and for the caret (which stops after ten seconds).
 */
#define _GNU_SOURCE
#include "workshop.h"
#include "workshop_text.h"
#include "vui.h"
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static struct vui ui;
static struct vwin *win;
#include "para.h"

#define AMBER VK_RGB(0xe3b862)
#define TROUBLE VK_RGB(LOOK_ERROR)
#define R(x, y, w, h) ((struct vui_rect){ x, y, w, h })
enum { M_NONE, M_CLOSE, M_NEW, M_SWITCH, M_DELETE };

static int at;                                   /* whose chat is open: an index into the job's who[] */
static struct wedit **box;                       /* what is being written to each of them: it is still there when its chat is opened again */
static int nbox, box_cap;
static int box_off, box_moved, box_held;
static int mark_i = -1, mark_a, mark_b, mark_held;     /* the marked part of the chat: an entry, from and to */
static long long press_ms;
static int modal, quitting, side_off, jobs_open, jobs_off;
static char go_job[32];                          /* the job that modal is about */
static int stays;                                /* M_DELETE: so many copies of code would stay, in this folder; what the job is called */
static char *stays_in, *go_title;
static int menu_at, menu_off, menu_shut;         /* the list of commands: the lit row, how far it is scrolled, Esc closed it */
static char *odd;                                /* a text like a command nobody knows: Enter once more sends it as it is */
static struct wpast *past;
static int npast;
static struct wpicture *pics;
static struct vk_image **thumbs;
static int npics, pics_cap, thumbs_cap;
static const char *hint;                         /* said once over the box */

static struct wclaude *who(void) { if (at >= team.job->n) at = 0; return team.job->who[at]; }
static struct wedit *writing(void)
{
	who();                                   /* (another job may have a smaller team) */
	while (nbox <= at) {
		struct wedit **v = vk_grow(box, &box_cap, nbox + 1, sizeof *v);
		if (!v || !(v[nbox] = calloc(1, sizeof **v))) abort();
		box = v;
		nbox++;
	}
	return box[at];
}
static void drop_boxes(int from) { while (nbox > from) { we_free(box[--nbox]); free(box[nbox]); } }

static int txt(int x, int y, int h, const char *t, int px, uint32_t col, int weight, int maxw) { return vui_text(&ui, x, y, h, t, S(&ui, px), col, weight, maxw); }
static int txt_right(int right, int y, int h, const char *t, int px, uint32_t col, int weight)      /* its width */
{
	int w = vk_text_width(ui.font, weight, S(&ui, px), t);
	txt(right - w, y, h, t, px, col, weight, w + S(&ui, 2));
	return w;
}
static void fill(int x, int y, int w, int h, int r, uint32_t col) { vk_rrect(ui.cv, (float)VX(&ui, x), (float)VY(&ui, y), (float)w, (float)h, (float)r, col); }
static void frame(int x, int y, int w, int h, uint32_t in, uint32_t line) { vk_soft_border(ui.cv, (float)VX(&ui, x), (float)VY(&ui, y), (float)w, (float)h, (float)S(&ui, 13), 1, in, line); }

/* When something is possible again, "14:30" or "Friday 10:00". */
static const char *clock_words(long long when, char *b, size_t n)
{
	time_t t = (time_t)when, now = time(NULL);
	struct tm a, c;
	localtime_r(&t, &a);
	localtime_r(&now, &c);
	strftime(b, n, a.tm_yday == c.tm_yday && a.tm_year == c.tm_year ? "%H:%M" : t - now < 6 * 86400 ? "%A %H:%M" : "%-d %B %H:%M", &a);
	return b;
}

/* ---- the entries of a chat ------------------------------------------------------------------------------------------------ */

/* What is kept of an entry between two pictures: its text in lines and its height. A job of two days has 1400 entries, and every
   picture asks all of them how high they are: until 2026-12-30 those without a kept text were measured anew, for half a second. */
struct laid { struct wtext t; int changed, w, s, h; };            /* for a chat w wide; h -1: not known yet, t.w -1: not laid out */
static void forget(void *p) { struct laid *l = p; wt_free(&l->t); free(l); }

static struct laid *kept(struct wentry *e, int w)
{
	struct laid *l = e->look;
	if (l && l->changed == e->changed && l->w == w && l->s == ui.s) return l;
	if (!l && !(l = e->look = calloc(1, sizeof *l))) abort();
	l->changed = e->changed; l->w = w; l->s = ui.s;
	l->h = l->t.w = -1;
	return l;
}
/* The entry's text in lines of w; kept() was asked before, by height(). */
static const struct wtext *laid(struct wentry *e, const char *text, int marks, int px, int w)
{
	struct laid *l = e->look;
	if (l->t.w != w) wt_lay(&l->t, ui.font, text, marks, S(&ui, px), w, ui.s);
	return &l->t;
}

/* The text of entry i at x, y: drawn, and marked with the mouse. */
static int under = -1, under_x, under_y;                          /* the text the pointer is over in this picture */
static void show_text(const struct wtext *t, int i, int x, int y, uint32_t col)
{
	int a = mark_a < mark_b ? mark_a : mark_b, b = mark_a < mark_b ? mark_b : mark_a, on = i == mark_i;
	wt_draw(t, ui.cv, ui.font, VX(&ui, x), VY(&ui, y), col, on ? a : 0, on ? b : 0);
	if (on && mark_held && ui.down) mark_b = wt_at(t, ui.font, ui.mx - x, ui.my - ui.shy - y);
	if (vui_over(&ui, R(x - S(&ui, 6), y, t->w + S(&ui, 12), t->h))) { under = i; under_x = x; under_y = y; }
}

static const char *model_words(int small) { return small ? "Sonnet 5.6" : "Opus 5.6"; }

static int plan_card(struct wentry *e, int i, int x, int y, int w, int draw)
{
	int p = S(&ui, 16), y0 = y, tw = w - 2 * p, n = 0, open = e->state == WS_OPEN;
	char b[80];
	const struct wj *list = wj_get(e->data, "workers");
	for (const struct wj *v = list ? list->child : NULL; v; v = v->next) n++;
	x += p; y += S(&ui, 12);
	snprintf(b, sizeof b, n == 1 ? "Plan: one worker" : "Plan: %d workers", n);
	if (draw) txt(x, y, S(&ui, 24), b, 16, C_TEXT, VK_SEMIBOLD, tw);
	y += S(&ui, 28);
	const struct wtext *t = laid(e, e->text, 1, 15, tw);
	if (draw) show_text(t, i, x, y, C_TEXT);
	y += t->h + S(&ui, 10);
	for (const struct wj *v = list ? list->child : NULL; v; v = v->next) {
		if (draw) fill(x, y, tw, 1, 0, C_LINE);
		y += S(&ui, 8);
		if (draw) {
			snprintf(b, sizeof b, "%s \xc2\xb7 %s", model_words(wj_is(v, "model", "sonnet")), wj_true(v, "edits") ? "changes code" : "only looks");
			int rw = txt_right(x + tw, y, S(&ui, 20), b, 12, C_TEXT2, VK_REGULAR);
			txt(x, y, S(&ui, 20), wj_str(v, "name"), 14, C_TEXT, VK_SEMIBOLD, tw - rw - S(&ui, 12));
		}
		y += S(&ui, 21);
		y += para(x, y, tw, wj_str(v, "task"), S(&ui, 13), C_TEXT2, VK_REGULAR, draw) + S(&ui, 8);
	}
	y += S(&ui, 6);
	if (open) {
		if (draw) {
			if (vui_button(&ui, R(x, y, S(&ui, 104), S(&ui, 36)), "Start", 1, !team.closing)) { team_start(i); vwin_redraw(win); }
			if (vui_button(&ui, R(x + S(&ui, 112), y, S(&ui, 104), S(&ui, 36)), "Change", 0, !team.closing)) { hint = "Write what should be different"; vwin_redraw(win); }
			if (vui_button(&ui, R(x + S(&ui, 224), y, S(&ui, 88), S(&ui, 36)), "No", 0, !team.closing)) { team_drop_plan(i); vwin_redraw(win); }
		}
		y += S(&ui, 36);
	} else {
		if (draw) txt(x, y, S(&ui, 20), e->state == WS_YES ? "Started" : e->state == WS_NO ? "Not started" : "A newer plan took its place", 13, C_TEXT2, VK_REGULAR, tw);
		y += S(&ui, 20);
	}
	return y + S(&ui, 14) - y0;
}

static int ask_card(struct wentry *e, int i, int x, int y, int w, int draw)
{
	int p = S(&ui, 16), y0 = y, tw = w - 2 * p, open = e->state == WS_OPEN, k = 0;
	x += p; y += S(&ui, 14);
	const struct wtext *t = laid(e, e->text, 1, 15, tw);
	if (draw) show_text(t, i, x, y, C_TEXT);
	y += t->h + S(&ui, 12);
	const struct wj *list = wj_get(e->data, "options");
	for (const struct wj *v = list ? list->child : NULL; v; v = v->next) {
		int in = S(&ui, 14), h = para(0, 0, tw - 2 * in, v->str, S(&ui, 14), 0, VK_REGULAR, 0) + S(&ui, 16), mine = e->state == ++k;
		if (draw && open) { if (vui_button(&ui, R(x, y, tw, h), "", 0, !team.closing)) { team_answer(i, k - 1); vwin_redraw(win); } }
		else if (draw && mine) frame(x, y, tw, h, C_HOVER, C_BORDER);
		if (draw) para(x + in, y + S(&ui, 8), tw - 2 * in, v->str, S(&ui, 14), open || mine ? C_TEXT : C_OFF, mine ? VK_SEMIBOLD : VK_REGULAR, 1);
		y += h + S(&ui, 8);
	}
	const char *end = open ? "Or write your own answer below." : e->state == WS_WORDS ? "Answered in your own words" : e->state == WS_GONE ? "Not needed any more" : "";
	if (end[0]) { if (draw) txt(x, y, S(&ui, 20), end, 13, C_TEXT2, VK_REGULAR, tw); y += S(&ui, 22); }
	return y + S(&ui, 8) - y0;
}

static int permit_card(struct wentry *e, int i, int x, int y, int w, int draw)
{
	int p = S(&ui, 16), y0 = y, tw = w - 2 * p;
	const char *tool = wj_str(e->data, "tool"), *what, *does, *why;
	const struct wj *in = wj_get(e->data, "input");
	char b[200];
	struct wbuf all = { 0 };
	if (!strcmp(tool, "Bash")) { does = "run a command"; what = wj_str(in, "command"); }
	else if (!strcmp(tool, "Write") || !strcmp(tool, "Edit") || !strcmp(tool, "NotebookEdit")) { does = "change a file"; what = wj_str(in, wj_get(in, "file_path") ? "file_path" : "notebook_path"); }
	else if (!strcmp(tool, "Read")) { does = "read a file"; what = wj_str(in, "file_path"); }
	else if (!strcmp(tool, "WebFetch")) { does = "open a web page"; what = wj_str(in, "url"); }
	else { does = NULL; what = ""; }
	if (!what[0] && in) { wb_f(&all, "%j", in); if (!all.bad) what = all.p; }
	why = wj_str(in, "description");
	if (does) snprintf(b, sizeof b, "%s wants to %s", e->who[0] ? e->who : "The manager", does);
	else snprintf(b, sizeof b, "%s wants to use %.60s", e->who[0] ? e->who : "The manager", tool);
	x += p; y += S(&ui, 12);
	y += para(x, y, tw, b, S(&ui, 15), C_TEXT, VK_SEMIBOLD, draw) + S(&ui, 2);
	if (why[0]) y += para(x, y, tw, why, S(&ui, 13), C_TEXT2, VK_REGULAR, draw);
	y += S(&ui, 8);
	const struct wtext *t = laid(e, what, 2, 15, tw);
	if (draw) show_text(t, i, x, y, C_TEXT);
	y += t->h + S(&ui, 12);
	if (e->state == WS_OPEN) {
		if (draw) {
			if (vui_button(&ui, R(x, y, S(&ui, 104), S(&ui, 36)), "Allow", 1, !team.closing)) { team_permit(i, 1); vwin_redraw(win); }
			if (vui_button(&ui, R(x + S(&ui, 112), y, S(&ui, 104), S(&ui, 36)), "Deny", 0, !team.closing)) { team_permit(i, 0); vwin_redraw(win); }
		}
		y += S(&ui, 36);
	} else {
		if (draw) txt(x, y, S(&ui, 20), e->state == WS_YES ? "Allowed" : e->state == WS_NO ? "Denied" : "Not needed any more", 13, C_TEXT2, VK_REGULAR, tw);
		y += S(&ui, 20);
	}
	wb_free(&all);
	return y + S(&ui, 14) - y0;
}

static int height(struct wclaude *c, int i, int w);

/* Entry i of c at x, y: its height, and with draw it is drawn. */
static int entry(struct wclaude *c, int i, int x, int y, int w, int draw)
{
	struct wentry *e = c->chat[i];
	int p = S(&ui, 14), q = S(&ui, 9), top = 0;
	char b[300];
	ui.nid = 10000 + i * 16;
	switch (e->kind) {
	case WE_USER: case WE_MANAGER: {
		int most = w * 4 / 5 - 2 * p, mine = e->kind == WE_USER;
		const struct wtext *t = laid(e, e->text, mine ? -team_command_len(e->text) : 1, 15, most);
		int bw = t->used + 2 * p, bh = (e->text[0] ? t->h : 0) + (e->pictures ? S(&ui, 20) : 0) + 2 * q, bx = mine ? x + w - bw : x;
		if (e->pictures && bw < S(&ui, 120)) { bw = S(&ui, 120); bx = mine ? x + w - bw : x; }
		if (!mine) { top = S(&ui, 20); if (draw) txt(x + S(&ui, 2), y, S(&ui, 18), "Manager", 12, C_TEXT2, VK_SEMIBOLD, w); }
		if (draw) {
			frame(bx, y + top, bw, bh, mine ? C_HOVER : C_PANEL, mine ? C_HOVER : C_LINE);
			if (e->text[0]) show_text(t, i, bx + p, y + top + q, C_TEXT);
			if (e->pictures) {
				snprintf(b, sizeof b, e->pictures == 1 ? "with a picture" : "with %d pictures", e->pictures);
				txt(bx + p, y + top + bh - q - S(&ui, 18), S(&ui, 18), b, 12, C_TEXT2, VK_REGULAR, bw);
			}
		}
		return top + bh;
	}
	case WE_CLAUDE: {
		const struct wtext *t = laid(e, e->text, 1, 15, w);
		if (draw) show_text(t, i, x, y, C_TEXT);
		return t->h;
	}
	case WE_NOTE: case WE_TROUBLE: {
		const struct wtext *t = laid(e, e->text, 0, e->kind == WE_NOTE ? 13 : 14, w);
		if (draw) show_text(t, i, x, y, e->kind == WE_NOTE ? C_TEXT2 : TROUBLE);
		return t->h;
	}
	case WE_TOOLS: return para(x, y, w, team_tool_words(e, b, sizeof b), S(&ui, 13), C_OFF, VK_REGULAR, draw);
	default: {
		int (*card)(struct wentry *, int, int, int, int, int) = e->kind == WE_PLAN ? plan_card : e->kind == WE_ASK ? ask_card : permit_card;
		if (!draw) return card(e, i, x, y, w, 0);
		int h = height(c, i, w);
		frame(x, y, w, h, C_PANEL, e->state == WS_OPEN ? C_ACCENT : C_LINE);
		card(e, i, x, y, w, 1);
		return h;
	}
	}
}
static int height(struct wclaude *c, int i, int w)
{
	struct laid *l = kept(c->chat[i], w);
	if (l->h < 0) l->h = entry(c, i, 0, 0, w, 0);
	return l->h;
}
static int gap(const struct wclaude *c, int i)              /* over entry i */
{
	#define QUIET(k) ((k) == WE_TOOLS || (k) == WE_NOTE)
	return !i ? 0 : S(&ui, QUIET(c->chat[i]->kind) && QUIET(c->chat[i - 1]->kind) ? 4 : QUIET(c->chat[i]->kind) || QUIET(c->chat[i - 1]->kind) ? 10 : 18);
}
static const char *busy_words(const struct wclaude *c, char *b, size_t n)      /* "": it does nothing */
{
	const struct wclaude *m = team.job->who[0];
	b[0] = 0;
	for (int i = 0; c->busy && i < m->nchat; i++)
		if (m->chat[i]->kind == WE_PERMIT && m->chat[i]->state == WS_OPEN && !strcmp(m->chat[i]->who, c->name)) return c == m ? "Waits for your answer" : "Waits for your answer in the manager's chat";
	if (c->state == WM_QUEUED) snprintf(b, n, "Waits for free memory");
	else if (c->prep) snprintf(b, n, "Getting its copy of the code");
	else if (c->busy) snprintf(b, n, "%s", c->doing[0] ? c->doing : c->begun ? "Thinking" : "Starting");
	else if (c->tasks) snprintf(b, n, "Waits for a command that is still running");
	return b;
}

static void empty(struct vui_rect a, int x, int w)
{
	const char *t = "What should be done?";
	const char *d = "You talk to the manager. A big job gets a team of Claudes that work side by side, and you see the plan before anybody starts.";
	int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 22), t), y = a.y + a.h / 2 - S(&ui, 50), dw = w > S(&ui, 440) ? S(&ui, 440) : w;
	txt(x + (w - tw) / 2, y, S(&ui, 32), t, 22, C_TEXT, VK_SEMIBOLD, w);
	para(x + (w - dw) / 2, y + S(&ui, 40), dw, d, S(&ui, 14), C_TEXT2, VK_REGULAR, 1);
}

/* Instead of the chat: what Workshop needs first. locked: Voidix has to restart before it lets Workshop work. */
#define GET_CLAUDE "curl -fsSL https://claude.ai/install.sh | bash"
static void setup_page(struct vui_rect a, int locked)
{
	static int copied;
	int w = a.w - S(&ui, 48) < S(&ui, 510) ? a.w - S(&ui, 48) : S(&ui, 510), x = a.x + (a.w - w) / 2, px = S(&ui, 14), gap = S(&ui, 14), y = a.y + a.h / 2 - S(&ui, locked ? 70 : 160);
	if (y < a.y + S(&ui, 8)) y = a.y + S(&ui, 8);
	txt(x, y, S(&ui, 32), locked ? "Restart Voidix once" : "Workshop needs Claude Code", 22, C_TEXT, VK_SEMIBOLD, w);
	y += S(&ui, 42);
	if (locked) {
		y += para(x, y, w, "Workshop is here, and Voidix lets it work after the next restart.", px, C_TEXT2, VK_REGULAR, 1) + gap;
		para(x, y, w, "If you still see this after a restart, this Voidix is too old for it: open Settings, System, Updates.", px, C_TEXT2, VK_REGULAR, 1);
		return;
	}
	y += para(x, y, w, "Claude Code is a program by Anthropic. Workshop starts it for you, and you use your own Claude account with it.", px, C_TEXT2, VK_REGULAR, 1) + S(&ui, 22);
	y += para(x, y, w, "1.  Open Terminal, paste this line and press Enter.", px, C_TEXT, VK_REGULAR, 1) + S(&ui, 8);
	int h = S(&ui, 46), bw = S(&ui, 84);
	frame(x, y, w, h, C_PANEL, C_LINE);
	wt_mono(ui.cv, VX(&ui, x + S(&ui, 14)), VY(&ui, y + (h - S(&ui, 16)) / 2), GET_CLAUDE, (int)strlen(GET_CLAUDE), ui.s, C_TEXT, w - bw - S(&ui, 28));
	ui.nid = 770;
	if (vui_button(&ui, R(x + w - bw - S(&ui, 7), y + S(&ui, 7), bw, h - S(&ui, 14)), copied ? "Copied" : "Copy", 1, 1)) { vwin_clip_set(win, GET_CLAUDE); copied = 1; vwin_redraw(win); }
	y += h + S(&ui, 18);
	y += para(x, y, w, "2.  Type claude in Terminal and sign in.", px, C_TEXT, VK_REGULAR, 1) + gap;
	para(x, y, w, "3.  Come back here. Workshop sees it by itself.", px, C_TEXT, VK_REGULAR, 1);
}

static void chat(struct vui_rect a, int x, int w)
{
	struct wclaude *c = who();
	char b[300];
	int h = S(&ui, 20), n = c->nchat;
	if (!n) { empty(a, x, w); c->off = c->away = 0; if (!c->busy) return; }
	for (int i = 0; i < n; i++) h += gap(c, i) + height(c, i, w);
	const char *now = busy_words(c, b, sizeof b);
	if (now[0]) h += S(&ui, 34);
	h += S(&ui, 20);
	if (!c->away && ui.scroll >= 0) c->off = h > a.h ? h - a.h : 0;
	under = -1;
	vui_scroll_begin(&ui, a, h, &c->off);
	c->away = c->off < h - a.h;
	int y = a.y + S(&ui, 20);
	for (int i = 0; i < n; i++) {
		y += gap(c, i);
		int eh = height(c, i, w), on = VY(&ui, y) < ui.cv->h && VY(&ui, y) + eh > 0;
		if (on || (i == mark_i && mark_held)) entry(c, i, x, y, w, 1);
		y += eh;
	}
	if (now[0]) txt(x, y + S(&ui, 12), S(&ui, 20), now, 13, C_LIGHT, VK_REGULAR, w);
	/* A press on a text and not on a button in it begins to mark it. */
	if (ui.press && ui.active < 0 && vui_over(&ui, a)) {
		mark_i = under;
		mark_held = under >= 0;
		if (under >= 0) {
			const struct wtext *t = &((struct laid *)c->chat[under]->look)->t;
			long long now_ms = vwin_picture_ms();
			mark_a = mark_b = wt_at(t, ui.font, ui.mx - under_x, ui.my - ui.shy - under_y);
			if (now_ms - press_ms < 350) { wt_word(t, mark_a, &mark_a, &mark_b); mark_held = 0; }
			press_ms = now_ms;
		}
		vwin_redraw(win);
	}
	if (!ui.down) mark_held = 0;
	vui_scroll_end(&ui);
	if (h > a.h) {
		int th = (int)((long long)a.h * a.h / h), ty = (int)((long long)c->off * a.h / h);
		if (th < S(&ui, 24)) th = S(&ui, 24);
		if (ty > a.h - th) ty = a.h - th;
		fill(ui.cv->w - S(&ui, 8), a.y + ty + S(&ui, 2), S(&ui, 4), th - S(&ui, 4), S(&ui, 2), C_OFF);
	}
	if (c->off < h - a.h - S(&ui, 60)) {                             /* back to the end */
		int waits = !at && team_waits(), bw = S(&ui, waits ? 124 : 100), bh = S(&ui, 32);
		ui.nid = 700;
		if (vui_button(&ui, R(x + (w - bw) / 2, a.y + a.h - bh - S(&ui, 8), bw, bh), waits ? "Waits for you" : "To the end", waits, 1)) { c->away = 0; vwin_redraw(win); }
	}
}

/* ---- the box to write in --------------------------------------------------------------------------------------------------- */

static int with(void) { return at ? 0 : npics; }          /* pictures go to the manager: they wait while another chat is open */
static void drop_pictures(void)
{
	for (int i = 0; i < npics; i++) { free(pics[i].png); vk_image_free(thumbs[i]); }
	npics = 0;
}
static void send(void)
{
	struct wedit *e = writing();
	int some = 0;
	for (int i = 0; i < e->n; i++) if (e->s[i] != ' ' && e->s[i] != '\n') some = 1;
	if ((!some && !with()) || team.closing || team.no_claude) return;
	if (some && team_command_len(e->s)) {
		int known = team_command(e->s) != NULL;
		if (at && known) { hint = NULL; menu_shut = 0; vwin_redraw(win); return; }      /* (the list says why) */
		if (!at && !known && (!odd || strcmp(odd, e->s))) { free(odd); odd = strdup(e->s); menu_shut = 0; vwin_redraw(win); return; }
	}
	free(odd);
	odd = NULL;
	team_say(who(), e->s ? e->s : "", pics, with());
	we_free(e);
	if (!at) drop_pictures();
	who()->away = 0;
	hint = NULL;
	mark_i = -1;
	vwin_redraw(win);
}
static int can_stop(void) { return !at && who()->busy && !who()->ending; }

static int box_h(int w)
{
	struct wedit *e = writing();
	const char *s = e->s ? e->s : "";
	we_lay(e, ui.font, team_command(s) ? -team_command_len(s) : 0, S(&ui, 15), w - S(&ui, 14 + 14 + 40), ui.s);
	int most = S(&ui, 15) * 150 / 100 * (win->h > S(&ui, 600) ? 9 : 4), h = e->t.h;
	return (h > most ? most : h) + S(&ui, 22) + (with() ? S(&ui, 62) : 0);
}
static void draw_box(int x, int y, int w, int h)
{
	struct wedit *e = writing();
	int p = S(&ui, 14), tw = e->t.w, has = e->n || with();
	frame(x, y, w, h, C_FIELD, C_BORDER);
	ui.nid = 800;
	if (with()) {
		for (int i = 0; i < npics; i++) {
			int s = S(&ui, 50), px = x + p + i * S(&ui, 60), py = y + S(&ui, 10);
			if (px + s > x + w - p) break;
			struct vk_image *m = thumbs[i];
			fill(px, py, s, s, S(&ui, 6), C_TILE);
			if (m) vk_image_draw(ui.cv, m, px + (s - m->w) / 2, py + (s - m->h) / 2);
			struct vui_rect r = R(px + s - S(&ui, 16), py - S(&ui, 4), S(&ui, 20), S(&ui, 20));
			vk_circle(ui.cv, (float)(r.x + r.w / 2), (float)(r.y + r.h / 2), (float)S(&ui, 9), C_HOVER);
			if (vui_icon(&ui, r, VK_ICON_CLOSE, 1)) {
				free(pics[i].png); vk_image_free(m);
				npics--;
				memmove(pics + i, pics + i + 1, (size_t)(npics - i) * sizeof *pics);
				memmove(thumbs + i, thumbs + i + 1, (size_t)(npics - i) * sizeof *thumbs);
				vwin_redraw(win);
				break;
			}
		}
		y += S(&ui, 62); h -= S(&ui, 62);
	}
	struct vui_rect a = R(x + p, y + S(&ui, 11), tw + S(&ui, 4), h - S(&ui, 22));
	int cx, cy, ch;
	wt_where(&e->t, ui.font, e->at, &cx, &cy, &ch);
	if (box_moved) {                                                 /* the caret stays in sight */
		if (cy < box_off) box_off = cy;
		if (cy + ch > box_off + a.h) box_off = cy + ch - a.h;
		box_moved = 0;
	}
	vui_scroll_begin(&ui, a, e->t.h, &box_off);
	if (!e->n) {
		char b[120];
		if (hint) snprintf(b, sizeof b, "%s", hint);
		else if (at) snprintf(b, sizeof b, "Write to %s", who()->name);
		else snprintf(b, sizeof b, "Write to the manager");
		txt(a.x, a.y, S(&ui, 15) * 150 / 100, b, 15, C_OFF, VK_REGULAR, tw);
	}
	wt_draw(&e->t, ui.cv, ui.font, VX(&ui, a.x), VY(&ui, a.y), C_TEXT, e->at < e->from ? e->at : e->from, e->at < e->from ? e->from : e->at);
	if (win->kbd && !modal && vui_caret_on(e->touched)) fill(a.x + (cx > tw ? tw : cx), a.y + cy + S(&ui, 2), S(&ui, 1) + 1, ch - S(&ui, 4), 0, C_TEXT);
	int here = wt_at(&e->t, ui.font, ui.mx - a.x, ui.my - ui.shy - a.y);
	if (ui.press && vui_over(&ui, a)) {
		long long now = vwin_picture_ms();
		int twice = now - press_ms < 350;
		press_ms = now;
		if (!(win->mods & VW_SHIFT)) e->from = here;
		e->at = here;
		if (twice) wt_word(&e->t, here, &e->from, &e->at);
		e->touched = now; e->typing = 0; e->want_x = -1;
		box_held = !twice;
		mark_i = -1;
	} else if (box_held && ui.down && e->at != here) { e->at = here; e->touched = vwin_picture_ms(); }
	if (!ui.down) box_held = 0;
	vui_scroll_end(&ui);
	vwin_wake_sooner(win, vui_caret_next(e->touched));

	int stop = can_stop() && !has, bs = S(&ui, 32), bx = x + w - bs - S(&ui, 8), by = y + h - bs - S(&ui, 6);
	ui.nid = 850;
	if (vui_button(&ui, R(bx, by, bs, bs), "", stop || !has ? 0 : 1, stop || (has && !team.closing && !team.no_claude))) {
		if (stop) team_interrupt(); else send();
		vwin_redraw(win);
	}
	if (stop) fill(bx + S(&ui, 11), by + S(&ui, 11), S(&ui, 10), S(&ui, 10), S(&ui, 2), C_TEXT);
	else {                                                           /* an arrow up */
		float mx = (float)bx + (float)bs / 2, t = (float)(by + S(&ui, 10)), l = (float)(by + bs - S(&ui, 10)), k = (float)S(&ui, 5), th = 1.8f * (float)ui.s;
		uint32_t col = has ? C_TEXT : C_OFF;
		vk_line(ui.cv, mx, t, mx, l, th, col);
		vk_line(ui.cv, mx, t, mx - k, t + k, th, col);
		vk_line(ui.cv, mx, t, mx + k, t + k, th, col);
	}
}

/* ---- the list of commands, over the box while one is being written ----------------------------------------------------------- */

enum { MENU_ROWS = 7 };

/* The command that is being written and has no space after it yet: its letters. NULL: something else is written, or nothing. */
static const char *begun(void)
{
	const struct wedit *e = writing();
	return e->n && e->s[0] == '/' && !menu_shut && !team.no_claude && !team.closing && (!e->s[1] || team_command_len(e->s) == e->n) ? e->s + 1 : NULL;
}
static int fits(const struct wcommand *k, const char *t)     /* 0: no. The user's own and the main ones are there from the start */
{
	size_t n = strlen(t);
	char also[104];
	snprintf(also, sizeof also, " %s", t);
	return !n ? k->own : !strncasecmp(k->name, t, n) || strstr(k->also, also) != NULL;
}
static int menu_rows(void)
{
	const char *t = begun();
	int n = 0;
	for (int i = 0; t && !at && i < team.ncommands; i++) n += fits(&team.commands[i], t);
	return n;
}
static const struct wcommand *menu_row(int row)
{
	const char *t = begun();
	for (int i = 0; t && !at && i < team.ncommands; i++) if (fits(&team.commands[i], t) && !row--) return &team.commands[i];
	return NULL;
}
static void menu_start(void)                     /* something else is written: what is written in full is lit, else the first row */
{
	const struct wcommand *k = begun() ? team_command(writing()->s) : NULL;
	menu_at = menu_off = 0;
	for (int i = menu_rows(); k && i--; ) if (menu_row(i) == k) menu_at = i;
}
/* One line in place of the list: a command with something after it, one that nobody knows, one in a worker's chat. "": nothing to say. */
static const char *menu_line(char *b, size_t n)
{
	const struct wedit *e = writing();
	const struct wcommand *k = e->n ? team_command(e->s) : NULL;
	int len = e->n && !menu_shut && !team.no_claude && !team.closing ? team_command_len(e->s) : 0;
	b[0] = 0;
	if (!len) return b;
	if (at && k) snprintf(b, n, "Commands are for the manager. A worker shortens its conversation by itself.");
	else if (!at && k) snprintf(b, n, "%s", k->about);
	else if (!at && odd && !strcmp(odd, e->s)) snprintf(b, n, "There is no command %.*s. Press Enter again to send it as a message.", len > 40 ? 40 : len, e->s);
	else if (!at && len == e->n) snprintf(b, n, "There is no command that begins so.");
	return b;
}
static struct vui_rect menu_rect(int x, int bottom, int w)
{
	char b[300];
	int n = menu_rows(), p = S(&ui, 6), h = (n > MENU_ROWS ? MENU_ROWS : n) * S(&ui, VUI_MENU_ROW) + 2 * p;
	if (!n && !menu_line(b, sizeof b)[0]) return R(0, 0, 0, 0);
	if (!n) h = S(&ui, VUI_MENU_ROW) + 2 * p;
	return R(x, bottom - h - S(&ui, 6), w, h);
}
/* Writes the command of a row into the box; with run it is sent, unless it needs more words. */
static void take(const struct wcommand *k, int run)
{
	struct wedit *e = writing();
	char *t = NULL;
	int more = k->hint[0] == '<';
	if (asprintf(&t, "/%s%s", k->name, run && !more ? "" : " ") < 0) return;
	we_set(e, t);
	free(t);
	e->touched = vwin_now_ms();
	box_moved = 1;
	menu_at = menu_off = 0;
	if (run && !more) send();
	vwin_redraw(win);
}
static void menu(struct vui_rect r)
{
	int n = menu_rows(), rh = S(&ui, VUI_MENU_ROW), p = S(&ui, 6), i = 0;
	const char *t = n ? begun() : NULL;
	char b[300];
	vui_popup(&ui, r);
	if (!n) { txt(r.x + S(&ui, 18), r.y + p, rh, menu_line(b, sizeof b), 13, C_TEXT2, VK_REGULAR, r.w - S(&ui, 36)); return; }
	if (menu_at >= n) menu_at = n - 1;
	if (menu_at < 0) menu_at = 0;
	if (box_moved) {                                                 /* (a key: the lit row stays in sight) */
		if (menu_at * rh < menu_off) menu_off = menu_at * rh;
		if ((menu_at + 1) * rh > menu_off + r.h - 2 * p) menu_off = (menu_at + 1) * rh - (r.h - 2 * p);
	}
	const struct wcommand *press = NULL;
	vui_scroll_begin(&ui, R(r.x, r.y + p, r.w, r.h - 2 * p), n * rh, &menu_off);
	for (int c = 0; c < team.ncommands; c++) {
		const struct wcommand *k = &team.commands[c];
		if (!fits(k, t)) continue;
		int y = r.y + p + i * rh, x = r.x + S(&ui, 18), in = r.w - S(&ui, 36);
		ui.nid = 9300 + i;
		if (vui_row(&ui, R(r.x + p, y, r.w - 2 * p, rh), i == menu_at, (float)S(&ui, 8))) press = k;
		snprintf(b, sizeof b, "/%s", k->name);
		int nw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 14), b), most = in / 2;
		if (nw > most) nw = most;
		txt(x, y, rh, b, 14, C_LIGHT, VK_SEMIBOLD, nw + 1);
		int left = x + (nw + S(&ui, 14) > S(&ui, 150) ? nw + S(&ui, 14) : S(&ui, 150));
		txt(left, y, rh, k->about, 13, C_TEXT2, VK_REGULAR, x + in - left);
		i++;
	}
	vui_scroll_end(&ui);
	if (press) take(press, 1);
}

static void paste(void)
{
	size_t n = 0;
	unsigned char *png = vwin_clip_has_png(win) ? vwin_clip_png(win, 5u << 20, &n) : NULL;
	if (png && n <= 5u << 20 && npics < 8 && !at) {
		struct vk_image *im = vk_png_decode_big(png, n, NULL, 0), *small = NULL;
		if (im) {
			int side = S(&ui, 50), w = im->w > im->h ? side : im->w * side / im->h, h = im->w > im->h ? im->h * side / im->w : side;
			small = vk_image_scaled(im, w > 0 ? w : 1, h > 0 ? h : 1);
			vk_image_free(im);
			struct wpicture *p = vk_grow(pics, &pics_cap, npics + 1, sizeof *p);
			struct vk_image **t = vk_grow(thumbs, &thumbs_cap, npics + 1, sizeof *t);
			if (p) pics = p;
			if (t) thumbs = t;
			if (p && t && small) { pics[npics] = (struct wpicture){ png, n }; thumbs[npics++] = small; return; }
			vk_image_free(small);
		}
	}
	int was_png = png != NULL;
	free(png);
	if (was_png) { hint = at ? "Pictures go to the manager" : npics >= 8 ? "8 pictures at a time" : "This picture is too big"; return; }
	char *t = vwin_clip_get(win);
	if (t && t[0]) we_put(writing(), t);
	free(t);
	writing()->touched = vwin_now_ms();
	box_moved = 1;
}

/* ---- the column ------------------------------------------------------------------------------------------------------------ */

static void open_chat(int i)
{
	menu_at = menu_off = menu_shut = 0;
	if (i != at) { at = i; mark_i = -1; hint = NULL; box_off = 0; box_moved = 1; }
	team.job->who[at]->away = 0;
	vwin_redraw(win);
}

static const char *state_words(const struct wclaude *c, uint32_t *col, char *b, size_t n)
{
	*col = C_TEXT2;
	if (c->cut) return "paused";
	switch (c->state) {
	case WM_QUEUED: return "waits";
	case WM_WAITING: *col = AMBER; return "asks";
	case WM_DONE: case WM_REMOVED: *col = C_LIGHT; return "done";
	case WM_PROBLEM: *col = TROUBLE; return "problem";
	case WM_STOPPED: return "stopped";
	}
	if (c->percent < 0) return "working";
	snprintf(b, n, "%d%%", c->percent);
	*col = C_TEXT;
	return b;
}
static void bar(int x, int y, int w, const struct wclaude *c)
{
	int done = c->state == WM_DONE || c->state == WM_REMOVED, pc = done ? 100 : c->percent < 0 ? 0 : c->percent, h = S(&ui, 3);
	fill(x, y, w, h, h / 2, C_HOVER);
	if (pc) fill(x, y, w * pc / 100 < h ? h : w * pc / 100, h, h / 2, c->state == WM_PROBLEM ? C_DANGER : c->cut || c->state == WM_STOPPED ? C_OFF : C_LIGHT);
}

static void load_past(void) { team_past_free(past, npast); past = NULL; npast = team_past(&past); }
static void leave(int what, const char *id)                      /* to another job; asks first if somebody is at work */
{
	if (team.closing) return;
	snprintf(go_job, sizeof go_job, "%s", id ? id : "");
	if (team_busy()) { modal = what; vwin_redraw(win); return; }
	if (what == M_NEW) team_new_job(); else team_switch(go_job);
	vwin_redraw(win);
}

static void column(int bottom)
{
	struct wjob *j = team.job;
	int w = S(&ui, LOOK_SIDEBAR), x = S(&ui, 10), rw = w - 2 * x, in = S(&ui, 12), y = S(&ui, VUI_SIDE_TOP + 2), foot = S(&ui, 2 * VUI_SIDE_STEP + 14);
	struct wclaude *m = j->who[0];
	char b[300];
	uint32_t col = C_TEXT2;
	vui_side(&ui, bottom);
	ui.nid = 300;
	const char *now = busy_words(m, b, sizeof b);
	if (team_waits()) { now = "Waits for you"; col = AMBER; }
	else if (m->cut && !m->busy) now = "Paused";
	else if (!now[0]) now = team_busy() ? "Waits for the team" : "Ready";
	if (vui_row(&ui, R(x, y, rw, S(&ui, 50)), !at, (float)S(&ui, LOOK_INSET))) open_chat(0);
	txt(x + in, y + S(&ui, 6), S(&ui, 20), "Manager", 14, C_TEXT, VK_SEMIBOLD, rw - 2 * in);
	txt(x + in, y + S(&ui, 26), S(&ui, 17), now, 12, col, VK_REGULAR, rw - 2 * in);
	y += S(&ui, 60);

	if (j->n > 1) {
		int rh = S(&ui, 60), step = rh + S(&ui, 2);
		vui_side_title(&ui, y, "Team");
		y += S(&ui, VUI_SIDE_TITLE);
		struct vui_rect a = R(0, y, w, bottom - foot - y);
		if (a.h > 0) {
			vui_scroll_begin(&ui, a, step * (j->n - 1), &side_off);
			for (int i = 1; i < j->n; i++, y += step) {
				struct wclaude *c = j->who[i];
				ui.nid = 400 + i;
				if (VY(&ui, y) >= ui.cv->h || VY(&ui, y) + rh <= 0) continue;
				if (vui_row(&ui, R(x, y, rw, rh), at == i, (float)S(&ui, LOOK_INSET))) open_chat(i);
				const char *s = state_words(c, &col, b, sizeof b);
				int sw = txt_right(x + rw - in, y + S(&ui, 7), S(&ui, 20), s, 12, col, VK_REGULAR);
				txt(x + in, y + S(&ui, 7), S(&ui, 20), c->name, 14, C_TEXT, VK_SEMIBOLD, rw - 2 * in - sw - S(&ui, 8));
				txt(x + in, y + S(&ui, 27), S(&ui, 17), c->task, 12, C_TEXT2, VK_REGULAR, rw - 2 * in);
				bar(x + in, y + S(&ui, 50), rw - 2 * in, c);
			}
			vui_scroll_end(&ui);
		}
	}
	y = bottom - foot + S(&ui, 6);
	fill(0, y - S(&ui, 6), w, 1, 0, C_LINE);
	ui.nid = 330;
	if (vui_side_row(&ui, y, VK_ICON_PLUS, "New job", NULL, 0)) leave(M_NEW, NULL);
	if (vui_side_row(&ui, y + S(&ui, VUI_SIDE_STEP), VK_ICON_CLOCK, "Past jobs", NULL, jobs_open)) { jobs_open = !jobs_open; jobs_off = 0; if (jobs_open) load_past(); vwin_redraw(win); }
}

static void ask_delete(const struct wpast *j)
{
	snprintf(go_job, sizeof go_job, "%s", j->id);
	free(go_title);
	free(stays_in);
	go_title = strdup(j->title);
	stays = team_stays(j->id, &stays_in);
	modal = M_DELETE;
	vwin_redraw(win);
}

static void jobs_popup(int bottom, int press)
{
	int n = npast > 9 ? 9 : npast, rh = S(&ui, VUI_MENU_ROW), p = S(&ui, 6), w = S(&ui, 340);
	if (w > win->w - S(&ui, 24)) w = win->w - S(&ui, 24);
	struct vui_rect r = R(S(&ui, 12), bottom - S(&ui, 54) - (n ? n : 1) * rh - 2 * p, w, (n ? n : 1) * rh + 2 * p);
	vui_popup(&ui, r);
	if (press && !vui_over(&ui, r) && !vui_over(&ui, vui_side_rect(&ui, bottom - S(&ui, 48)))) { jobs_open = 0; vwin_redraw(win); }
	if (!npast) { txt(r.x + S(&ui, 18), r.y + p, rh, "No past jobs yet", 14, C_TEXT2, VK_REGULAR, w); return; }
	vui_scroll_begin(&ui, R(r.x, r.y + p, w, n * rh), npast * rh, &jobs_off);
	for (int i = 0; i < npast; i++) {
		ui.nid = 9100 + 2 * i;
		int mine = !strcmp(past[i].id, team.job->id), bin = S(&ui, 30);
		if (vui_icon(&ui, R(r.x + w - p - bin, r.y + p + i * rh + S(&ui, 2), bin, rh - S(&ui, 4)), VK_ICON_TRASH, !team.closing)) { ask_delete(&past[i]); break; }
		if (vui_popup_row(&ui, R(r.x + p, r.y + p + i * rh, w - 2 * p - bin - S(&ui, 4), rh), VK_ICON_NONE, past[i].title, mine, 1)) { jobs_open = 0; if (!mine) leave(M_SWITCH, past[i].id); vwin_redraw(win); break; }
	}
	vui_scroll_end(&ui);
}

/* ---- the rest ---------------------------------------------------------------------------------------------------------------- */

static void top_strip(void)
{
	int w = win->w, h = S(&ui, LOOK_TOP), x = S(&ui, LOOK_SIDEBAR + 20), right = w - S(&ui, 18), n = 0, done = 0;
	char b[80];
	vui_header(&ui, "Workshop", 0);
	if (team.usage.known) {
		int week = team.usage.week, five = team.usage.five, high = week >= 90 || five >= 90 || team.usage.full;
		snprintf(b, sizeof b, w > S(&ui, 760) ? "Plan used: 5 hours %d%% \xc2\xb7 week %d%%" : "5 h %d%% \xc2\xb7 week %d%%", five, week);
		right -= txt_right(right, 0, h, b, 12, high ? AMBER : C_TEXT2, VK_REGULAR) + S(&ui, 20);
	}
	for (int i = 1; i < team.job->n; i++) { n++; done += team.job->who[i]->state == WM_DONE || team.job->who[i]->state == WM_REMOVED; }
	if (n) {
		snprintf(b, sizeof b, "%d of %d done", done, n);
		int bw = vk_text_width(ui.font, VK_REGULAR, S(&ui, 12), b), tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 14), team.job->title);
		if (tw > right - x - bw - S(&ui, 14)) tw = right - x - bw - S(&ui, 14);
		if (tw < S(&ui, 40)) tw = 0;
		if (tw) txt(x, 0, h, team.job->title, 14, C_TEXT, VK_SEMIBOLD, tw + 1);
		txt(x + tw + (tw ? S(&ui, 14) : 0), 0, h, b, 12, C_TEXT2, VK_REGULAR, right - x - tw);
	} else if (team.job->who[0]->nchat) txt(x, 0, h, team.job->title, 14, C_TEXT, VK_SEMIBOLD, right - x);
}

static int worker_top(int x, int y, int w, int draw)             /* over a worker's chat */
{
	const struct wclaude *c = who();
	int y0 = y;
	char b[300];
	uint32_t col;
	y += S(&ui, 14);
	if (draw) {
		const char *now = state_words(c, &col, b, sizeof b);
		int sw = txt_right(x + w, y, S(&ui, 26), now, 14, col, VK_SEMIBOLD);
		int nw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 18), c->name), most = w - sw - S(&ui, 200);
		if (nw > most) nw = most;
		txt(x, y, S(&ui, 26), c->name, 18, C_TEXT, VK_SEMIBOLD, nw + 1);
		snprintf(b, sizeof b, "%s \xc2\xb7 %s", model_words(c->small), c->edits ? "changes code" : "only looks");
		txt(x + nw + S(&ui, 12), y + S(&ui, 2), S(&ui, 26), b, 12, C_TEXT2, VK_REGULAR, w - nw - sw - S(&ui, 24));
	}
	y += S(&ui, 30);
	y += para(x, y, w, c->task, S(&ui, 14), C_TEXT2, VK_REGULAR, draw) + S(&ui, 10);
	if (draw) bar(x, y, w, c);
	y += S(&ui, 3);
	if (c->now[0]) { y += S(&ui, 6); if (draw) txt(x, y, S(&ui, 20), c->now, 13, C_TEXT2, VK_REGULAR, w); y += S(&ui, 20); }
	y += S(&ui, 12);
	if (draw) fill(S(&ui, LOOK_SIDEBAR) + 1, y - 1, win->w, 1, 0, C_LINE);
	return y - y0;
}

/* Over the box: the plan is used up, some were interrupted, or a conversation is long and was left alone for so long that it is paid
   for in full once more. */
static int notice(int x, int y, int w, int draw)
{
	int cut = team_cut(), full = team.usage.full, out = team.signed_out && !full;
	long tokens = full || out || team.job->who[0]->busy || (!cut && at) ? 0 : team_long();
	int h = S(&ui, out ? 66 : 48), bw = S(&ui, 126);
	if ((!cut && !tokens) || (!full && team.job->who[0]->busy) || team.closing) return 0;
	char b[200], t[40];
	if (tokens) {
		snprintf(b, sizeof b, cut ? "Paused for about an hour or more, with a long conversation (%ldk tokens). Shortened first, every step uses less of your plan."
		                          : "This conversation is long (%ldk tokens) and about an hour old or more. Shortened first, every step uses less of your plan.", (tokens + 500) / 1000);
		h = para(0, 0, w - (cut ? 2 : 1) * (bw + S(&ui, 8)) - S(&ui, 28), b, S(&ui, 14), 0, VK_REGULAR, 0) + S(&ui, 24);
		if (h < S(&ui, 52)) h = S(&ui, 52);
	}
	if (!draw) return h + S(&ui, 8);
	if (tokens) { }
	else if (full && team.go_on_at) snprintf(b, sizeof b, "Everybody carries on at %s.", clock_words(team.go_on_at, t, sizeof t));
	else if (full && team.usage.full_until) snprintf(b, sizeof b, "Your Claude plan is used up until %s.", clock_words(team.usage.full_until, t, sizeof t));
	else if (full) snprintf(b, sizeof b, "Your Claude plan is used up.");
	else if (out) snprintf(b, sizeof b, "Claude Code is not signed in. Open Terminal, type claude and sign in. Then try again here.");
	else snprintf(b, sizeof b, cut == 1 ? "One was interrupted." : "%d were interrupted.", cut);
	frame(x, y, w, h, C_PANEL, C_LINE);
	ui.nid = 750;
	int later = full && team.usage.full_until && !team.go_on_at, used = bw + S(&ui, 8);
	if (tokens) {
		if (vui_button(&ui, R(x + w - used, y + (h - S(&ui, 36)) / 2, bw, S(&ui, 36)), "Shorten", 1, 1)) { team_shorten(); vwin_redraw(win); }
		if (cut) used += bw + S(&ui, 8);
		if (cut && vui_button(&ui, R(x + w - used, y + (h - S(&ui, 36)) / 2, bw, S(&ui, 36)), "Carry on", 0, 1)) { team_go_on(); vwin_redraw(win); }
	} else if (vui_button(&ui, R(x + w - used, y + S(&ui, 8), bw, h - S(&ui, 16)), full ? "Try now" : out ? "Try again" : "Carry on", later ? 0 : 1, 1)) { team_go_on(); vwin_redraw(win); }
	if (later) {
		used += bw + S(&ui, 8);
		if (vui_button(&ui, R(x + w - used, y + S(&ui, 8), bw, h - S(&ui, 16)), "Continue then", 1, 1)) { team_go_on_later(); vwin_redraw(win); }
	}
	if (out || tokens) {
		int pw = w - used - S(&ui, 28), ph = para(0, 0, pw, b, S(&ui, 14), C_TEXT, VK_REGULAR, 0);
		para(x + S(&ui, 16), y + (h - ph) / 2, pw, b, S(&ui, 14), C_TEXT, VK_REGULAR, 1);
	}
	else txt(x + S(&ui, 16), y, h, b, 14, C_TEXT, VK_REGULAR, w - used - S(&ui, 24));
	return h + S(&ui, 8);
}

static void question(void)
{
	int n = team_busy(), cl = modal == M_CLOSE, del = modal == M_DELETE;
	char text[900], more[400] = "";
	const char *title = cl ? "Close and pause the team?" : del ? "Delete this job?" : "Pause this job?";
	if (del) {
		const char *home = getenv("HOME"), *f = stays_in ? stays_in : "";
		size_t hl = home ? strlen(home) : 0;
		int tilde = hl && !strncmp(f, home, hl) && f[hl] == '/';
		if (stays) snprintf(more, sizeof more, " %s work that is nowhere else, so %s: %s%s", stays == 1 ? "One folder of its team has" : "Some folders of its team have", stays == 1 ? "it stays" : "they stay", tilde ? "~" : "", f + (tilde ? hl : 0));
		snprintf(text, sizeof text, "\"%.120s\" and everything said in it are deleted for good.%s%s", go_title ? go_title : "", n && !strcmp(go_job, team.job->id) ? " Its Claudes stop." : "", more);
	} else if (!n) snprintf(text, sizeof text, "Nobody is working any more.");
	else snprintf(text, sizeof text, "%s still working. %s now and carr%s on where %s stopped when you open %s again.", n == 1 ? "One Claude is" : "Several Claudes are",
	              n == 1 ? "It stops" : "They stop", n == 1 ? "ies" : "y", n == 1 ? "it" : "they", cl ? "Workshop" : "this job");
	vk_rrect(ui.cv, 0, 0, (float)win->w, (float)win->h, 0, VK_RGBA(0x000000, 150));
	int p = S(&ui, 24), w = S(&ui, 420), bh = S(&ui, 38), bw = S(&ui, 130);
	if (w > win->w - S(&ui, 32)) w = win->w - S(&ui, 32);
	int th = para(0, 0, w - 2 * p, text, S(&ui, 14), 0, VK_REGULAR, 0), h = 2 * p + S(&ui, 34) + th + S(&ui, 22) + bh;
	struct vui_rect r = R((win->w - w) / 2, (win->h - h) / 2, w, h);
	vui_popup(&ui, r);
	txt(r.x + p, r.y + p - S(&ui, 2), S(&ui, 26), title, 18, C_TEXT, VK_SEMIBOLD, w - 2 * p);
	para(r.x + p, r.y + p + S(&ui, 34), w - 2 * p, text, S(&ui, 14), C_TEXT2, VK_REGULAR, 1);
	int by = r.y + h - p - bh, right = r.x + w - p - bw;
	ui.nid = 9000;
	int yes = vui_button(&ui, R(right, by, bw, bh), cl ? "Close" : del ? "Delete" : "Pause", del ? 2 : 1, 1), no = vui_button(&ui, R(right - bw - S(&ui, 8), by, bw, bh), cl ? "Keep working" : "Cancel", 0, 1);
	int what = modal;
	if (yes || no) { modal = M_NONE; vwin_redraw(win); }
	if (!yes) return;
	if (what == M_CLOSE) { quitting = 1; team_close(); if (team.closing == 2) vwin_quit(win); }
	else if (what == M_NEW) team_new_job();
	else if (what == M_DELETE) { if (!strcmp(go_job, team.job->id)) jobs_open = 0; team_delete(go_job); load_past(); }
	else team_switch(go_job);
}

static void draw(struct vwin *v, struct vk_canvas *c)
{
	static char job[32];
	vui_begin(&ui, c);
	vk_fill(c, C_BG);
	if (strcmp(job, team.job->id)) { snprintf(job, sizeof job, "%s", team.job->id); at = 0; mark_i = -1; side_off = 0; hint = NULL; drop_boxes(1); }
	/* While something lies over the page, the page is only looked at. */
	int left = S(&ui, LOOK_SIDEBAR) + 1, room = v->w - left, side = S(&ui, room < S(&ui, 560) ? 16 : 28), w = room - 2 * side;
	if (w > S(&ui, 780)) w = S(&ui, 780);
	int x = left + (room - w) / 2, top = S(&ui, LOOK_TOP), bh = box_h(w), by = v->h - bh - S(&ui, 14);
	struct vui_rect list = modal || jobs_open ? R(0, 0, 0, 0) : menu_rect(x, by, w);
	if (list.y < top && list.h) { list.h -= top - list.y; list.y = top; }
	int over = modal || jobs_open || (list.h && vui_over(&ui, list)), press = ui.press, click = ui.click, scroll = ui.scroll, mx = ui.mx, my = ui.my, active = ui.active;
	if (over) { ui.press = ui.click = ui.scroll = 0; ui.mx = ui.my = -1; }
	int moved = box_moved;
	top_strip();
	column(v->h);
	bh = box_h(w); by = v->h - bh - S(&ui, 14);                      /* (a click may just have opened another chat) */
	if (team.no_claude) { setup_page(R(left, top, room, v->h - top), 0); goto over_it; }
	if (at) top += worker_top(x, top, w, 1);
	int nh = notice(x, 0, w, 0);
	chat(R(left, top, room, by - nh - S(&ui, 8) - top), x, w);
	if (nh) notice(x, by - nh, w, 1);
	draw_box(x, by, w, bh);
over_it:
	if (team.closing) {
		vk_rrect(c, 0, 0, (float)c->w, (float)c->h, 0, VK_RGBA(0x000000, 130));
		int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 16), "Pausing the team");
		txt((v->w - tw) / 2, v->h / 2 - S(&ui, 14), S(&ui, 28), "Pausing the team", 16, C_TEXT, VK_SEMIBOLD, v->w);
	}
	if (over) {
		ui.press = press; ui.click = click; ui.scroll = scroll; ui.mx = mx; ui.my = my; ui.active = active;
		if (modal) question(); else if (jobs_open) jobs_popup(v->h, press);
	}
	if (list.h) { box_moved = moved; menu(list); box_moved = 0; }
	vui_end(&ui);
}

/* ---- what happens ------------------------------------------------------------------------------------------------------------ */

static void changed(void)
{
	static int waited = -1;
	int waits = team_waits() > 0;
	if (quitting && team.closing == 2) { vwin_quit(win); return; }
	if (waits != waited) { waited = waits; vwin_set_title(win, waits ? "Workshop waits for you" : "Workshop"); }
	vwin_redraw(win);
}
static void on_team(struct vwin *w, int fd, void *ud) { (void)w; (void)fd; (void)ud; team_poll(); }
static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	(void)w;
	if (what == VW_PTR_LEAVE) mark_held = box_held = 0;
	if (what == VW_PTR_DOWN && team.no_claude && win && team.job) { team_look(); vwin_redraw(w); }
	vui_pointer(&ui, what, x, y, button);
}
static void on_scroll(struct vwin *w, int x, int y, int dy) { (void)w; (void)x; (void)y; vui_scroll(&ui, dy); }
static void on_resized(struct vwin *w) { ui.s = w->scale; box_moved = 1; }
static void on_focus(struct vwin *w, int has)
{
	if (has) writing()->touched = vwin_now_ms();
	if (has && team.no_claude) team_look();                          /* (it was installed in Terminal meanwhile) */
	vwin_redraw(w);
}
static void on_timer(struct vwin *w) { vwin_redraw(w); }

static void copy_marked(void)
{
	const struct laid *l = mark_i >= 0 && mark_i < who()->nchat ? who()->chat[mark_i]->look : NULL;
	int a = mark_a < mark_b ? mark_a : mark_b, b = mark_a < mark_b ? mark_b : mark_a;
	if (!l || a >= b || b > l->t.n) return;
	char *t = strndup(l->t.s + a, (size_t)(b - a));
	if (t) vwin_clip_set(win, t);
	free(t);
}

static int on_close(struct vwin *w)
{
	if (quitting) return team.closing == 2;
	if (team_busy()) { jobs_open = 0; modal = M_CLOSE; vwin_redraw(w); return 0; }
	quitting = 1;
	team_close();
	vwin_redraw(w);
	return team.closing == 2;
}

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	struct wedit *e = writing();
	int ctrl = mods & VW_CTRL;
	char *copied = NULL;
	vwin_redraw(w);
	if (ctrl && code == KEY_W) { if (on_close(w)) vwin_quit(w); return; }
	if (modal) { if (code == KEY_ESC) modal = M_NONE; return; }
	if (jobs_open) { if (code == KEY_ESC) jobs_open = 0; return; }
	if (team.closing || team.no_claude) return;
	if (code == KEY_ESC) {
		if (e->n && e->s[0] == '/' && !menu_shut && (begun() || team_command_len(e->s))) menu_shut = 1;
		else if (mark_i >= 0) mark_i = -1;
		else if (hint) hint = NULL;
		else if (can_stop()) team_interrupt();
		return;
	}
	if (ctrl && code == KEY_N) { leave(M_NEW, NULL); return; }
	if (ctrl && code == KEY_V) { paste(); return; }
	if (ctrl && code == KEY_C && e->at == e->from) { copy_marked(); return; }
	if (code == KEY_PAGEUP || code == KEY_PAGEDOWN) {
		struct wclaude *c = who();
		c->off += (code == KEY_PAGEUP ? -1 : 1) * (w->h - S(&ui, 240));
		if (c->off < 0) c->off = 0;
		c->away = 1;                                             /* (the picture finds out if it is the end) */
		return;
	}
	int rows = menu_rows(), enter = (code == KEY_ENTER || code == KEY_KPENTER) && !(mods & VW_SHIFT);
	if (rows && (code == KEY_UP || code == KEY_DOWN)) { menu_at = (menu_at + (code == KEY_UP ? rows - 1 : 1)) % rows; box_moved = 1; return; }
	if (rows && (enter || code == KEY_TAB)) { take(menu_row(menu_at < rows ? menu_at : 0), enter); return; }
	if (enter) { send(); return; }
	int n0 = e->n;
	if (we_key(e, ui.font, code, ch, mods, &copied)) { box_moved = 1; mark_i = -1; }
	if (e->n != n0) { menu_shut = 0; menu_start(); if (e->n && e->s[0] == '/' && !at) team_ask_commands(); }
	if (copied) { vwin_clip_set(w, copied); free(copied); }
}

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus, .close = on_close };

/* Before the restart that comes with the update that brought Workshop, vapp starts it in the sandbox: it can only say so. */
static void locked_draw(struct vwin *v, struct vk_canvas *c)
{
	int top = S(&ui, LOOK_TOP);
	vui_begin(&ui, c);
	vk_fill(c, C_BG);
	txt(S(&ui, 82), 0, top, "Workshop", 15, C_TEXT, VK_SEMIBOLD, v->w);
	setup_page(R(0, top, v->w, v->h - top), 1);
	vui_top_row(&ui, R(0, 0, v->w, top));
	vui_end(&ui);
}
static void locked_resized(struct vwin *w) { ui.s = w->scale; }
static int locked(void)
{
	static const struct vwin_ops o = { .draw = locked_draw, .pointer = on_pointer, .resized = locked_resized };
	win = vwin_create("Workshop", "workshop", 560, 320, 420, 260, &o, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	vwin_page(win);
	vwin_run(win);
	vwin_destroy(win);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "mcp")) return workshop_mcp(argv[2], argv[3]);
	char self[4096];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0) return 1;
	self[n] = 0;
	signal(SIGPIPE, SIG_IGN);
	if (getuid()) return locked();
	if (team_open(self)) return 1;
	win = vwin_create("Workshop", "workshop", LOOK_WIDTH(720), 720, 620, 440, &ops, NULL);
	if (!win) { team_close(); team_free(); return 1; }
	vui_init(&ui, win);
	vwin_page(win);
	team.changed = changed;
	team.forget = forget;
	vwin_watch_fd(win, team.fd, on_team, NULL);
	changed();
	vwin_run(win);
	vwin_destroy(win);
	drop_boxes(0);
	free(box);
	drop_pictures();
	free(pics); free(thumbs); free(odd); free(go_title); free(stays_in);
	team_past_free(past, npast);
	team_free();
	return 0;
}
