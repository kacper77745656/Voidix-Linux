/* vterm: the Voidix terminal, drawn straight on the screen. Runs bash in a
   pseudo-terminal and shows it with the Spleen 16x32 font. Before the
   desktop exists it is the screen you work in; later it stays as a rescue
   screen. Shift+PgUp / Shift+PgDn scroll back; Ctrl+Alt+Delete restarts.

   Also: vpower (lid, keys) talks to it over a socket, /run/vpower/vterm. It asks for the lock screen and for a small
   level bar (volume, brightness) and it says who has the screen. When the desktop (vcomp) has it, vterm closes its
   display ("hide") and sits idle, keeping the shell alive underneath, and it opens the display again on "show". When the
   desktop stops by itself, vpower says "crash N SECONDS": vterm shows the terminal with a countdown bar; a key press
   stays here ("stay"), no key lets the desktop start again ("restart"). */
#define _GNU_SOURCE
#include "font.h"
#include "kbd.h"
#include "keyboard.h"
#include "screen.h"
#include "term.h"
#include "render.h"
#include "lock.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define SCROLLBACK 2000
#ifndef DESKTOP_FILE
#define DESKTOP_FILE "/etc/voidix/desktop"       /* there is a desktop (vinit starts it) */
#endif

static struct screen scr;
static int have_screen;
static struct term t;
static struct kbd kb;
static int master = -1;
static int ox, oy;                    /* top-left of the text area */
static int old_cx = -1, old_cy = -1;

static struct lockscreen lk;
static int pwr_fd = -1;               /* connection to vpower */
static char pwr_in[512];
static size_t pwr_inlen;
static long long pwr_retry_at;
static char osd_text[96];
static int osd_value, osd_max;
static long long osd_until;           /* 0 = no level bar showing */

static int started;                   /* the terminal and its shell exist (not until the screen is first needed) */
static int hidden;                    /* the desktop has the screen: our display is closed */
static char banner[512];              /* a bar along the top ("" = none) */
static long long countdown_end;       /* a crash countdown is running until then (0 = none) */
static int countdown_shown;           /* seconds the bar shows now */
static long long draw_hold_until;     /* after an unlock: do not redraw the terminal yet, the desktop may come right back */

static long long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

#define BAN_BG    RGB(0x3a, 0x2a, 0x1a)
#define BAN_EDGE  RGB(0xd0, 0x9a, 0x4a)
#define BAN_TEXT  RGB(0xf4, 0xe6, 0xd0)
#define OSD_BG    RGB(0x13, 0x15, 0x19)
#define OSD_EDGE  RGB(0x38, 0x3e, 0x47)
#define OSD_TEXT  RGB(0xe1, 0xe4, 0xe9)
#define OSD_FILL  RGB(0x91, 0xaf, 0xd1)

/* The level bar: a small box at the bottom centre, text over a bar. */
static void draw_osd(void)
{
	int tw = text_width(osd_text);
	int bar = osd_max > 0;
	int w = (tw > 20 * FONT_W ? tw : 20 * FONT_W) + 2 * FONT_W;
	int h = FONT_H + (bar ? FONT_H / 2 + 8 : 0) + FONT_H / 2;
	int x = (scr.width - w) / 2, y = scr.height - h - scr.height / 14;
	fill_rect(&scr, x - 2, y - 2, w + 4, h + 4, OSD_EDGE);
	fill_rect(&scr, x, y, w, h, OSD_BG);
	draw_text(&scr, (scr.width - tw) / 2, y + FONT_H / 4, osd_text, OSD_TEXT, NO_BG);
	if (bar) {
		int bw = w - 2 * FONT_W, bx = x + FONT_W, by = y + FONT_H / 4 + FONT_H + FONT_H / 4;
		fill_rect(&scr, bx, by, bw, 8, OSD_EDGE);
		int fillw = osd_value <= 0 ? 0 : osd_value >= osd_max ? bw : bw * osd_value / osd_max;
		if (fillw) fill_rect(&scr, bx, by, fillw, 8, OSD_FILL);
	}
}

/* The bar along the top: what happened to the desktop, and what to do. */
static void draw_banner(void)
{
	int tw = text_width(banner), h = FONT_H + 16;
	fill_rect(&scr, 0, 0, scr.width, h, BAN_EDGE);
	fill_rect(&scr, 0, 0, scr.width, h - 3, BAN_BG);
	draw_text(&scr, tw < (int)scr.width ? ((int)scr.width - tw) / 2 : 0, 8, banner, BAN_TEXT, NO_BG);
}

static void set_banner(const char *text)
{
	snprintf(banner, sizeof banner, "%s", text);
	if (!banner[0] && started) term_mark_all(&t);
}

static void render(int all)
{
	if (!have_screen) return;
	if (draw_hold_until) {
		if (now_ms() < draw_hold_until) return;
		draw_hold_until = 0;
		term_mark_all(&t);
		all = 1;
	}
	if (lk.active) {
		if (all) lock_draw(&lk, &scr, &kb, 0, 1);
	} else {
		render_term(&scr, &t, ox, oy, all, &old_cx, &old_cy);
		if (banner[0]) draw_banner();
	}
	if (osd_until) draw_osd();
	if (screen_flush(&scr) < 0) {
		screen_close(&scr, 0);
		have_screen = 0;
	}
}

/* Redraw the lock screen: all of it, or just the dots as typed (and the shake). */
static void lock_redraw(int xoff, int full)
{
	if (!have_screen) return;
	lock_draw(&lk, &scr, &kb, xoff, full);
	if (osd_until) draw_osd();
	if (screen_flush(&scr) < 0) {
		screen_close(&scr, 0);
		have_screen = 0;
	}
}

static void pwr_send(const char *s)
{
	if (pwr_fd < 0) return;
	if (send(pwr_fd, s, strlen(s), MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) { close(pwr_fd); pwr_fd = -1; }
}

/* The crash countdown: the bar says how many seconds are left; at zero the desktop is asked to start again. */
static void countdown_tick(void)
{
	if (!countdown_end) return;
	long long left = countdown_end - now_ms();
	if (left <= 0) {
		countdown_end = 0;
		set_banner("Restarting the desktop...");
		pwr_send("restart\n");
		return;
	}
	int secs = (int)((left + 999) / 1000);
	if (secs == countdown_shown) return;
	countdown_shown = secs;
	char b[sizeof banner];
	snprintf(b, sizeof b, "The desktop stopped. Restarting in %d s - press any key to stay here.", secs);
	set_banner(b);
}

static void stay_here(void)
{
	/* A key during the countdown: the desktop is not restarted, and the terminal stays. */
	countdown_end = 0;
	set_banner("Not restarting the desktop. To start it again, type: vinit restart vcomp");
	pwr_send("stay\n");
}

static void pwr_connect(void)
{
	pwr_retry_at = now_ms() + 1000;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return;
	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/run/vpower/vterm" };
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return; }
	pwr_fd = fd;
	pwr_inlen = 0;
}

static int open_display(int wait_ms);
static int start_terminal(void);

/* Get the screen (it may be closed because the desktop had it). Returns 1 if there is a display. */
static int ensure_display(int wait_ms)
{
	hidden = 0;
	if (kb.n == 0 && kb.watch < 0) { kbd_layout(keyboard_us()); kbd_open(&kb, 0); }   /* the keyboards again (closed while hidden) */
	if (!have_screen && open_display(wait_ms)) return 0;
	if (!started && start_terminal()) exit(1);
	return 1;
}

/* The desktop is taking the screen: leave the last picture on it for the desktop to paint over, and sit idle. */
static void go_hidden(void)
{
	if (have_screen) screen_close(&scr, 1);
	have_screen = 0;
	hidden = 1;
	/* While the desktop has the screen the keys are not ours: stop reading them, so a key press does not wake this program
	   (code review 2026-11-08). Ctrl+Alt+Delete is vpower's then. */
	kbd_close(&kb);
	lk.active = 0;
	banner[0] = 0;
	countdown_end = 0;
	osd_until = 0;
	draw_hold_until = 0;
}

static void pwr_line(char *line)
{
	if (!strcmp(line, "hide")) {
		/* The lock screen is ended by the password and by nothing else: a "hide" while it is up is refused (vpower may have
		   been restarted and no longer know the screen is locked; it learns it from this answer). */
		if (lk.active) { pwr_send("locked\n"); return; }
		go_hidden();
		pwr_send("hidden\n");
	} else if (!strcmp(line, "show")) {
		banner[0] = 0;
		countdown_end = 0;
		draw_hold_until = 0;
		if (ensure_display(5000) && started) { term_mark_all(&t); render(1); }
		pwr_send(have_screen ? "shown\n" : "failed\n");
	} else if (!strncmp(line, "crash ", 6)) {
		int n = 0, secs = 0;
		sscanf(line + 6, "%d %d", &n, &secs);
		draw_hold_until = 0;
		if (ensure_display(5000) && started) {
			if (secs > 0) {
				countdown_end = now_ms() + secs * 1000LL;
				countdown_shown = -1;
				countdown_tick();
			} else {
				countdown_end = 0;
				set_banner("The desktop stopped 3 times in a minute. Start it again: vinit restart vcomp");
			}
			term_mark_all(&t);
			render(1);
		}
	} else if (!strncmp(line, "banner ", 7)) {
		draw_hold_until = 0;
		countdown_end = 0;
		if (ensure_display(5000) && started) {
			set_banner(line + 7);
			term_mark_all(&t);
			render(1);
		}
		pwr_send(have_screen ? "shown\n" : "failed\n");
	} else if (!strcmp(line, "lock")) {
		/* A locked screen is never the desktop: take the screen if the desktop still had it. */
		countdown_end = 0;
		banner[0] = 0;
		draw_hold_until = 0;
		ensure_display(1000);
		lock_show(&lk);
		if (have_screen) lock_redraw(0, 1);
		pwr_send("locked\n");
	} else if (!strcmp(line, "wake")) {
		if (hidden || !have_screen) return;
		if (lk.active) lock_redraw(0, 1);
		else { term_mark_all(&t); render(1); }
	} else if (!strncmp(line, "osd ", 4)) {
		if (hidden || !have_screen) return;
		char *sep = strchr(line + 4, '|');
		if (!sep) return;
		*sep = 0;
		snprintf(osd_text, sizeof osd_text, "%.*s", (int)sizeof osd_text - 1, line + 4);
		osd_value = atoi(sep + 1);
		char *sep2 = strchr(sep + 1, '|');
		osd_max = sep2 ? atoi(sep2 + 1) : 0;
		osd_until = now_ms() + 1000;
		if (lk.active) lock_redraw(0, 0);
		else render(0);
	}
}

static void pwr_read(void)
{
	ssize_t n = recv(pwr_fd, pwr_in + pwr_inlen, sizeof pwr_in - 1 - pwr_inlen, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { close(pwr_fd); pwr_fd = -1; pwr_inlen = 0; return; }
	if (n < 0) return;
	pwr_inlen += n;
	char *nl;
	while ((nl = memchr(pwr_in, '\n', pwr_inlen))) {
		*nl = 0;
		pwr_line(pwr_in);
		size_t used = nl - pwr_in + 1;
		memmove(pwr_in, pwr_in + used, pwr_inlen - used);
		pwr_inlen -= used;
	}
	if (pwr_inlen == sizeof pwr_in - 1) pwr_inlen = 0;
}

static void pty_send(const char *s, size_t n)
{
	while (n) {
		ssize_t w = write(master, s, n);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) return;
		s += w;
		n -= w;
	}
}

static void sends(const char *s) { pty_send(s, strlen(s)); }

static int modcode(unsigned m)
{
	return 1 + ((m & MOD_SHIFT) ? 1 : 0) + ((m & MOD_ALT) ? 2 : 0) + ((m & MOD_CTRL) ? 4 : 0);
}

static void on_key(void *ctx, const struct kbd_event *e)
{
	(void)ctx;
	char b[32];
	unsigned m = e->mods;
	if ((m & MOD_CTRL) && (m & MOD_ALT) && e->key == KEY_DELETE) { kill(1, SIGTERM); return; }
	if (hidden || !started) return;                       /* the desktop has the screen: these keys are not ours */
	/* Ctrl+Alt+F1/F2 and Super+key belong to vpower (rescue terminal / desktop, lock): nothing is typed for them. */
	if (((m & MOD_CTRL) && (m & MOD_ALT) && (e->key == KEY_F1 || e->key == KEY_F2)) || (m & MOD_SUPER)) return;
	if (countdown_end) { stay_here(); term_mark_all(&t); render(1); return; }
	if (banner[0] && !lk.active) { set_banner(""); render(1); return; }
	if (lk.active) { lock_key(&lk, e); lock_redraw(0, 0); return; }
	if ((m & MOD_SHIFT) && (e->key == KEY_PAGEUP || e->key == KEY_PAGEDOWN)) {
		term_scroll_view(&t, e->key == KEY_PAGEUP ? t.rows / 2 : -t.rows / 2);
		return;
	}
	if (t.view) { t.view = 0; term_mark_all(&t); }
	int mc = modcode(m & (MOD_SHIFT | MOD_ALT | MOD_CTRL));
	const char *arrow = NULL;
	switch (e->key) {
	case KEY_UP: arrow = "A"; break;
	case KEY_DOWN: arrow = "B"; break;
	case KEY_RIGHT: arrow = "C"; break;
	case KEY_LEFT: arrow = "D"; break;
	case KEY_HOME: arrow = "H"; break;
	case KEY_END: arrow = "F"; break;
	}
	if (arrow) {
		if (mc > 1) snprintf(b, sizeof b, "\033[1;%d%s", mc, arrow);
		else snprintf(b, sizeof b, "\033%c%s", t.app_cursor ? 'O' : '[', arrow);
		sends(b);
		return;
	}
	int tilde = 0;
	switch (e->key) {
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
		if (mc > 1) snprintf(b, sizeof b, "\033[%d;%d~", tilde, mc);
		else snprintf(b, sizeof b, "\033[%d~", tilde);
		sends(b);
		return;
	}
	if (e->key >= KEY_F1 && e->key <= KEY_F4) {
		char f = "PQRS"[e->key - KEY_F1];
		if (mc > 1) snprintf(b, sizeof b, "\033[1;%d%c", mc, f);
		else snprintf(b, sizeof b, "\033O%c", f);
		sends(b);
		return;
	}
	switch (e->key) {
	case KEY_ENTER: case KEY_KPENTER: sends((m & MOD_ALT) ? "\033\r" : "\r"); return;
	case KEY_BACKSPACE: sends((m & MOD_CTRL) ? "\b" : (m & MOD_ALT) ? "\033\177" : "\177"); return;
	case KEY_TAB: sends((m & MOD_SHIFT) ? "\033[Z" : "\t"); return;
	case KEY_ESC: sends("\033"); return;
	}
	uint32_t c = e->cp;
	if (!c) return;
	if (m & MOD_CTRL) {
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
	if ((m & MOD_ALT) && !(m & MOD_ALTGR)) b[n++] = 033;
	if (c < 0x80) b[n++] = c;
	else if (c < 0x800) { b[n++] = 0xc0 | (c >> 6); b[n++] = 0x80 | (c & 63); }
	else { b[n++] = 0xe0 | (c >> 12); b[n++] = 0x80 | ((c >> 6) & 63); b[n++] = 0x80 | (c & 63); }
	pty_send(b, n);
}

static int open_display(int wait_ms)
{
	have_screen = screen_open(&scr, wait_ms) == 0;
	if (!have_screen) return -1;
	ox = (scr.width - (scr.width / FONT_W) * FONT_W) / 2;
	oy = (scr.height - (scr.height / FONT_H) * FONT_H) / 2;
	return 0;
}

static pid_t start_shell(void)
{
	master = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (master < 0 || grantpt(master) || unlockpt(master)) return -1;
	struct winsize ws = { .ws_row = t.rows, .ws_col = t.cols,
			      .ws_xpixel = t.cols * FONT_W, .ws_ypixel = t.rows * FONT_H };
	ioctl(master, TIOCSWINSZ, &ws);
	const char *slave = ptsname(master);
	pid_t pid = fork();
	if (pid != 0) return pid;
	setsid();
	int s = open(slave, O_RDWR);
	if (s < 0) _exit(127);
	ioctl(s, TIOCSCTTY, 0);
	dup2(s, 0); dup2(s, 1); dup2(s, 2);
	if (s > 2) close(s);
	const char *home = getenv("HOME");
	if (!home || chdir(home)) chdir("/");
	setenv("TERM", "voidix", 1);
	setenv("COLORTERM", "truecolor", 1);
	/* Prompt: "voidix ~ #" in the accent colour. */
	setenv("PS1", "\\[\\e[34m\\]\\h \\W \\$\\[\\e[0m\\] ", 1);
	execl("/usr/bin/bash", "bash", (char *)NULL);
	_exit(127);
}

/* The terminal and its shell, sized to the display we have. 0 on success. */
static int start_terminal(void)
{
	int cols = scr.width / FONT_W, rows = scr.height / FONT_H;
	if (term_init(&t, cols, rows, SCROLLBACK)) { fprintf(stderr, "vterm: out of memory\n"); return -1; }
	fprintf(stderr, "display %s (%s) %ux%u, %d columns x %d rows\n", scr.path, scr.driver, scr.width, scr.height, cols, rows);
	if (start_shell() < 0) { fprintf(stderr, "vterm: cannot start the shell\n"); return -1; }
	fcntl(master, F_SETFL, O_NONBLOCK);
	started = 1;
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	render(1);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	fprintf(stderr, "timing: first screen drawn in %ld ms\n",
		(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
	return 0;
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	/* Not grabbed: vpower reads the same keyboards for the volume and
	   brightness keys (nothing else in the system reads them). */
	kbd_layout(keyboard_us());
	kbd_open(&kb, 0);
	/* If vpower is there and the desktop has the screen, it says so at once ("hide"): then the display is not
	   opened at all and no shell is started. Without vpower (early boot, or it is not running) we draw straight away.
	   At start-up the desktop comes a moment later: the picture of the password screen stays until then, for 3 s at most.
	   (Until 2026-12-26 the terminal was drawn for a few tenths of a second before the desktop.) */
	int desktop = access(DESKTOP_FILE, F_OK) == 0;
	pwr_connect();
	for (long long until = now_ms() + (desktop ? 3000 : 300), left; !hidden && !have_screen && (left = until - now_ms()) > 0;) {
		if (pwr_fd < 0) {                             /* vpower starts at the same moment: a second for it to listen */
			if (!desktop || left < 2000) break;
			usleep(10000);
			pwr_connect();
			continue;
		}
		struct pollfd pf = { .fd = pwr_fd, .events = POLLIN };
		if (poll(&pf, 1, (int)left) > 0) pwr_read();
	}
	if (!hidden && ensure_display(5000) == 0) { fprintf(stderr, "vterm: no display\n"); return 1; }

	static char buf[65536];
	long long shake_start = 0;
	for (;;) {
		struct pollfd p[KBD_MAX + 3];
		p[0] = (struct pollfd){ .fd = master, .events = POLLIN };
		int n = 1 + kbd_pollfds(&kb, p + 1, KBD_MAX + 1);
		int pi = -1;
		if (pwr_fd >= 0) { pi = n; p[n++] = (struct pollfd){ .fd = pwr_fd, .events = POLLIN }; }
		int fw = !hidden && started && (!have_screen || !strcmp(scr.driver, "simpledrm"));
		long long now = now_ms();
		int timeout = fw ? 250 : -1;
		if (countdown_end && (timeout < 0 || timeout > 200)) timeout = 200;
		if (draw_hold_until) { long long d = draw_hold_until - now; if (d < 0) d = 0; if (timeout < 0 || d < timeout) timeout = (int)d; }
		if (pwr_fd < 0 && (timeout < 0 || timeout > 1000)) timeout = 1000;
		if (osd_until) { long long d = osd_until - now; if (d < 0) d = 0; if (timeout < 0 || d < timeout) timeout = (int)d; }
		lock_prepare(&lk, now);
		if (lk.memory_until) { long long d = lk.memory_until - now; if (d < 0) d = 0; if (timeout < 0 || d < timeout) timeout = (int)d; }
		if (shake_start) timeout = 16;
		poll(p, n, timeout);
		if (pi >= 0 && (p[pi].revents & (POLLIN | POLLHUP | POLLERR))) pwr_read();
		if (pwr_fd < 0 && now_ms() >= pwr_retry_at) pwr_connect();
		if (countdown_end && !hidden && started) countdown_tick();
		if (osd_until && now_ms() >= osd_until) {
			osd_until = 0;
			if (lk.active) lock_redraw(0, 1);
			else { term_mark_all(&t); render(1); }
		}
		if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
			size_t total = 0;
			for (;;) {
				ssize_t r = read(master, buf, sizeof buf);
				if (r > 0) {
					term_write(&t, buf, r);
					total += r;
					if (t.replylen) { pty_send(t.reply, t.replylen); t.replylen = 0; }
					if (total < (1 << 20)) continue;
				} else if (r < 0 && errno == EAGAIN) {
				} else if (r < 0 && errno == EINTR) continue;
				else return 0;                      /* the shell has exited: vinit starts a new one */
				break;
			}
		}
		kbd_read(&kb, on_key, NULL);
		if (lk.active) {
			if (shake_start) {
				long long ms = now_ms() - shake_start;
				if (ms >= 360) { shake_start = 0; lock_clear(&lk); lock_redraw(0, 0); }
				else {
					double a = (1.0 - ms / 360.0) * scr.height / 60.0;
					lock_redraw((int)(a * sin(ms / 360.0 * 6 * M_PI)), 0);
				}
			} else if (lk.submit) {
				lk.submit = 0;
				lk.busy = 1;
				lock_redraw(0, 0);
				pwr_send("checking\n");               /* (Power Saver pauses for it) */
				int ok = lock_check(&lk);
				if (!ok) pwr_send("checked\n");
				lk.busy = 0;
				if (ok) {
					pwr_send("unlocked\n");
					/* If vpower brings the desktop back it says "hide" in a moment: until then keep the lock
					   picture instead of flashing the terminal. */
					if (pwr_fd >= 0) draw_hold_until = now_ms() + 400;
					term_mark_all(&t);
					render(1);
				} else if (!lk.msg) {
					shake_start = now_ms();
					lock_redraw(0, 0);
				} else {
					lock_clear(&lk);
					lock_redraw(0, 0);
				}
			}
		}
		/* (hidden may have changed above: "hide" closes the display and it must stay closed) */
		if (fw && !hidden && ((have_screen && screen_upgrade_ready(&scr)) || !have_screen)) {
			if (have_screen) screen_close(&scr, 0);
			if (open_display(5000) == 0) {
				fprintf(stderr, "display now %s (%s)\n", scr.path, scr.driver);
				if ((int)(scr.width / FONT_W) != t.cols || (int)(scr.height / FONT_H) != t.rows)
					fprintf(stderr, "display size changed; keeping %dx%d\n", t.cols, t.rows);
				render(1);
				continue;
			}
		}
		render(0);
	}
}
