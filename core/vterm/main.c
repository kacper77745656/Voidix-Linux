/* vterm: the Voidix terminal, drawn straight on the screen. Runs bash in a
   pseudo-terminal and shows it with the Spleen 16x32 font. Before the
   desktop exists it is the screen you work in; later it stays as a rescue
   screen. Shift+PgUp / Shift+PgDn scroll back; Ctrl+Alt+Delete restarts. */
#define _GNU_SOURCE
#include "font.h"
#include "kbd.h"
#include "screen.h"
#include "term.h"
#include "render.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define SCROLLBACK 2000

static struct screen scr;
static int have_screen;
static struct term t;
static struct kbd kb;
static int master = -1;
static int ox, oy;                    /* top-left of the text area */
static int old_cx = -1, old_cy = -1;

static void render(int all)
{
	if (!have_screen) return;
	render_term(&scr, &t, ox, oy, all, &old_cx, &old_cy);
	if (screen_flush(&scr) < 0) have_screen = 0;
}

static void send(const char *s, size_t n)
{
	while (n) {
		ssize_t w = write(master, s, n);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) return;
		s += w;
		n -= w;
	}
}

static void sends(const char *s) { send(s, strlen(s)); }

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
	send(b, n);
}

static int open_display(void)
{
	have_screen = screen_open(&scr, 5000) == 0;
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

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	if (open_display()) { fprintf(stderr, "vterm: no display\n"); return 1; }
	int cols = scr.width / FONT_W, rows = scr.height / FONT_H;
	if (term_init(&t, cols, rows, SCROLLBACK)) { fprintf(stderr, "vterm: out of memory\n"); return 1; }
	fprintf(stderr, "display %s (%s) %ux%u, %d columns x %d rows\n", scr.path, scr.driver, scr.width, scr.height, cols, rows);
	kbd_open(&kb, 1);
	if (start_shell() < 0) { fprintf(stderr, "vterm: cannot start the shell\n"); return 1; }
	fcntl(master, F_SETFL, O_NONBLOCK);
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	render(1);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	fprintf(stderr, "timing: first screen drawn in %ld ms\n",
		(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);

	static char buf[65536];
	for (;;) {
		struct pollfd p[KBD_MAX + 2];
		p[0] = (struct pollfd){ .fd = master, .events = POLLIN };
		int n = 1 + kbd_pollfds(&kb, p + 1, KBD_MAX + 1);
		int fw = !have_screen || !strcmp(scr.driver, "simpledrm");
		poll(p, n, fw ? 250 : -1);
		if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
			size_t total = 0;
			for (;;) {
				ssize_t r = read(master, buf, sizeof buf);
				if (r > 0) {
					term_write(&t, buf, r);
					total += r;
					if (t.replylen) { send(t.reply, t.replylen); t.replylen = 0; }
					if (total < (1 << 20)) continue;
				} else if (r < 0 && errno == EAGAIN) {
				} else if (r < 0 && errno == EINTR) continue;
				else return 0;                      /* the shell has exited: vinit starts a new one */
				break;
			}
		}
		kbd_read(&kb, on_key, NULL);
		if (fw && ((have_screen && screen_upgrade_ready(&scr)) || !have_screen)) {
			if (have_screen) screen_close(&scr, 0);
			if (open_display() == 0) {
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
