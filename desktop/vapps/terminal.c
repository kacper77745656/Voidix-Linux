/* vterminal: Terminal, Voidix's terminal app on the desktop. Decisions, asked one at a time: in the home menu only (no
 * shortcut); runs as root, like the rescue terminal (kits, vx and mounting work), one of our own trusted apps; Ctrl+Shift+C copies
 * and Ctrl+Shift+V pastes (a right click pastes too), Ctrl+C keeps its terminal meaning; the Spleen font of the rescue terminal;
 * tabs along the top like a browser, with X on each and + for a new one; the window buttons in that row (the .app file says
 * "titlebar = app", so the compositor draws no strip of its own); tabs are just numbered ("Terminal 1", ...); closing a tab or
 * the window ends what runs in it at once, without asking; and it may run in the background (the kit puts it on
 * /etc/voidix/background), so a command keeps going while the window is hidden.
 *
 * The screen model is the rescue terminal's own (core/vterm/term.c, terminfo entry "voidix"), so programs behave the same in
 * both. Each tab is a shell (bash) on its own pseudo-terminal. The mouse: a drag over the text selects it (Ctrl+Shift+C copies
 * it), the wheel and Shift+PgUp/PgDn go back through the scroll-back, a drag on the free part of the tab row moves the
 * window, a double click there maximises or restores it, and the window's edges resize it.
 *
 *   vterminal [--cmd 'COMMAND']   (tests: the first tab runs COMMAND with sh -c instead of bash)
 */
#define _GNU_SOURCE
#include "vwin.h"
#include "look.h"
#include "font.h"
#include "term.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define MAX_TABS 32
#define SCROLLBACK 5000
#define PAD 6                                 /* logical px around the text */
#define ROW_H LOOK_TOP                              /* the tab row, logical */
#define TAB_W 180                             /* a tab's widest */
#define EDGE 5                                /* the edge that resizes the window, logical */

/* The rescue terminal's colours (core/vterm/render.c). */
#define BG LOOK_BG
#define FG LOOK_TEXT
static const uint32_t palette[16] = {
	0x2a2f3d, 0xf7768e, 0x9ece6a, 0xe0af68, 0x7aa2f7, 0xbb9af7, 0x7dcfff, 0xc0cadc,
	0x565f89, 0xff899d, 0xb9f27c, 0xffc777, 0x8db0ff, 0xc7a9ff, 0xa4daff, 0xe6eaf5,
};
#define C_ROW      LOOK_PANEL
#define C_TAB      LOOK_TILE                   /* an inactive tab under the pointer */
#define C_TABTXT   LOOK_MUTED
#define C_TXT      LOOK_TEXT
#define C_SEL      LOOK_SELECTED                   /* selected text's background */

#define COL_BTN_HOVER LOOK_BORDER                /* a tab's x, hovered */

struct tab {
	struct term t;
	int master;                               /* the pseudo-terminal (our end) */
	pid_t pid;                                /* its shell */
	int num;                                  /* "Terminal num" */
	char *out;                                /* what the programs in it have not taken yet (send) */
	size_t out_n;
	int gone;                                 /* the shell ended: the tab is closed at the next turn */
};

static struct tab *tabs[MAX_TABS];
static int ntabs, cur;
static struct vwin *win;
static const char *first_cmd;
static int cols = 80, rows = 24;              /* the text area in cells (every tab has the same size) */
static long long last_draw, draw_due;

/* selection: from (sx0, sy0) to (sx1, sy1), cells of the shown rows; on while `sel` */
static int sel, sx0, sy0, sx1, sy1;
/* the pointer's job while the left button is held */
enum { P_NONE, P_SELECT, P_TAB, P_CLOSE, P_PLUS, P_BTN };
static int pjob, pjob_arg, hover_kind = -1, hover_arg = -1;
static int press_x, press_y;                  /* where a press on the tab row was (dragged from: the window moves) */
static long long last_row_click;

static int S(int n) { return n * (win ? win->scale : 1); }
static uint32_t rgb(uint32_t c) { return 0xff000000u | c; }

/* ---- the tabs and their shells ------------------------------------------------------------------------------------------ */

/* As much as the terminal takes now; how many bytes. */
static size_t give(struct tab *tb, const char *s, size_t n)
{
	size_t done = 0;
	while (done < n) {
		ssize_t w = write(tb->master, s + done, n - done);
		if (w < 0 && errno == EINTR) continue;
		if (w < 0 && errno == EAGAIN) break;
		if (w <= 0) return n;                     /* (nobody is there any more: gone) */
		done += (size_t)w;
	}
	return done;
}

/* Keys and pasted text for the programs in a tab. What they do not take at once waits here, and the window goes on. (Until
   2026-12-27 the window itself waited: with a program that did not read, or that wrote as much as it read, for ever.) */
static void send(struct tab *tb, const char *s, size_t n)
{
	if (!tb->out_n) {
		size_t k = give(tb, s, n);
		s += k;
		n -= k;
	}
	if (!n) return;
	char *b = realloc(tb->out, tb->out_n + n);
	if (!b) return;
	memcpy(b + tb->out_n, s, n);
	tb->out = b;
	tb->out_n += n;
	vwin_watch_out(win, tb->master, 1);
}

static void send_rest(struct tab *tb)
{
	size_t k = give(tb, tb->out, tb->out_n);
	tb->out_n -= k;
	if (tb->out_n) { memmove(tb->out, tb->out + k, tb->out_n); return; }
	free(tb->out);
	tb->out = NULL;
	vwin_watch_out(win, tb->master, 0);
}

static void ask_redraw(void)
{
	/* at most one picture per 16 ms: a command that prints a lot (a kit build) would otherwise redraw for every read */
	long long now = vwin_now_ms();
	if (now - last_draw >= 16) { vwin_redraw(win); last_draw = now; draw_due = 0; }
	else if (!draw_due) { draw_due = last_draw + 16; vwin_wake_sooner(win, draw_due); }
}

static void on_pty(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)fd;
	struct tab *tb = ud;
	static char buf[65536];
	int news = 0;
	if (tb->out_n) send_rest(tb);
	for (int rounds = 0; rounds < 16; rounds++) {
		ssize_t n = read(tb->master, buf, sizeof buf);
		if (n > 0) {
			news = 1;
			term_write(&tb->t, buf, (size_t)n);
			if (tb->t.replylen) { send(tb, tb->t.reply, tb->t.replylen); tb->t.replylen = 0; }
			if (tabs[cur] == tb) sel = 0;
			continue;
		}
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && errno == EAGAIN) break;
		news = tb->gone = 1;                             /* EIO: the shell and everything on its terminal have ended */
		vwin_unwatch_fd(win, tb->master);
		vwin_wake_sooner(win, vwin_now_ms());
		break;
	}
	if (news && tabs[cur] == tb) ask_redraw();
}

static void set_size(struct tab *tb)
{
	struct winsize ws = { .ws_row = (unsigned short)rows, .ws_col = (unsigned short)cols,
	                      .ws_xpixel = (unsigned short)(cols * FONT_W), .ws_ypixel = (unsigned short)(rows * FONT_H) };
	ioctl(tb->master, TIOCSWINSZ, &ws);
}

static int lowest_free_number(void)
{
	for (int n = 1;; n++) {
		int used = 0;
		for (int i = 0; i < ntabs; i++) if (tabs[i]->num == n) used = 1;
		if (!used) return n;
	}
}

static int new_tab(const char *cmd)
{
	if (ntabs >= MAX_TABS) return -1;
	struct tab *tb = calloc(1, sizeof *tb);
	if (!tb || term_init(&tb->t, cols, rows, SCROLLBACK)) { free(tb); return -1; }
	tb->master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (tb->master < 0 || grantpt(tb->master) || unlockpt(tb->master)) goto fail;
	set_size(tb);
	const char *slave = ptsname(tb->master);
	if (!slave) goto fail;
	pid_t pid = fork();
	if (pid < 0) goto fail;
	if (pid == 0) {
		setsid();
		int s = open(slave, O_RDWR);
		if (s < 0) _exit(127);
		ioctl(s, TIOCSCTTY, 0);
		dup2(s, 0); dup2(s, 1); dup2(s, 2);
		if (s > 2) close(s);
		signal(SIGPIPE, SIG_DFL);
		signal(SIGCHLD, SIG_DFL);
		const char *home = getenv("HOME");
		if (!home || chdir(home)) { if (chdir("/")) {} }
		/* Programs that people install for themselves go to ~/.local/bin (Claude Code does). Last, so that none of them hides a system command. */
		char path[4096];
		const char *old = getenv("PATH");
		if (home && *home && snprintf(path, sizeof path, "%s:%s/.local/bin", old && *old ? old : "/usr/bin", home) < (int)sizeof path)
			setenv("PATH", path, 1);
		setenv("TERM", "voidix", 1);
		setenv("COLORTERM", "truecolor", 1);
		setenv("PS1", "\\[\\e[34m\\]\\h \\W \\$\\[\\e[0m\\] ", 1);     /* "voidix ~ #", as in the rescue terminal */
		if (cmd) execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		else execl("/usr/bin/bash", "bash", (char *)NULL);
		_exit(127);
	}
	tb->pid = pid;
	fcntl(tb->master, F_SETFL, O_NONBLOCK);
	tb->num = lowest_free_number();
	if (vwin_watch_fd(win, tb->master, on_pty, tb)) goto fail_kill;
	tabs[ntabs] = tb;
	cur = ntabs++;
	sel = 0;
	return 0;
fail_kill:
	kill(-pid, SIGHUP);
fail:
	if (tb->master >= 0) close(tb->master);
	term_free(&tb->t);
	free(tb);
	return -1;
}

/* Closing a tab ends what runs in it at once. The shell's whole session gets SIGHUP, as when a terminal
   is closed, and SIGKILL if it is still there a moment later. */
static void close_tab(int i)
{
	struct tab *tb = tabs[i];
	vwin_unwatch_fd(win, tb->master);
	if (!tb->gone) {
		kill(-tb->pid, SIGHUP);
		kill(-tb->pid, SIGCONT);
	}
	close(tb->master);
	int st;
	for (int k = 0; k < 20 && waitpid(tb->pid, &st, WNOHANG) == 0; k++) usleep(5000);
	if (waitpid(tb->pid, &st, WNOHANG) == 0) { kill(-tb->pid, SIGKILL); waitpid(tb->pid, &st, 0); }
	term_free(&tb->t);
	free(tb->out);
	free(tb);
	memmove(&tabs[i], &tabs[i + 1], sizeof tabs[0] * (size_t)(ntabs - i - 1));
	ntabs--;
	if (cur > i || cur >= ntabs) cur = cur > 0 ? cur - 1 : 0;
	sel = 0;
	if (ntabs) term_mark_all(&tabs[cur]->t);
	else vwin_quit(win);
	vwin_redraw(win);
}

/* ---- layout --------------------------------------------------------------------------------------------------------------- */

struct rect { int x, y, w, h; };
static int in(struct rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

static int tab_w(void)
{
	int avail = win->w - S(LOOK_DOTS_W) - S(12) - S(36);
	int w = ntabs ? avail / ntabs : S(TAB_W);
	if (w > S(TAB_W)) w = S(TAB_W);
	if (w < S(60)) w = S(60);
	return w;
}
static struct rect tab_rect(int i) { int w = tab_w(); return (struct rect){ S(LOOK_DOTS_W) + i * w, S(4), w - S(2), S(ROW_H) - S(4) }; }
static struct rect tab_close_rect(int i) { struct rect t = tab_rect(i); int d = S(20); return (struct rect){ t.x + t.w - d - S(6), (S(ROW_H) - d) / 2, d, d }; }
static struct rect plus_rect(void) { struct rect t = tab_rect(ntabs); int d = S(28); return (struct rect){ t.x + S(2), (S(ROW_H) - d) / 2, d, d }; }
static struct rect text_rect(void) { return (struct rect){ S(PAD), S(ROW_H) + S(PAD), win->w - 2 * S(PAD), win->h - S(ROW_H) - 2 * S(PAD) }; }

static void fit(void)
{
	struct rect r = text_rect();
	int c = r.w / FONT_W, ro = r.h / FONT_H;
	if (c < 2) c = 2;
	if (ro < 1) ro = 1;
	if (c == cols && ro == rows) return;
	cols = c; rows = ro;
	for (int i = 0; i < ntabs; i++) if (!term_resize(&tabs[i]->t, cols, rows)) set_size(tabs[i]);
	sel = 0;
}

/* ---- drawing -------------------------------------------------------------------------------------------------------------- */

static uint32_t colour(uint32_t c, int is_fg)
{
	if (c == COL_DEFAULT) return is_fg ? FG : BG;
	if (c & COL_RGB) return c & 0xffffff;
	if (c < 16) return palette[c];
	if (c < 232) {
		static const int v[6] = { 0, 95, 135, 175, 215, 255 };
		c -= 16;
		return (uint32_t)(v[c / 36] << 16 | v[(c / 6) % 6] << 8 | v[c % 6]);
	}
	int l = 8 + (int)(c - 232) * 10;
	return (uint32_t)(l << 16 | l << 8 | l);
}

static void fill(struct vk_canvas *c, int x, int y, int w, int h, uint32_t col)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > c->w) w = c->w - x;
	if (y + h > c->h) h = c->h - y;
	for (int j = 0; j < h; j++) { uint32_t *p = vk_row(c, y + j) + x; for (int i = 0; i < w; i++) p[i] = rgb(col); }
}

struct selection { int first, last; };

static struct selection selection_range(void)
{
	if (!sel) return (struct selection){ 0, -1 };
	int a = sy0 * cols + sx0, b = sy1 * cols + sx1;
	return a <= b ? (struct selection){ a, b } : (struct selection){ b, a };
}

static int selection_covers_row(struct selection s, int y)
{
	return s.last >= s.first && s.first < (y + 1) * cols && s.last >= y * cols;
}

/* A cell as it looks: the character, its final colours (reverse, dim, hidden, selection and the cursor worked in), bold,
   underline, strike-through, and the cursor's outline (window not focused). Two cells that look the same compare equal
   with memcmp (every byte is set). */
struct seen { uint32_t ch, fg, bg; uint16_t attr; uint8_t outline, pad; };

static void cell_look(const struct cell *ce, int cursor, int focused, int is_sel, struct seen *o)
{
	uint32_t fg = ce->fg == COL_DEFAULT ? FG : colour(ce->fg, 1), bg = ce->bg == COL_DEFAULT ? BG : colour(ce->bg, 0);
	if (ce->attr & A_REVERSE) { uint32_t s = fg; fg = bg; bg = s; }
	if (ce->attr & A_DIM) fg = ((fg >> 1) & 0x7f7f7f) + ((bg >> 1) & 0x7f7f7f);
	if (ce->attr & A_HIDDEN) fg = bg;
	if (is_sel) bg = C_SEL;
	if (cursor && focused) { uint32_t s = fg; fg = bg; bg = s; if (fg == bg) { fg = BG; bg = FG; } }
	o->ch = ce->ch ? ce->ch : ' ';
	o->fg = fg;
	o->bg = bg;
	o->attr = ce->attr & (A_BOLD | A_UNDERLINE | A_STRIKE);
	o->outline = cursor && !focused;
	o->pad = 0;
}

static void draw_cell(struct vk_canvas *c, int px, int py, const struct seen *lk)
{
	const uint16_t *g = font_glyph(lk->ch);
	int bold = (lk->attr & A_BOLD) != 0;
	uint32_t fg = rgb(lk->fg), bg = rgb(lk->bg);
	typedef uint32_t four __attribute__((vector_size(16), aligned(4), may_alias));
	_Static_assert(FONT_W == 16, "four times four pixels");
	static const four bit[4] = { { 0x8000, 0x4000, 0x2000, 0x1000 }, { 0x800, 0x400, 0x200, 0x100 }, { 0x80, 0x40, 0x20, 0x10 }, { 8, 4, 2, 1 } };
	four back = { bg, bg, bg, bg }, other = { fg ^ bg, fg ^ bg, fg ^ bg, fg ^ bg };
	for (int r = 0; r < FONT_H; r++) {
		if (py + r < 0 || py + r >= c->h) continue;
		four *row = (four *)(void *)(vk_row(c, py + r) + px);
		uint32_t bits = g[r];
		if (bold) bits |= bits >> 1;
		for (int i = 0; i < 4; i++) row[i] = back ^ (other & (four)((bits & bit[i]) != 0));
	}
	if (lk->attr & A_UNDERLINE) fill(c, px, py + FONT_H - 4, FONT_W, 2, lk->fg);
	if (lk->attr & A_STRIKE) fill(c, px, py + FONT_H / 2, FONT_W, 2, lk->fg);
	if (lk->outline) {                            /* the window is not the one typed into: an outline */
		fill(c, px, py, FONT_W, 2, FG); fill(c, px, py + FONT_H - 2, FONT_W, 2, FG);
		fill(c, px, py, 2, FONT_H, FG); fill(c, px + FONT_W - 2, py, 2, FONT_H, FG);
	}
}

/* The tab row: the tabs, + and the window buttons. */
static void draw_chrome(struct vk_canvas *c, int focused)
{
	int s = win->scale;
	fill(c, 0, 0, c->w, S(ROW_H), C_ROW);
	for (int i = 0; i < ntabs; i++) {
		struct rect t = tab_rect(i);
		int active = i == cur, hov = hover_kind == P_TAB && hover_arg == i;
		if (active || hov) vk_soft_rect(c,t.x,t.y+S(3),t.w,t.h-S(10),S(11),rgb(active ? LOOK_SELECTED : C_TAB));
		char label[32];
		snprintf(label, sizeof label, t.w < S(118) ? "%d" : "Terminal %d", tabs[i]->num);
		struct rect x = tab_close_rect(i);
		vk_text(c, win->font, active ? VK_SEMIBOLD : VK_REGULAR, S(13), t.x + S(12), t.y - S(2), t.h, label, rgb(active ? C_TXT : C_TABTXT), x.x - t.x - S(16));
		int xh = hover_kind == P_CLOSE && hover_arg == i;
		if (xh) vk_circle(c, (float)(x.x + x.w / 2), (float)(x.y + x.h / 2), (float)x.w / 2, rgb(COL_BTN_HOVER));
		if (active || hov || xh) {
			int cx = x.x + x.w / 2, cy = x.y + x.h / 2;
			uint32_t col = rgb(xh ? C_TXT : C_TABTXT);
			vk_line(c, (float)(cx - 4 * s), (float)(cy - 4 * s), (float)(cx + 4 * s), (float)(cy + 4 * s), (float)s, col);
			vk_line(c, (float)(cx - 4 * s), (float)(cy + 4 * s), (float)(cx + 4 * s), (float)(cy - 4 * s), (float)s, col);
		}
	}
	{                                             /* + */
		struct rect p = plus_rect();
		int cx = p.x + p.w / 2, cy = p.y + p.h / 2;
		if (hover_kind == P_PLUS) vk_circle(c, (float)cx, (float)cy, (float)p.w / 2, rgb(C_TAB));
		uint32_t col = rgb(hover_kind == P_PLUS ? C_TXT : C_TABTXT);
		vk_line(c, (float)(cx - 6 * s), (float)cy, (float)(cx + 6 * s), (float)cy, (float)s * 1.5f, col);
		vk_line(c, (float)cx, (float)(cy - 6 * s), (float)cx, (float)(cy + 6 * s), (float)s * 1.5f, col);
	}
	/* the window buttons, at the row's left (the look redesign, 2026-12-15) */
	(void)focused;
	int hover = hover_kind == P_BTN ? hover_arg : -1;
	vwin_dots_draw(win, c, 0, S(ROW_H), hover, pjob == P_BTN ? pjob_arg : -1);
}

/* What the tab row shows depends on these: drawn again only when they change. */
static void chrome_key(char *k, size_t n, int focused)
{
	int o = snprintf(k, n, "%d %d %d %d %d %d %d %d %d:", ntabs, cur, hover_kind, hover_arg, pjob, pjob_arg, focused, win->maximized, win->w);
	if (o > 0 && (size_t)o < n) o += snprintf(k + o, n - (size_t)o, " %d %d", win->look_gen, win->active);
	for (int i = 0; i < ntabs && o > 0 && (size_t)o < n; i++) o += snprintf(k + o, n - (size_t)o, " %d", tabs[i]->num);
}

/* Drawing only what changed. The
   picture keeps what was drawn last (vwin's `fresh` says when it does not), and `shown` keeps how every cell of it looks. A
   new picture updates the looks of changed rows; if the text moved up or down as a whole (scrolling back, or new lines at the
   bottom), the pixels are moved with one memmove and the compositor is told (vwin_moved: it moves its own copy on the GPU
   instead of taking the whole picture again); then only the cells that look different are drawn, and only their rows are
   sent. Before, every picture drew all ~9000 cells and the background (about 9 ms at 2880 x 1800 here) and vwin looked at
   every row for changes (8 ms), and the compositor copied the whole picture to the GPU (about 20 MB). */
static struct seen *shown, *now_look;
static uint64_t *shown_row, *now_row;          /* a number for each row's looks; shown_row 0: not known */
static int shown_cols, shown_rows, shown_w, shown_h, shown_scale, shown_empty;
static int shown_bar_y = -1, shown_bar_h;      /* the scroll-back bar as drawn (-1: none) */
static char shown_chrome[200];
static int looked_x = -1, looked_y = -1, looked_focus, looked_view;
static struct selection looked_sel = { 0, -1 };

static uint64_t row_key(const struct seen *l, int n)
{
	uint64_t h = 0x9e3779b97f4a7c15ull;
	for (int i = 0; i < n; i++) {
		uint64_t v = (uint64_t)l[i].ch << 32 ^ (uint64_t)l[i].fg << 8 ^ (uint64_t)l[i].bg * 0x100000001b3ull ^ (uint64_t)l[i].attr << 56 ^ (uint64_t)l[i].outline << 62;
		h = (h ^ v) * 0xff51afd7ed558ccdull;
		h ^= h >> 31;
	}
	return h ? h : 1;
}

/* The bar's strip (the margin right of the text) from row a to b: background again. */
static void clear_strip(struct vk_canvas *c, int a, int b)
{
	struct rect r = text_rect();
	if (a < r.y) a = r.y;
	if (b > r.y + r.h) b = r.y + r.h;
	if (b > a) { fill(c, c->w - S(PAD), a, S(PAD), b - a, BG); vwin_touched(win, a, b); }
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	int focused = win->active;
	struct rect r = text_rect();
	static int always_full = -1;                  /* tests: VTERMINAL_FULL=1 draws everything every time, as before */
	if (always_full < 0) always_full = getenv("VTERMINAL_FULL") != NULL;
	int full = always_full || w->fresh || !shown || shown_cols != cols || shown_rows != rows || shown_w != c->w || shown_h != c->h || shown_scale != win->scale;
	if (full) {
		size_t nc = (size_t)cols * rows;
		struct seen *a = realloc(shown, nc * sizeof *a), *b2 = a ? realloc(now_look, nc * sizeof *b2) : NULL;
		if (a) shown = a;
		if (b2) now_look = b2;
		uint64_t *ra = realloc(shown_row, (size_t)rows * sizeof *ra), *rb = ra ? realloc(now_row, (size_t)rows * sizeof *rb) : NULL;
		if (ra) shown_row = ra;
		if (rb) now_row = rb;
		if (!a || !b2 || !ra || !rb) { free(shown); shown = NULL; fill(c, 0, 0, c->w, c->h, BG); return; }   /* (no memory: try again next time) */
		shown_cols = cols; shown_rows = rows; shown_w = c->w; shown_h = c->h; shown_scale = win->scale;
		memset(shown_row, 0, (size_t)rows * sizeof *shown_row);
		shown_bar_y = -1;
		shown_chrome[0] = 0;
		shown_empty = 0;
		fill(c, 0, S(ROW_H), c->w, c->h - S(ROW_H), BG);
		/* (everything is sent: no vwin_touched) */
	} else vwin_touched(win, 0, 0);               /* only what is named below */
	w->touched_sure = 1;
	char ck[200];
	chrome_key(ck, sizeof ck, focused);
	if (full || strcmp(ck, shown_chrome)) {
		draw_chrome(c, focused);
		snprintf(shown_chrome, sizeof shown_chrome, "%s", ck);
		vwin_touched(win, 0, S(ROW_H));
	}
	if (!ntabs) {                                 /* no tab left (the window is closing): the text area cleared, once */
		if (!full && !shown_empty) {
			fill(c, 0, S(ROW_H), c->w, c->h - S(ROW_H), BG);
			memset(shown_row, 0, (size_t)rows * sizeof *shown_row);
			vwin_touched(win, S(ROW_H), c->h);
		}
		shown_empty = 1;
		shown_bar_y = -1;
		return;
	}
	shown_empty = 0;
	struct term *t = &tabs[cur]->t;
	/* Live-screen dirty rows come from the parser. Scrollback can change which source row is visible. Cursor and
	   selection are drawn over the text, so they can change a row even when its underlying cells stay the same. */
	int cursor_y = t->cursor_visible && !t->view ? t->y : -1;
	int cursor_changed = cursor_y != looked_y || t->x != looked_x || focused != looked_focus;
	struct selection pick = selection_range();
	int selection_changed = pick.first != looked_sel.first || pick.last != looked_sel.last;
	for (int y = 0; y < rows; y++) {
		if (!full && !t->dirty[y] && !t->view && !looked_view &&
		    !(cursor_changed && (y == cursor_y || y == looked_y)) &&
		    !(selection_changed && (selection_covers_row(pick, y) || selection_covers_row(looked_sel, y)))) continue;
		const struct cell *row = term_row(t, y);
		struct seen *look = now_look + (size_t)y * cols;
		for (int x = 0; x < cols; x++) {
			int cell = y * cols + x;
			cell_look(&row[x], y == cursor_y && x == t->x, focused, cell >= pick.first && cell <= pick.last, &look[x]);
		}
		now_row[y] = row_key(look, cols);
		t->dirty[y] = 0;
	}
	looked_x = t->x;
	looked_y = cursor_y;
	looked_focus = focused;
	looked_view = t->view;
	looked_sel = pick;
	/* moved as a whole? the shift d (new row y shows what old row y + d showed) that matches most rows that are not blank,
	   if it matches clearly more than staying put */
	int shift = 0;                                /* pixels, as for vwin_moved */
	int changed_rows = 0;
	if (!full) for (int y = 0; y < rows; y++) if (now_row[y] != shown_row[y]) changed_rows++;
	if (!full && changed_rows > 1) {
		struct seen blank;
		struct cell bc = { ' ', COL_DEFAULT, COL_DEFAULT, 0 };
		int bd = 0, best = 0, here = 0;
		uint64_t bk = 0;
		cell_look(&bc, 0, focused, 0, &blank);
		struct seen *tmp = malloc((size_t)cols * sizeof *tmp);
		if (tmp) { for (int x = 0; x < cols; x++) tmp[x] = blank; bk = row_key(tmp, cols); free(tmp); }
		for (int y = 0; y < rows; y++) if (now_row[y] == shown_row[y] && now_row[y] != bk) here++;
		for (int d = -(rows - 1); d <= rows - 1; d++) {
			if (!d) continue;
			int m = 0;
			for (int y = d < 0 ? -d : 0; y < rows && y + d < rows; y++) if (now_row[y] == shown_row[y + d] && now_row[y] != bk) m++;
			if (m > best) { best = m; bd = d; }
		}
		if (bd && best >= 2 && best > here) {
			int k = bd > 0 ? bd : -bd, dst = bd > 0 ? 0 : k, src = bd > 0 ? bd : 0, n = rows - k;
			size_t W = (size_t)(c->stride ? c->stride : c->w);
			/* the whole text band: the rows of cells, the margins beside them and the bar's strip */
			memmove(c->pix + (size_t)(r.y + dst * FONT_H) * W, c->pix + (size_t)(r.y + src * FONT_H) * W, (size_t)n * FONT_H * W * 4);
			memmove(shown + (size_t)dst * cols, shown + (size_t)src * cols, (size_t)n * cols * sizeof *shown);
			memmove(shown_row + dst, shown_row + src, (size_t)n * sizeof *shown_row);
			memset(shown_row + (bd > 0 ? n : 0), 0, (size_t)k * sizeof *shown_row);      /* the rows that came in: drawn whole */
			shift = bd * FONT_H;
			vwin_moved(win, r.y, rows * FONT_H, shift);
		}
	}
	for (int y = 0; y < rows; y++) {
		if (!full && now_row[y] == shown_row[y]) continue;
		struct seen *nl = now_look + (size_t)y * cols, *sl = shown + (size_t)y * cols;
		int any = 0;
		for (int x = 0; x < cols; x++) {
			if (!full && shown_row[y] && !memcmp(&nl[x], &sl[x], sizeof *nl)) continue;
			draw_cell(c, r.x + x * FONT_W, r.y + y * FONT_H, &nl[x]);
			sl[x] = nl[x];
			any = 1;
		}
		shown_row[y] = now_row[y];
		if (any) vwin_touched(win, r.y + y * FONT_H, r.y + (y + 1) * FONT_H);
	}
	/* how far back: a thin bar on the right, in the margin beside the text (it moved with the band: where it is now, and
	   where it is to be, are drawn again) */
	int bar_y = -1, bar_h = 0;
	if (t->view) {
		int total = t->sb_count + rows;
		bar_h = r.h * rows / total;
		bar_y = r.y + (r.h - bar_h) * (t->sb_count - t->view) / (t->sb_count ? t->sb_count : 1);
	}
	int band1 = r.y + rows * FONT_H;              /* the moved band ends here (the strip below it did not move) */
	if (full) {
		clear_strip(c, r.y, r.y + r.h);
	} else if (shift || bar_y != shown_bar_y || bar_h != shown_bar_h) {
		if (shown_bar_y >= 0) {                   /* the old bar: moved with the band (inside it), or where it was */
			int a = shown_bar_y, b = shown_bar_y + shown_bar_h;
			if (shift) {
				int ma = a - shift, mb = b - shift;          /* the part inside the band moved by -shift */
				if (ma < r.y) ma = r.y;
				if (mb > band1) mb = band1;
				clear_strip(c, ma, mb);
				if (b > band1) clear_strip(c, band1 > a ? band1 : a, b);   /* (a part below the band stayed) */
			} else clear_strip(c, a, b);
		}
		if (shift) {                              /* the band's strip may hold any old bar pixels that moved in: the rows that came in */
			if (shift > 0) clear_strip(c, band1 - shift, band1); else clear_strip(c, r.y, r.y - shift);
		}
	}
	if (bar_y >= 0 && (full || shift || bar_y != shown_bar_y || bar_h != shown_bar_h)) {
		clear_strip(c, bar_y, bar_y + bar_h);
		vk_rrect(c, (float)(c->w - S(5)), (float)bar_y, (float)S(3), (float)bar_h, (float)S(2), rgb(LOOK_DISABLED));
	}
	shown_bar_y = bar_y; shown_bar_h = bar_h;
}

/* ---- copy and paste ------------------------------------------------------------------------------------------------------ */

static void copy_selection(void)
{
	if (!sel || !ntabs) return;
	struct tab *tb = tabs[cur];
	int a0 = sy0 * cols + sx0, a1 = sy1 * cols + sx1;
	if (a0 > a1) { int t = a0; a0 = a1; a1 = t; }
	size_t cap = (size_t)(a1 - a0 + 2) * 4 + (size_t)rows + 16, n = 0;
	char *out = malloc(cap);
	if (!out) return;
	for (int y = a0 / cols; y <= a1 / cols; y++) {
		const struct cell *row = term_row(&tb->t, y);
		int x0 = y == a0 / cols ? a0 % cols : 0, x1 = y == a1 / cols ? a1 % cols : cols - 1;
		size_t start = n;
		for (int x = x0; x <= x1; x++) n += (size_t)vk_utf8(row[x].ch ? row[x].ch : ' ', out + n, cap - n);
		if (x1 == cols - 1) while (n > start && out[n - 1] == ' ') n--;   /* the blank end of a line is not copied */
		if (y < a1 / cols) out[n++] = '\n';
	}
	out[n] = 0;
	vwin_clip_set(win, out);
	free(out);
}

static void paste(void)
{
	if (!ntabs) return;
	char *p = vwin_clip_get(win);
	if (!p) return;
	struct tab *tb = tabs[cur];
	/* Line ends go in as Enter (CR). In bracketed-paste mode (bash) the text is marked as pasted, so it is not run line by
	   line, and escape characters are left out so pasted text cannot end that mode early and type keys of its own. */
	size_t n = 0;
	for (char *q = p; *q; q++) {
		if (*q == '\r' && q[1] == '\n') continue;
		if (*q == '\n') *q = '\r';
		if (*q == 033 && tb->t.bracketed_paste) continue;
		p[n++] = *q;
	}
	if (tb->t.view) { tb->t.view = 0; term_mark_all(&tb->t); }
	if (tb->t.bracketed_paste) send(tb, "\033[200~", 6);
	send(tb, p, n);
	if (tb->t.bracketed_paste) send(tb, "\033[201~", 6);
	free(p);
}

/* ---- keys ------------------------------------------------------------------------------------------------------------------ */

static void sends(struct tab *tb, const char *s) { send(tb, s, strlen(s)); }

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int m)
{
	(void)w;
	if (!ntabs) return;
	struct tab *tb = tabs[cur];
	int shift = m & VW_SHIFT, ctrl = m & VW_CTRL, alt = m & VW_ALT;
	if (ctrl && shift && code == KEY_T) { new_tab(NULL); vwin_redraw(win); return; }
	if (ctrl && shift && code == KEY_W) { close_tab(cur); return; }
	if (ctrl && code == KEY_TAB) {
		cur = (cur + (shift ? ntabs-1 : 1)) % ntabs;
		sel = 0;
		term_mark_all(&tabs[cur]->t);
		vwin_redraw(win);
		return;
	}
	if (ctrl && shift && code == KEY_C) { copy_selection(); return; }
	if (ctrl && shift && code == KEY_V) { paste(); return; }
	if (shift && (code == KEY_PAGEUP || code == KEY_PAGEDOWN)) {
		term_scroll_view(&tb->t, code == KEY_PAGEUP ? rows / 2 : -rows / 2);
		sel = 0;
		vwin_redraw(win);
		return;
	}
	if (tb->t.view) { tb->t.view = 0; term_mark_all(&tb->t); }
	sel = 0;
	char b[32];
	int mc = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
	const char *arrow = NULL;
	switch (code) {
	case KEY_UP: arrow = "A"; break;
	case KEY_DOWN: arrow = "B"; break;
	case KEY_RIGHT: arrow = "C"; break;
	case KEY_LEFT: arrow = "D"; break;
	case KEY_HOME: arrow = "H"; break;
	case KEY_END: arrow = "F"; break;
	}
	if (arrow) {
		if (mc > 1) snprintf(b, sizeof b, "\033[1;%d%s", mc, arrow);
		else snprintf(b, sizeof b, "\033%c%s", tb->t.app_cursor ? 'O' : '[', arrow);
		sends(tb, b);
		return;
	}
	int tilde = 0;
	switch (code) {
	case KEY_INSERT: tilde = 2; break;
	case KEY_DELETE: tilde = 3; break;
	case KEY_PAGEUP: tilde = 5; break;
	case KEY_PAGEDOWN: tilde = 6; break;
	case KEY_F5: tilde = 15; break;
	case KEY_F6: tilde = 17; break;
	case KEY_F7: tilde = 18; break;
	case KEY_F8: tilde = 19; break;
	case KEY_F9: tilde = 20; break;
	case KEY_F10: tilde = 21; break;
	case KEY_F11: tilde = 23; break;
	case KEY_F12: tilde = 24; break;
	}
	if (tilde) {
		if (mc > 1) snprintf(b, sizeof b, "\033[%d;%d~", tilde, mc); else snprintf(b, sizeof b, "\033[%d~", tilde);
		sends(tb, b);
		return;
	}
	if (code >= KEY_F1 && code <= KEY_F4) {
		char f = "PQRS"[code - KEY_F1];
		if (mc > 1) snprintf(b, sizeof b, "\033[1;%d%c", mc, f); else snprintf(b, sizeof b, "\033O%c", f);
		sends(tb, b);
		return;
	}
	switch (code) {
	case KEY_ENTER: case KEY_KPENTER: sends(tb, alt ? "\033\r" : "\r"); return;
	case KEY_BACKSPACE: sends(tb, ctrl ? "\b" : alt ? "\033\177" : "\177"); return;
	case KEY_TAB: sends(tb, shift ? "\033[Z" : "\t"); return;
	case KEY_ESC: sends(tb, "\033"); return;
	}
	uint32_t c = ch;
	if (!c && (ctrl || alt)) c = vk_key_char(code, !!shift, !!(m & VW_CAPS), !!(m & VW_ALTGR));   /* vwin gives none with Ctrl/Alt */
	if (!c) return;
	if (ctrl) {
		if (c >= 'a' && c <= 'z') c -= 96;
		else if (c >= 'A' && c <= 'Z') c -= 64;
		else if (c == ' ' || c == '@' || c == '2') c = 0;
		else if (c == '[' || c == '3') c = 27;
		else if (c == '\\' || c == '4') c = 28;
		else if (c == ']' || c == '5') c = 29;
		else if (c == '^' || c == '6') c = 30;
		else if (c == '_' || c == '-' || c == '7' || c == '/') c = 31;
		else if (c == '?' || c == '8') c = 127;
	}
	int n = 0;
	if (alt && !(m & VW_ALTGR)) b[n++] = 033;
	if (ctrl && c == 0) { b[n++] = 0; send(tb, b, (size_t)n); return; }
	n += vk_utf8(c, b + n, sizeof b - (size_t)n);
	send(tb, b, (size_t)n);
}

/* ---- the pointer ------------------------------------------------------------------------------------------------------------ */

static void hit(int x, int y, int *kind, int *arg)
{
	*kind = -1; *arg = -1;
	if (y >= S(ROW_H)) return;
	int dot = vwin_dot_at(win, 0, S(ROW_H), x, y);
	if (dot >= 0) { *kind = P_BTN; *arg = dot; return; }
	for (int i = 0; i < ntabs; i++) {
		if (in(tab_close_rect(i), x, y)) { *kind = P_CLOSE; *arg = i; return; }
		if (in(tab_rect(i), x, y)) { *kind = P_TAB; *arg = i; return; }
	}
	if (in(plus_rect(), x, y)) { *kind = P_PLUS; return; }
}

static unsigned edges_at(int x, int y)
{
	if (win->maximized) return 0;
	unsigned e = 0;
	int d = S(EDGE);
	if (y < d) e |= 1;
	if (y >= win->h - d) e |= 2;
	if (x < d) e |= 4;
	if (x >= win->w - d) e |= 8;
	return e;
}

static void cell_at(int x, int y, int *cx, int *cy)
{
	struct rect r = text_rect();
	*cx = (x - r.x) / FONT_W; *cy = (y - r.y) / FONT_H;
	if (*cx < 0) *cx = 0;
	if (*cx >= cols) *cx = cols - 1;
	if (*cy < 0) *cy = 0;
	if (*cy >= rows) *cy = rows - 1;
}

static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	(void)w;
	int k, a;
	if (what == VW_PTR_LEAVE) { hover_kind = hover_arg = -1; vwin_redraw(win); return; }
	if (what == VW_PTR_MOVE) {
		hit(x, y, &k, &a);
		if (k != hover_kind || a != hover_arg) { hover_kind = k; hover_arg = a; vwin_redraw(win); }
		/* a press on a tab or button of the tab row dragged more than 6 px moves the window; let go where it was, it still clicks */
		if ((pjob == P_BTN || pjob == P_CLOSE || pjob == P_PLUS || pjob == P_TAB) &&
		    (x - press_x) * (x - press_x) + (y - press_y) * (y - press_y) > S(6) * S(6)) {
			pjob = P_NONE;
			vwin_move(win);
			vwin_redraw(win);
			return;
		}
		if (pjob == P_SELECT) {
			int cx, cy;
			cell_at(x, y, &cx, &cy);
			if (cx != sx1 || cy != sy1 || !sel) { sx1 = cx; sy1 = cy; sel = sx1 != sx0 || sy1 != sy0; vwin_redraw(win); }
		}
		return;
	}
	if (what == VW_PTR_DOWN && button == BTN_RIGHT) { if (y >= S(ROW_H)) paste(); return; }
	if (button != BTN_LEFT) return;
	if (what == VW_PTR_DOWN) {
		unsigned e = edges_at(x, y);
		if (e) { vwin_resize(win, e); return; }
		hit(x, y, &k, &a);
		pjob = P_NONE;
		press_x = x; press_y = y;
		if (k == P_BTN || k == P_CLOSE || k == P_PLUS) { pjob = k; pjob_arg = a; vwin_redraw(win); return; }
		if (k == P_TAB) {
			pjob = P_TAB; pjob_arg = a;
			if (cur != a) { cur = a; sel = 0; term_mark_all(&tabs[cur]->t); }
			vwin_redraw(win);
			return;
		}
		if (y < S(ROW_H)) {                       /* the free part of the tab row: move; a double click maximises */
			long long now = vwin_now_ms();
			if (now - last_row_click < 400) { last_row_click = 0; vwin_toggle_maximize(win); return; }
			last_row_click = now;
			vwin_move(win);
			return;
		}
		pjob = P_SELECT;
		sel = 0;
		cell_at(x, y, &sx0, &sy0);
		sx1 = sx0; sy1 = sy0;
		vwin_redraw(win);
		return;
	}
	/* released */
	int job = pjob, arg = pjob_arg;
	pjob = P_NONE;
	hit(x, y, &k, &a);
	if (job == P_BTN && k == P_BTN && a == arg) {
		vwin_dot_do(win, arg);                    /* closing: every tab ends at once */
	} else if (job == P_CLOSE && k == P_CLOSE && a == arg) close_tab(arg);
	else if (job == P_PLUS && k == P_PLUS) { new_tab(NULL); vwin_redraw(win); }
	vwin_redraw(win);
}

static void on_scroll(struct vwin *w, int x, int y, int dy)
{
	(void)w; (void)x;
	if (!ntabs || y < S(ROW_H)) return;
	struct tab *tb = tabs[cur];
	static int acc;
	acc += dy;
	int lines = acc / (FONT_H > 0 ? FONT_H : 1);
	if (!lines) return;
	acc -= lines * FONT_H;
	if (tb->t.using_alt) {                        /* full-screen programs (less, nano): the wheel is arrow keys */
		for (int i = 0; i < (lines > 0 ? lines : -lines); i++) sends(tb, lines > 0 ? (tb->t.app_cursor ? "\033OB" : "\033[B") : (tb->t.app_cursor ? "\033OA" : "\033[A"));
		return;
	}
	term_scroll_view(&tb->t, -lines * 3);
	sel = 0;
	vwin_redraw(win);
}

/* ---- the window ---------------------------------------------------------------------------------------------------------- */

static void on_resized(struct vwin *w) { win = w; fit(); }     /* (also called inside vwin_create, before it returns) */
static void on_focus(struct vwin *w, int has) { (void)w; (void)has; vwin_redraw(win); }
static void on_timer(struct vwin *w)
{
	(void)w;
	for (int i = ntabs - 1; i >= 0; i--) if (tabs[i]->gone) close_tab(i);
	if (draw_due && vwin_now_ms() >= draw_due) { draw_due = 0; last_draw = vwin_now_ms(); vwin_redraw(win); }
	else if (draw_due) vwin_wake_sooner(win, draw_due);
}
static int on_close(struct vwin *w) { (void)w; return 1; }   /* every tab ends with the window, at once */

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus, .close = on_close };

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--cmd") && i + 1 < argc) first_cmd = argv[++i];
	win = vwin_create("Terminal", "terminal", LOOK_WIDTH(560), 560, 360, 200, &ops, NULL);
	if (!win) return 1;
	fit();
	if (new_tab(first_cmd)) { fprintf(stderr, "terminal: cannot start a shell\n"); return 1; }
	vwin_redraw(win);
	vwin_run(win);
	while (ntabs) close_tab(ntabs - 1);           /* the window closed: everything in every tab ends */
	vwin_destroy(win);
	return 0;
}
