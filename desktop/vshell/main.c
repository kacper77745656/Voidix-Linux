/* vshell: the Voidix desktop shell. Start-up, the Wayland connection, mouse and keyboard, the event loop and the
   small socket other Voidix programs use to show a notification. See shell.h for the parts.
     vshell [--fonts DIR] [--apps DIR] [--addons DIR] [--state DIR] [--run DIR] [--sys DIR] [--power SOCKET] [--launch SOCKET] [--recording FILE] [--test] [--live]
     vshell [--run DIR] --notify "ICON|TITLE|DETAIL"        show a card in the running shell
     vshell [--run DIR] --ctl COMMAND                       send a line to the socket and print the answer (test commands need --test)
   --test adds commands to the socket that the bench uses (see handle_test). */
#define _GNU_SOURCE
#include "shell.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static struct shell SH;
static volatile sig_atomic_t got_term;

void shell_log(const char *fmt, ...)
{
	char b[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	fprintf(stderr, "vshell: %s\n", b);
}

/* ---- menus, full screen ------------------------------------------------------------------------------------------------ */

void shell_close_menus(struct shell *sh, struct panel *except)
{
	if (sh->home.open && sh->home.p != except) home_close(sh);
	if (sh->quick.open && sh->quick.p != except) quick_close(sh);
	if (sh->ctx.open && sh->ctx.p != except) ctx_close(sh);
	ask_close(sh);
	preview_close(sh);
}

void shell_fullscreen(struct shell *sh, int active)
{
	sh->fullscreen = active;
	if (active && !sh->ask.open) shell_close_menus(sh, NULL);
	bar_autohide(sh);
}

/* ---- voidix_shell events ------------------------------------------------------------------------------------------------ */

static void vs_output(void *d, struct voidix_shell *vs, uint32_t w, uint32_t h, uint32_t scale)
{
	(void)vs;
	struct shell *sh = d;
	sh->W = (int)w;
	sh->H = (int)h;
	sh->scale = scale < 1 ? 1 : scale > 4 ? 4 : (int)scale;
}

static void vs_window(void *d, struct voidix_shell *vs, uint32_t id, const char *app_id, const char *title, uint32_t flags)
{
	(void)vs;
	window_event(d, id, app_id, title, flags);
}

static void vs_window_closed(void *d, struct voidix_shell *vs, uint32_t id)
{
	(void)vs;
	window_closed(d, id);
}

static void vs_fullscreen(void *d, struct voidix_shell *vs, uint32_t active)
{
	(void)vs;
	shell_fullscreen(d, active != 0);
}

static void vs_super_key(void *d, struct voidix_shell *vs)
{
	(void)vs;
	home_toggle(d);
}

static void vs_reveal(void *d, struct voidix_shell *vs, uint32_t inside)
{
	(void)vs;
	struct shell *sh = d;
	sh->bar.reveal_in = inside != 0;
}

static const struct voidix_shell_listener vs_listener = {
	.output = vs_output, .window = vs_window, .window_closed = vs_window_closed, .fullscreen = vs_fullscreen, .super_key = vs_super_key,
	.reveal = vs_reveal,
};

/* ---- the pointer ------------------------------------------------------------------------------------------------------- */

static struct panel *panel_of(struct wl_surface *s)
{
	return s ? wl_surface_get_user_data(s) : NULL;
}

static int swallow_release;                        /* the press that closed a menu is not passed on, nor is its release */

static void ptr_enter(void *d, struct wl_pointer *ptr, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
	(void)ptr; (void)serial;
	struct shell *sh = d;
	struct panel *p = panel_of(s);
	sh->ptr_panel = p;
	if (!p) return;
	p->ptr_in = 1;
	sh->ptr_x = wl_fixed_to_int(x);
	sh->ptr_y = wl_fixed_to_int(y);
	if (p->ops->enter) p->ops->enter(p, sh->ptr_x, sh->ptr_y);
}

static void ptr_leave(void *d, struct wl_pointer *ptr, uint32_t serial, struct wl_surface *s)
{
	(void)ptr; (void)serial;
	struct shell *sh = d;
	struct panel *p = panel_of(s);
	if (p) {
		p->ptr_in = 0;
		if (p->ops->leave) p->ops->leave(p);
	}
	if (sh->ptr_panel == p) sh->ptr_panel = NULL;
}

static void ptr_motion(void *d, struct wl_pointer *ptr, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
	(void)ptr; (void)time;
	struct shell *sh = d;
	sh->ptr_x = wl_fixed_to_int(x);
	sh->ptr_y = wl_fixed_to_int(y);
	struct panel *p = sh->ptr_panel;
	if (p && p->ops->motion) p->ops->motion(p, sh->ptr_x, sh->ptr_y);
}

static void ptr_button(void *d, struct wl_pointer *ptr, uint32_t serial, uint32_t time, uint32_t button, uint32_t state)
{
	(void)ptr; (void)serial; (void)time;
	struct shell *sh = d;
	struct panel *p = sh->ptr_panel;
	int down = state == WL_POINTER_BUTTON_STATE_PRESSED;
	if (!p) return;
	if (down && sh->ctx.open && p != sh->ctx.p) {          /* a click anywhere else only closes the right-click menu */
		ctx_close(sh);
		swallow_release = 1;
		return;
	}
	if (!down && swallow_release) { swallow_release = 0; return; }
	if (p->ops->button) p->ops->button(p, sh->ptr_x, sh->ptr_y, button, down);
}

static void ptr_axis(void *d, struct wl_pointer *ptr, uint32_t time, uint32_t axis, wl_fixed_t v)
{
	(void)ptr; (void)time;
	struct shell *sh = d;
	struct panel *p = sh->ptr_panel;
	if (p && axis == WL_POINTER_AXIS_VERTICAL_SCROLL && p->ops->axis) p->ops->axis(p, sh->ptr_x, sh->ptr_y, wl_fixed_to_double(v));
}

static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t source)
{
	(void)p;
	struct shell *sh = d;
	sh->scroll_wheel = source == WL_POINTER_AXIS_SOURCE_WHEEL;
}
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }

static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button, .axis = ptr_axis, .frame = ptr_frame,
	.axis_source = ptr_axis_source, .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

/* ---- the keyboard ---------------------------------------------------------------------------------------------------------- */

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t size)
{
	(void)d; (void)k; (void)fmt; (void)size;
	if (fd >= 0) close(fd);                                   /* "no keymap": raw key codes */
}

static void kb_enter(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s, struct wl_array *keys)
{
	(void)k; (void)serial; (void)keys;
	struct shell *sh = d;
	sh->kbd_panel = panel_of(s);
	sh->rep_code = 0;
}

static void kb_leave(void *d, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s)
{
	(void)k; (void)serial;
	struct shell *sh = d;
	if (sh->kbd_panel == panel_of(s)) sh->kbd_panel = NULL;
	sh->rep_code = 0;
}

/* Keys that go on repeating while they are held: editing and moving keys and everything that types a character. */
static int repeats(struct shell *sh, unsigned code)
{
	switch (code) {
	case KEY_BACKSPACE: case KEY_UP: case KEY_DOWN: case KEY_PAGEUP: case KEY_PAGEDOWN: return 1;
	case KEY_ESC: case KEY_ENTER: case KEY_KPENTER: case KEY_HOME: case KEY_END: return 0;
	}
	return !sh->mod_ctrl && !sh->mod_alt && vk_key_char(code, 0, 0, 0) != 0;
}

static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t code, uint32_t state)
{
	(void)k; (void)serial; (void)time;
	struct shell *sh = d;
	struct panel *p = sh->kbd_panel;
	if (!p) return;
	int down = state == WL_KEYBOARD_KEY_STATE_PRESSED;
	if (down) {
		if (p->ops->key) p->ops->key(p, code, 1);
		if (sh->kbd_panel == p && repeats(sh, code)) {
			sh->rep_code = code;
			sh->rep_at = now_ms() + sh->rep_delay;
		}
	} else {
		if (sh->rep_code == code) sh->rep_code = 0;
		if (p->ops->key) p->ops->key(p, code, 0);
	}
}

static void kb_modifiers(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp)
{
	(void)k; (void)serial; (void)lat; (void)grp;
	struct shell *sh = d;
	sh->mod_shift = !!(dep & 1);
	sh->mod_ctrl = !!(dep & 4);
	sh->mod_alt = !!(dep & 8);
	sh->mod_altgr = !!(dep & 128);
	sh->caps = !!(lock & 2);
}

static void kb_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay)
{
	(void)k;
	struct shell *sh = d;
	if (rate > 0) sh->rep_rate = rate < 100 ? rate : 100;
	if (delay > 0) sh->rep_delay = delay;
}

static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key, .modifiers = kb_modifiers, .repeat_info = kb_repeat,
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps)
{
	struct shell *sh = d;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !sh->ptr) {
		sh->ptr = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(sh->ptr, &ptr_listener, sh);
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !sh->kbd) {
		sh->kbd = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(sh->kbd, &kb_listener, sh);
	}
}

static void seat_name(void *d, struct wl_seat *seat, const char *name) { (void)d; (void)seat; (void)name; }

static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_name };

static void repeat_tick(struct shell *sh, long long now)
{
	if (!sh->rep_code) return;
	struct panel *p = sh->kbd_panel;
	if (!p || !p->ops->key) { sh->rep_code = 0; return; }
	int rate = sh->rep_rate > 0 ? sh->rep_rate : 25;
	int guard = 0;
	while (sh->rep_code && now >= sh->rep_at && guard++ < 8) {
		sh->rep_at += 1000 / rate;
		p->ops->key(p, sh->rep_code, 1);
		if (sh->kbd_panel != p) { sh->rep_code = 0; return; }
	}
	if (now >= sh->rep_at) sh->rep_at = now + 1000 / rate;
}

/* ---- registry ------------------------------------------------------------------------------------------------------------- */

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	struct shell *sh = d;
	if (!strcmp(iface, "wl_compositor")) sh->comp = wl_registry_bind(r, name, &wl_compositor_interface, ver < 4 ? ver : 4);
	else if (!strcmp(iface, "wl_shm")) sh->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "wl_seat")) {
		sh->seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 7 ? ver : 7);
		wl_seat_add_listener(sh->seat, &seat_listener, sh);
	} else if (!strcmp(iface, "voidix_shell")) {
		sh->vs = wl_registry_bind(r, name, &voidix_shell_interface, ver < 3 ? ver : 3);
		voidix_shell_add_listener(sh->vs, &vs_listener, sh);
	}
}

static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }

static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

/* ---- the socket for notifications ------------------------------------------------------------------------------------------ */

#define MAX_CLI 8
struct cli { int fd; char buf[640]; size_t len; long long born; };
static struct cli *clis[MAX_CLI];          /* made when one connects, freed when it is done (NULL: free) */

static void cli_close(int i)
{
	close(clis[i]->fd);
	free(clis[i]);
	clis[i] = NULL;
}

static int ctl_listen(struct shell *sh)
{
	char path[300];
	snprintf(path, sizeof path, "%s/ctl", sh->run_dir);
	mkdir(sh->run_dir, 0700);
	unlink(path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(path) >= sizeof a.sun_path) { close(fd); return -1; }
	strcpy(a.sun_path, path);
	mode_t old = umask(0177);
	int bad = bind(fd, (struct sockaddr *)&a, sizeof a) || listen(fd, 4);
	umask(old);
	if (bad) { close(fd); return -1; }
	return fd;
}

static void reply(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void reply(int fd, const char *fmt, ...)
{
	char b[1200];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	if (n > 0) { if (n > (int)sizeof b - 1) n = sizeof b - 1; (void)!send(fd, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT); }
}

/* Test commands (only with --test): state of the shell as text, and opening/closing the parts without the mouse. */
static void handle_test(struct shell *sh, int fd, const char *line)
{
	if (!strcmp(line, "home")) { home_toggle(sh); reply(fd, "ok\n"); }
	else if (!strcmp(line, "quick")) { quick_toggle(sh); reply(fd, "ok\n"); }
	else if (!strcmp(line, "closeall")) { shell_close_menus(sh, NULL); reply(fd, "ok\n"); }
	else if (!strcmp(line, "dump")) {
		struct bar *b = &sh->bar;
		reply(fd, "screen %d %d %d\nhome %d quick %d ctx %d fullscreen %d hidden %d\n", sh->W, sh->H, sh->scale, sh->home.open,
		      sh->quick.open, sh->ctx.open, sh->fullscreen, b->hidden);
		if (b->mid && b->right)
			reply(fd, "bar mid %d %d %d %d right %d %d %d %d\n", b->mid->x, b->mid->y, b->mid->w, b->mid->h, b->right->x, b->right->y,
			      b->right->w, b->right->h);
		for (int i = 0; i < b->nitems; i++) {
			struct bar_item *it = &b->items[i];
			int x, y, w, h;
			bar_item_rect(sh, i, &x, &y, &w, &h);
			reply(fd, "item %d kind %d app_id %s nwin %d focused %d pinned %d at %d %d %d %d\n", i, it->kind, it->app_id, it->nwin, it->focused,
			      it->pinned, x, y, w, h);
		}
		for (int i = 0; i < sh->npinned; i++) reply(fd, "pinned %s\n", sh->pinned[i]);
		for (int i = 0; i < sh->nwins; i++) {
			struct win *w = &sh->wins[i];
			if (w->used) reply(fd, "win %u app %s flags %u title %s\n", w->id, w->app_id, w->flags, w->title);
		}
		if (sh->ask.open || sh->ask.review)
			reply(fd, "ask %d restart %d n %d counting %d review %u at %d %d %d %d\n", sh->ask.open, sh->ask.restart, sh->ask.n, sh->ask.go_at != 0,
			      sh->ask.review, sh->ask.p->x, sh->ask.p->y, sh->ask.p->w, sh->ask.p->h);
		reply(fd, "homeq [%s] rows %d sel %d n %d\n", sh->home.query, sh->home.rows, sh->home.sel, sh->home.n);
		for (int i = 0; i < sh->home.n && i < 12; i++) reply(fd, "homerow %d %s\n", i, sh->apps[sh->home.list[i]].name);
		if (sh->ctx.open) reply(fd, "ctxrect %d %d %d %d\n", sh->ctx.p->x, sh->ctx.p->y, sh->ctx.p->w, sh->ctx.p->h);
		if (sh->home.open) reply(fd, "homerect %d %d %d %d\n", sh->home.p->x, sh->home.p->y, sh->home.p->w, sh->home.p->h);
		if (sh->quick.open) reply(fd, "quickrect %d %d %d %d\n", sh->quick.p->x, sh->quick.p->y, sh->quick.p->w, sh->quick.p->h);
		for (int i = 0; sh->ctx.open && i < sh->ctx.n; i++)
			reply(fd, "ctxitem %d %s\n", i, sh->ctx.item[i].separator ? "-" : sh->ctx.item[i].label);
		reply(fd, "cards %d expanded %d level %d [%s %d/%d] more %d\n", sh->cards.n, sh->cards.expanded, sh->cards.level && sh->cards.level->shown,
		      sh->cards.level_text, sh->cards.level_value, sh->cards.level_max, sh->cards.more && sh->cards.more->shown);
		for (int i = 0; i < sh->cards.n; i++) {
			struct card *c = &sh->cards.c[i];
			reply(fd, "card %d %s | %s | %s shown %d at %d %d h %d\n", i, c->icon, c->title, c->detail, c->p && c->p->shown,
			      c->p ? c->p->x : -1, c->p ? c->p->y : -1, c->h);
		}
		reply(fd, "power %d volume %d muted %d bright %d/%d airplane %d wifi %s\n", sh->have_power, sh->volume, sh->muted, sh->bright,
		      sh->bright_steps, sh->airplane, sh->wifi_state);
		reply(fd, "saver %d\n", sh->saver);
		reply(fd, "mic %d\n", sh->mic);
		reply(fd, "clock %s %s battery %d %d%%\n", sh->clock_time, sh->clock_date, sh->have_battery, sh->battery_pct);
	} else reply(fd, "error unknown test command\n");
}

static void handle_line(struct shell *sh, int fd, char *line)
{
	for (char *p = line; *p; p++) if ((unsigned char)*p < 32) *p = ' ';      /* control characters from outside are not drawn */
	if (!strncmp(line, "notify ", 7)) {
		char *icon = line + 7, *title = strchr(icon, '|');
		if (!title) { reply(fd, "error format: ICON|TITLE|DETAIL\n"); return; }
		*title++ = 0;
		char *detail = strchr(title, '|');
		if (detail) *detail++ = 0;
		cards_notify(sh, icon, title, detail ? detail : "");
		reply(fd, "ok\n");
	} else if (sh->test) handle_test(sh, fd, line);
	else reply(fd, "error unknown command\n");
}

static void clis_accept(struct shell *sh, int lfd)
{
	(void)sh;
	int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (fd < 0) return;
	for (int i = 0; i < MAX_CLI; i++)
		if (!clis[i]) {
			if (!(clis[i] = malloc(sizeof *clis[i]))) break;
			clis[i]->fd = fd; clis[i]->len = 0; clis[i]->born = now_ms();
			return;
		}
	close(fd);
}

static void cli_read(struct shell *sh, int i)
{
	struct cli *c = clis[i];
	ssize_t n = recv(c->fd, c->buf + c->len, sizeof c->buf - 1 - c->len, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { cli_close(i); return; }
	if (n < 0) return;
	c->len += (size_t)n;
	c->buf[c->len] = 0;
	char *nl = memchr(c->buf, '\n', c->len);
	if (!nl && c->len >= sizeof c->buf - 1) { reply(c->fd, "error line too long\n"); cli_close(i); return; }
	if (!nl) return;
	*nl = 0;
	handle_line(sh, c->fd, c->buf);
	cli_close(i);                                          /* one command per connection */
}

/* ---- client mode: vshell --notify ----------------------------------------------------------------------------------------- */

/* From the USB stick: the installer opens by itself, once. The mark stays in run_dir when the shell is started again. */
static void open_installer(struct shell *sh)
{
	char p[300];
	int a = app_index(sh, "installer");
	if (a < 0) return;
	snprintf(p, sizeof p, "%s/installer-opened", sh->run_dir);
	int fd = open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0) return;
	close(fd);
	if (launch_app_now(sh, &sh->apps[a])) {      /* (without the question about the internet: it does not use it) */ shell_log("the installer could not be opened"); unlink(p); }
}

static int ctl_client(const char *run_dir, const char *line)
{
	char path[300], msg[700], ans[1300];
	snprintf(path, sizeof path, "%s/ctl", run_dir);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (fd < 0) return 1;
	if (strlen(path) >= sizeof a.sun_path) { close(fd); return 1; }
	strcpy(a.sun_path, path);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { fprintf(stderr, "vshell: no shell to talk to (%s)\n", strerror(errno)); close(fd); return 1; }
	struct timeval tv = { 2, 0 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	int n = snprintf(msg, sizeof msg, "%.600s\n", line);
	if (send(fd, msg, (size_t)n, MSG_NOSIGNAL) != n) { close(fd); return 1; }
	int bad = 1;
	ssize_t r;
	size_t total = 0;
	while ((r = recv(fd, ans, sizeof ans - 1, 0)) > 0) {
		ans[r] = 0;
		if (!total) bad = !strncmp(ans, "error", 5);
		total += (size_t)r;
		fputs(ans, stdout);
	}
	close(fd);
	fflush(stdout);
	return total && !bad ? 0 : 1;
}

/* ---- main ------------------------------------------------------------------------------------------------------------------- */

static void on_term(int sig) { (void)sig; got_term = 1; }

int main(int argc, char **argv)
{
	struct shell *sh = &SH;
	sh->font_dir = "/usr/share/fonts/inter";
	sh->apps_dir = "/usr/share/apps";
	sh->addons_dir = "/var/apps";
	sh->state_dir = "/var/lib/vshell";
	sh->look_dir = LOOK_DIR;
	sh->look_fd = -1;
	sh->run_dir = "/run/vshell";
	sh->sys_dir = "/sys";
	sh->power_path = "/run/vpower/shell";
	sh->launch_path = "/run/vinit/apps";
	sh->rep_rate = 25;
	sh->rep_delay = 600;
	const char *notify = NULL, *ctl = NULL;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		int more = i + 1 < argc;
		if (!strcmp(a, "--fonts") && more) sh->font_dir = argv[++i];
		else if (!strcmp(a, "--apps") && more) { sh->apps_dir = argv[++i]; sh->addons_dir = "/nowhere"; }      /* a test: only these, and --addons after it */
		else if (!strcmp(a, "--addons") && more) sh->addons_dir = argv[++i];
		else if (!strcmp(a, "--state") && more) sh->state_dir = argv[++i];
		else if (!strcmp(a, "--look") && more) sh->look_dir = argv[++i];
		else if (!strcmp(a, "--run") && more) sh->run_dir = argv[++i];
		else if (!strcmp(a, "--sys") && more) sh->sys_dir = argv[++i];
		else if (!strcmp(a, "--power") && more) sh->power_path = argv[++i];
		else if (!strcmp(a, "--launch") && more) sh->launch_path = argv[++i];
		else if (!strcmp(a, "--recording") && more) sh->rec_path = argv[++i];
		else if (!strcmp(a, "--notify") && more) notify = argv[++i];
		else if (!strcmp(a, "--ctl") && more) ctl = argv[++i];
		else if (!strcmp(a, "--test")) sh->test = 1;
		else if (!strcmp(a, "--live")) sh->live = 1;
		else { fprintf(stderr, "usage: vshell [--fonts DIR] [--apps DIR] [--addons DIR] [--state DIR] [--run DIR] [--sys DIR] [--power SOCKET] [--launch SOCKET] [--recording FILE] [--look DIR] [--test]\n"
		                       "       vshell [--run DIR] --notify \"ICON|TITLE|DETAIL\"       (with --ctl COMMAND: the bench's commands, shell started with --test)\n"); return 2; }
	}
	if (notify) {
		char line[700];
		snprintf(line, sizeof line, "notify %.600s", notify);
		return ctl_client(sh->run_dir, line);
	}
	if (ctl) return ctl_client(sh->run_dir, ctl);

	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_term };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	if (access(LIVE_FILE, F_OK) == 0) sh->live = 1;

	battery_begin(sh);
	sh->font = vk_font_open(sh->font_dir);
	if (!sh->font) { shell_log("cannot open the Inter fonts in %s", sh->font_dir); return 1; }
	/* Started by process 1 next to the compositor: it has no XDG_RUNTIME_DIR, and the compositor may still be starting
	   (the screen is handed over first), so try for a while. */
	if (!getenv("XDG_RUNTIME_DIR")) setenv("XDG_RUNTIME_DIR", "/run/vcomp", 1);
	if (!getenv("WAYLAND_DISPLAY")) setenv("WAYLAND_DISPLAY", "wayland-0", 1);
	for (int tries = 0; !(sh->dpy = wl_display_connect(NULL)) && tries < 280 && !got_term; tries++) {
		if (tries == 0) shell_log("waiting for the compositor");
		usleep(tries < 200 ? 10000 : 250000);       /* it is usually there within half a second; 22 s at most */
	}
	if (!sh->dpy) { shell_log("cannot connect to the compositor"); return 1; }
	sh->reg = wl_display_get_registry(sh->dpy);
	wl_registry_add_listener(sh->reg, &reg_listener, sh);
	wl_display_roundtrip(sh->dpy);
	if (!sh->comp || !sh->shm || !sh->seat || !sh->vs) { shell_log("the compositor does not offer what the shell needs (voidix_shell?)"); return 1; }
	wl_display_roundtrip(sh->dpy);                      /* output, the windows that exist, the seat's capabilities */
	wl_display_roundtrip(sh->dpy);
	if (sh->W < 100 || sh->H < 100) { shell_log("no screen size from the compositor"); return 1; }

	data_init(sh);
	look_init(sh);
	bar_init(sh);
	home_init(sh);
	quick_init(sh);
	ctx_init(sh);                                       /* made after the other menus so that it is above them */
	ask_init(sh);
	cards_init(sh);
	voidix_shell_set_reserved(sh->vs, (uint32_t)shell_reserved(sh));
	power_connect(sh);
	int lfd = ctl_listen(sh);
	if (lfd < 0) shell_log("cannot make the socket in %s (%s): notifications will not work", sh->run_dir, strerror(errno));
	sh->running = 1;
	if (sh->live) open_installer(sh);
	printf("vshell: ready %dx%d scale %d\n", sh->W, sh->H, sh->scale);
	fflush(stdout);

	while (sh->running && !got_term) {
		wl_display_dispatch_pending(sh->dpy);
		bar_autohide(sh);
		panel_flush_all(sh);
		int fl = wl_display_flush(sh->dpy);
		if (fl < 0 && errno != EAGAIN) break;
		if (wl_display_prepare_read(sh->dpy) != 0) continue;

		struct pollfd pf[8 + MAX_CLI + MAX_LAUNCHES];
		int ln_i[MAX_LAUNCHES];
		int np = 0, wl_i, pw_i = -1, ls_i = -1, rc_i = -1, ck_i = -1, lk_i = -1, ue_i = -1, ba_i = -1, cl_i[MAX_CLI];
		pf[wl_i = np++] = (struct pollfd){ .fd = wl_display_get_fd(sh->dpy), .events = POLLIN | (fl < 0 ? POLLOUT : 0) };
		if (sh->power_fd >= 0) pf[pw_i = np++] = (struct pollfd){ .fd = sh->power_fd, .events = POLLIN };
		if (lfd >= 0) pf[ls_i = np++] = (struct pollfd){ .fd = lfd, .events = POLLIN };
		if (sh->rec_fd >= 0) pf[rc_i = np++] = (struct pollfd){ .fd = sh->rec_fd, .events = POLLIN };
		if (sh->clock_fd >= 0) pf[ck_i = np++] = (struct pollfd){ .fd = sh->clock_fd, .events = POLLIN };
		if (sh->look_fd >= 0) pf[lk_i = np++] = (struct pollfd){ .fd = sh->look_fd, .events = POLLIN };
		if (sh->ue_fd >= 0) pf[ue_i = np++] = (struct pollfd){ .fd = sh->ue_fd, .events = POLLIN };
		if (sh->bat_fd >= 0) pf[ba_i = np++] = (struct pollfd){ .fd = sh->bat_fd, .events = POLLIN };
		for (int i = 0; i < MAX_CLI; i++) {
			cl_i[i] = -1;
			if (clis[i]) pf[cl_i[i] = np++] = (struct pollfd){ .fd = clis[i]->fd, .events = POLLIN };
		}
		np = launches_pollfds(sh, pf, ln_i, np);
		long long now = now_ms(), dl = data_next_deadline(sh);
		if (launches_deadline(sh) < dl) dl = launches_deadline(sh);
		long long c = cards_next_deadline(sh);
		if (c < dl) dl = c;
		c = preview_next_deadline(sh);
		if (c < dl) dl = c;
		c = ask_next_deadline(sh);
		if (c < dl) dl = c;
		if (sh->rep_code && sh->rep_at < dl) dl = sh->rep_at;
		for (int i = 0; i < MAX_CLI; i++) if (clis[i] && clis[i]->born + 2000 < dl) dl = clis[i]->born + 2000;
		/* With nothing due the shell sleeps until something happens (it used to wake once a minute at least). */
		long long wait = dl >= (1LL << 59) ? -1 : dl - now < 0 ? 0 : dl - now > 3600000 ? 3600000 : dl - now;
		int r = poll(pf, (nfds_t)np, (int)wait);
		if (r > 0 && (pf[wl_i].revents & (POLLIN | POLLERR | POLLHUP))) {
			if (wl_display_read_events(sh->dpy) < 0) break;
		} else wl_display_cancel_read(sh->dpy);
		if (r > 0 && (pf[wl_i].revents & (POLLERR | POLLHUP)) && !(pf[wl_i].revents & POLLIN)) break;
		if (wl_display_dispatch_pending(sh->dpy) < 0) break;

		if (r > 0) {
			if (pw_i >= 0 && (pf[pw_i].revents & (POLLIN | POLLHUP | POLLERR))) power_read(sh);
			if (ls_i >= 0 && (pf[ls_i].revents & POLLIN)) clis_accept(sh, lfd);
			if (rc_i >= 0 && (pf[rc_i].revents & POLLIN)) rec_event(sh);
			if (ck_i >= 0 && (pf[ck_i].revents & POLLIN)) clock_event(sh);
			if (lk_i >= 0 && (pf[lk_i].revents & POLLIN)) look_event(sh);
			if (ba_i >= 0 && pf[ba_i].revents) battery_answer(sh);
			if (ue_i >= 0 && (pf[ue_i].revents & POLLIN)) battery_event(sh);
			launches_events(sh, pf, ln_i);
			for (int i = 0; i < MAX_CLI; i++)
				if (cl_i[i] >= 0 && clis[i] && (pf[cl_i[i]].revents & (POLLIN | POLLHUP | POLLERR))) cli_read(sh, i);
		}
		now = now_ms();
		for (int i = 0; i < MAX_CLI; i++)
			if (clis[i] && now >= clis[i]->born + 2000) cli_close(i);       /* a client that says nothing */
		data_tick(sh, now);
		launches_tick(sh, now);
		cards_tick(sh, now);
		preview_tick(sh, now);
		ask_tick(sh, now);
		repeat_tick(sh, now);
	}
	int err = wl_display_get_error(sh->dpy);
	if (err == EPROTO) {
		const struct wl_interface *itf = NULL;
		uint32_t id = 0, code = wl_display_get_protocol_error(sh->dpy, &itf, &id);
		shell_log("the compositor refused something: protocol error %u on %s", code, itf ? itf->name : "?");
		return 1;
	}
	if (err) shell_log("the compositor went away (%s)", strerror(err));       /* it ended: nothing wrong on this side */
	return 0;
}
