/* What vterm does when it starts: the desktop takes the screen a moment later, so the terminal is not drawn and no shell is started;
   but it must come up when there is no desktop, no vpower, or something went wrong. vterm's own main(), a stand-in for the screen
   and the keyboards, and a stand-in for vpower in a mount namespace of each test's own (root; nothing outside changes).
   Build and run: start-wait.sh */
#define DESKTOP_FILE "/run/vpower/desktop-expected"
#define main vterm_main
#include "../../core/vterm/main.c"
#undef main
#include <sched.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>

static struct seen { long long t0, opened_at, bash_at; int hidden, shown, locked; } *seen;

int __wrap_screen_open(struct screen *s, int wait_ms)
{
	(void)wait_ms;
	memset(s, 0, sizeof *s);
	s->fd = open("/dev/null", O_RDWR);
	s->width = 1280; s->height = 800;
	snprintf(s->driver, sizeof s->driver, "test");
	s->pix = calloc((size_t)s->width * s->height, 4);
	if (!seen->opened_at) seen->opened_at = now_ms();
	return 0;
}
int __wrap_screen_flush(struct screen *s) { (void)s; return 0; }
void __wrap_screen_close(struct screen *s, int keep) { (void)keep; free(s->pix); s->pix = NULL; close(s->fd); s->fd = -1; }
int __wrap_kbd_open(struct kbd *k, int grab) { memset(k, 0, sizeof *k); k->grab = grab; k->watch = -1; return -1; }
int __real_execl(const char *path, const char *arg, ...);
int __wrap_execl(const char *path, const char *arg, ...) { (void)path; (void)arg; seen->bash_at = now_ms(); for (;;) pause(); }

struct test {
	const char *name;
	int desktop, listen_ms;                /* the desktop is expected; vpower listens after this long (-1: never) */
	int say_ms; const char *say;           /* what it says, and when after the connection */
	int run_ms;
	int open_min, open_max;                /* when the display must be opened (-1: never) */
	const char *answer;                    /* what vterm must have answered (NULL: nothing) */
} tests[] = {
	{ "the desktop comes: nothing is drawn, no shell is started", 1, 0, 150, "hide\n", 4000, -1, -1, "hidden" },
	{ "vpower starts later than the terminal", 1, 120, 300, "hide\n", 4000, -1, -1, "hidden" },
	{ "the desktop never comes: the terminal after 3 s", 1, 0, -1, "", 4000, 2900, 3300, NULL },
	{ "no vpower: the terminal after 1 s", 1, -1, -1, "", 2500, 900, 1300, NULL },
	{ "no desktop on this computer: the terminal after 0.3 s, as before", 0, 0, -1, "", 1500, 250, 500, NULL },
	{ "no desktop and no vpower: at once", 0, -1, -1, "", 700, 0, 150, NULL },
	{ "the desktop crashed while starting: at once, with the bar", 1, 0, 200, "crash 1 5\n", 1500, 150, 450, NULL },
	{ "vpower started again while the screen was locked: the lock screen at once", 1, 0, 100, "lock\nhide\n", 1500, 50, 400, "locked" },
};

static int run(struct test *x)
{
	seen = mmap(NULL, sizeof *seen, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (unshare(CLONE_NEWNS) || mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) { perror("namespace"); return 1; }
	mkdir("/run/vpower", 0755);
	if (mount("t", "/run/vpower", "tmpfs", 0, NULL)) { perror("/run/vpower"); return 1; }
	if (x->desktop) close(open(DESKTOP_FILE, O_CREAT | O_WRONLY, 0644));
	int ls = socket(AF_UNIX, SOCK_STREAM, 0), c = -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/run/vpower/vterm" };
	if (!x->listen_ms && (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 2))) return 1;
	seen->t0 = now_ms();
	pid_t p = fork();
	if (!p) { setsid(); freopen("/dev/null", "w", stderr); _exit(vterm_main()); }
	char got[400] = "";
	long long con = 0;
	int said = 0, listening = !x->listen_ms;
	for (long long t; (t = now_ms() - seen->t0) < x->run_ms;) {
		if (!listening && x->listen_ms > 0 && t >= x->listen_ms) { listening = 1; if (bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 2)) return 1; }
		struct pollfd pf = { .fd = c >= 0 ? c : listening ? ls : -1, .events = POLLIN };
		if (poll(&pf, 1, 10) > 0) {
			if (c < 0) { c = accept(ls, NULL, NULL); con = now_ms(); }
			else { size_t n = strlen(got); ssize_t r = recv(c, got + n, sizeof got - 1 - n, 0); if (r <= 0) c = -1; else got[n + (size_t)r] = 0; }
		}
		if (c >= 0 && !said && x->say_ms >= 0 && now_ms() - con >= x->say_ms) { said = 1; send(c, x->say, strlen(x->say), MSG_NOSIGNAL); }
	}
	int alive = waitpid(p, NULL, WNOHANG) == 0;
	kill(-p, SIGKILL);
	long long at = seen->opened_at ? seen->opened_at - seen->t0 : -1;
	int ok = alive && (x->open_min < 0 ? at < 0 && !seen->bash_at : at >= x->open_min && at <= x->open_max && seen->bash_at) &&
	         (x->answer ? strstr(got, x->answer) != NULL : !strstr(got, "hidden"));
	printf("%s  %s%s\n", ok ? "PASS" : "FAIL", x->name, "");
	if (!ok) printf("      alive %d, display after %lld ms, shell %s, answers \"%s\"\n", alive, at, seen->bash_at ? "started" : "no", got);
	return !ok;
}

int main(void)
{
	int n = sizeof tests / sizeof *tests, bad = 0;
	for (int i = 0; i < n; i++) if (!fork()) exit(run(&tests[i]));
	for (int st; wait(&st) > 0;) bad += st != 0;
	printf("%d/%d passed\n", n - bad, n);
	return bad != 0;
}
