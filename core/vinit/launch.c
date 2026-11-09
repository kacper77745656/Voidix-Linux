/* launch.c: starting apps for the desktop shell. The socket /run/vinit/apps takes one line, "launch ID", and answers one line:
   "ok" or "error REASON". ID names a description file /usr/share/apps/ID.app (written by the packages, see apps in
   BLUEPRINT); its `command` line is what is started.
   Asked by root (the desktop shell): the app is started through /usr/lib/voidix/vapp (milestone 9), which gives it its own
   user, control group (CPU budget, freezing, ending) and sandbox. Asked by anyone else: the app runs as the user who asked
   (the uid and gid the kernel reports for the connection), never with more rights than that: a description file cannot
   make anyone more powerful, it can only name a program the asker could have started anyway.

   Process 1 does very little here: it checks the name, forks and answers. Reading and understanding the description file
   happens in the child, after it has dropped to the asker's rights. */
#define _GNU_SOURCE
#include "vinit.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_PER_SECOND 20
#define VAPP "/usr/lib/voidix/vapp"

static const char *apps_dir = "/usr/share/apps";

#define MAX_WAITING 8
static struct waiting { int c, ep; long long until; char why[160]; } waiting[MAX_WAITING] = {
	{ -1, -1, 0, "" }, { -1, -1, 0, "" }, { -1, -1, 0, "" }, { -1, -1, 0, "" },
	{ -1, -1, 0, "" }, { -1, -1, 0, "" }, { -1, -1, 0, "" }, { -1, -1, 0, "" } };

int launch_listen(const char *path, const char *dir)
{
	if (dir) apps_dir = dir;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(path) >= sizeof a.sun_path) { close(fd); return -1; }
	strcpy(a.sun_path, path);
	unlink(path);
	mode_t old = umask(0);
	int bad = bind(fd, (struct sockaddr *)&a, sizeof a) || listen(fd, 8);
	umask(old);
	if (bad) { close(fd); return -1; }
	chmod(path, 0666);                     /* anyone may ask: the app gets the asker's own rights */
	return fd;
}

static int valid_id(const char *s)
{
	size_t n = strlen(s);
	if (!n || n > 63 || s[0] == '.') return 0;
	for (size_t i = 0; i < n; i++)
		if (!(isalnum((unsigned char)s[i]) || s[i] == '-' || s[i] == '_' || s[i] == '.')) return 0;
	return 1;
}

static void trim(char *s)
{
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
	char *p = s;
	while (*p && isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

/* In the child: become the asker, read the file, run the command. Never returns; if it cannot, it writes why to `err`. */
static void child(const struct ucred *cr, const char *id, const char *file, int err)
{
	sigset_t all;
	sigfillset(&all);
	sigprocmask(SIG_UNBLOCK, &all, NULL);
	setsid();
	int null = open("/dev/null", O_RDWR);
	if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); if (null > 2) close(null); }
	if (cr->uid == 0 && access(VAPP, X_OK) == 0) {        /* the shell: through the app sandbox; errors come back on fd 3 */
		if (err == 3) fcntl(3, F_SETFD, 0);                /* keep it across exec (dup2 onto itself would not) */
		else if (dup2(err, 3) < 0) { dprintf(err, "no resources"); _exit(126); }
		char *argv[] = { VAPP, (char *)id, (char *)file, NULL };      /* file NULL: no argument */
		char *env[] = { "PATH=/usr/bin", NULL };
		execve(VAPP, argv, env);
		dprintf(3, "cannot run %s: %s", VAPP, strerror(errno));
		_exit(127);
	}
	struct passwd *pw = getpwuid(cr->uid);
	if (setgroups(0, NULL) || setgid(cr->gid) || setuid(cr->uid)) { dprintf(err, "cannot switch to your rights"); _exit(126); }
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);

	char path[300];
	snprintf(path, sizeof path, "%s/%s.app", apps_dir, id);
	FILE *f = fopen(path, "r");
	if (!f) { dprintf(err, "no app %s", id); _exit(127); }
	char line[600], command[512] = "";
	int lines = 0;
	while (fgets(line, sizeof line, f) && lines++ < 64) {
		char *hash = strchr(line, '#');
		if (hash && (hash == line || isspace((unsigned char)hash[-1]))) *hash = 0;
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq = 0;
		char *key = line, *val = eq + 1;
		trim(key);
		trim(val);
		if (!strcmp(key, "command")) snprintf(command, sizeof command, "%s", val);
	}
	fclose(f);
	if (command[0] != '/') { dprintf(err, "the command of %s is missing or not a full path", id); _exit(127); }

	char home[300], user[80], *argv[32];
	snprintf(home, sizeof home, "HOME=%s", pw ? pw->pw_dir : "/");
	snprintf(user, sizeof user, "USER=%s", pw ? pw->pw_name : "?");
	char *env[] = { "PATH=/usr/bin", "LANG=en_GB.UTF-8", "TZ=" TIMEZONE, home, user, "XDG_RUNTIME_DIR=/run/vcomp", "WAYLAND_DISPLAY=wayland-0", NULL };
	int na = split_args(command, argv, 30);
	if (file) { argv[na++] = (char *)file; argv[na] = NULL; }
	if (chdir(pw ? pw->pw_dir : "/")) { if (chdir("/")) {} }
	execve(argv[0], argv, env);
	dprintf(err, "cannot run %s: %s", argv[0], strerror(errno));
	_exit(127);
}

static void answer(int c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void answer(int c, const char *fmt, ...)
{
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	if (n > 0) { b[n++] = '\n'; (void)!send(c, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT); }
}

/* One connection: read the request, start the app, answer. Called when the listening socket is readable. */
void launch_serve(int lfd)
{
	static long long window_start;
	static int in_window;
	int c = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
	if (c < 0) return;
	struct ucred cr;
	socklen_t l = sizeof cr;
	if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &l)) { close(c); return; }
	struct pollfd pf = { .fd = c, .events = POLLIN };
	char buf[480] = "";
	ssize_t n = 0;
	if (poll(&pf, 1, 300) > 0) n = recv(c, buf, sizeof buf - 1, MSG_DONTWAIT);
	if (n <= 0) { close(c); return; }
	buf[n] = 0;
	char *nl = strchr(buf, '\n');
	if (nl) *nl = 0;
	/* "launch ID" or "launch ID /full/path/of/a/file/to/open" */
	char *file = NULL;
	if (strncmp(buf, "launch ", 7)) { answer(c, "error bad request"); close(c); return; }
	char *sp = strchr(buf + 7, ' ');
	if (sp) {
		*sp = 0;
		file = sp + 1;
		size_t fl = strlen(file);
		int bad = file[0] != '/' || fl > 400;
		for (size_t i = 0; i < fl && !bad; i++) if ((unsigned char)file[i] < 32) bad = 1;
		if (bad) { answer(c, "error bad request"); close(c); return; }
	}
	if (!valid_id(buf + 7)) { answer(c, "error bad request"); close(c); return; }

	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	long long now = t.tv_sec * 1000LL + t.tv_nsec / 1000000;
	if (now - window_start > 1000) { window_start = now; in_window = 0; }
	if (++in_window > MAX_PER_SECOND) { answer(c, "error too many requests"); close(c); return; }

	int ep[2];
	if (pipe2(ep, O_CLOEXEC)) { answer(c, "error no resources"); close(c); return; }
	int slot = -1;
	for (int i = 0; i < MAX_WAITING; i++) if (waiting[i].c < 0) { slot = i; break; }
	if (slot < 0) { close(ep[0]); close(ep[1]); answer(c, "error too many requests"); close(c); return; }
	pid_t pid = fork();
	if (pid < 0) { close(ep[0]); close(ep[1]); answer(c, "error no resources"); close(c); return; }
	if (pid == 0) {
		close(c);
		child(&cr, buf + 7, file, ep[1]);
	}
	close(ep[1]);
	/* The pipe closes when the program starts (close-on-exec): silence is success; text is the reason it failed. Process 1
	   does not wait for it here: the main loop watches the pipe (launch_pollfds) and answers then, or after 0.5 s. */
	fcntl(ep[0], F_SETFL, O_NONBLOCK);
	waiting[slot] = (struct waiting){ c, ep[0], now + 500, "" };
}

static void finish(struct waiting *w)
{
	if (w->why[0]) answer(w->c, "error %s", w->why);
	else answer(w->c, "ok");
	close(w->c);
	close(w->ep);
	w->c = w->ep = -1;
}

int launch_pollfds(struct pollfd *p, int max)
{
	int n = 0;
	for (int i = 0; i < MAX_WAITING && n < max; i++)
		if (waiting[i].c >= 0) p[n++] = (struct pollfd){ .fd = waiting[i].ep, .events = POLLIN };
	return n;
}

void launch_events(void)
{
	for (int i = 0; i < MAX_WAITING; i++) {
		struct waiting *w = &waiting[i];
		if (w->c < 0) continue;
		size_t have = strlen(w->why);
		ssize_t r = read(w->ep, w->why + have, sizeof w->why - 1 - have);
		if (r > 0) { w->why[have + r] = 0; continue; }   /* more may follow until the pipe closes */
		if (r == 0 || (r < 0 && errno != EAGAIN)) finish(w);
	}
}

long long launch_deadline(void)
{
	long long d = -1;
	for (int i = 0; i < MAX_WAITING; i++) if (waiting[i].c >= 0 && (d < 0 || waiting[i].until < d)) d = waiting[i].until;
	return d;
}

void launch_timeouts(long long now)
{
	for (int i = 0; i < MAX_WAITING; i++) if (waiting[i].c >= 0 && now >= waiting[i].until) finish(&waiting[i]);
}
