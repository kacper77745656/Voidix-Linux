/* A log for finding problems: /run/vcomp-debug.log. OFF unless the file /etc/voidix/vcomp-debug exists when the compositor
   starts (review 2026-11: it used to be always on; it holds window titles, and watching for ended processes woke the
   compositor ten times a second after every app that closed). When on, it records how scrolling went (each scroll from start
   to stop, and where it was sent), every freeze and thaw of an app, and how long apps take to end after they are asked to
   close a window. The same switch turns on the "vcomp: wm ..." lines on the standard error output (every move and state
   change of a window, with its title; the test benches read them): without it no window title is ever written to the system
   log. At most DBG_MAX_LINES lines, so it can never fill the memory (/run is in memory); after that it says it is full and
   writes nothing more. Times are seconds since vcomp started. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define DBG_MAX_LINES 3000
#define DBG_MAX_WATCH 16

static FILE *lf;
static int lines, opened;
static double t0;
static int enabled = -1;                  /* -1: not looked yet */

int dbg_on(void)
{
	if (enabled < 0) enabled = access("/etc/voidix/vcomp-debug", F_OK) == 0;
	return enabled;
}

void srv_set_debug(int on) { enabled = on ? 1 : 0; }

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* May a line that an app can cause as often as it likes go to the system log? At most 10 such lines a minute, so no app can
   flood the log (which is copied to the disk). */
int log_allowed(void)
{
	static double window_start;
	static int count;
	double t = now_s();
	if (t - window_start >= 60) { window_start = t; count = 0; }
	return count++ < 10;
}

void dbg(const char *fmt, ...)
{
	if (!dbg_on()) return;
	if (!opened) {
		const char *path = getenv("VCOMP_DEBUG_LOG");                     /* (for tests) */
		opened = 1; t0 = now_s();
		lf = fopen(path && path[0] ? path : "/run/vcomp-debug.log", "w");
	}
	if (!lf || lines > DBG_MAX_LINES) return;
	if (lines++ == DBG_MAX_LINES) { fprintf(lf, "(log full)\n"); fflush(lf); return; }
	fprintf(lf, "[%8.3f] ", now_s() - t0);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(lf, fmt, ap);
	va_end(ap);
	fputc('\n', lf);
	fflush(lf);
}

/* ---- apps: connected, disconnected, process gone ---------------------------------- */

struct dbg_client { struct wl_listener destroy; pid_t pid; double since; };
static struct { pid_t pid; double since; } watch[DBG_MAX_WATCH];

static void client_destroyed(struct wl_listener *l, void *data)
{
	(void)data;
	struct dbg_client *c = wl_container_of(l, c, destroy);
	double t = now_s();
	dbg("app pid %d disconnected (it was connected %.1f s)", (int)c->pid, t - c->since);
	int i;
	for (i = 0; i < DBG_MAX_WATCH && watch[i].pid != c->pid; i++) ;
	if (i == DBG_MAX_WATCH)                                  /* not watched yet */
		for (i = 0; i < DBG_MAX_WATCH; i++)
			if (!watch[i].pid) { watch[i].pid = c->pid; watch[i].since = t; break; }
	wl_list_remove(&l->link);
	free(c);
}

static void client_created(struct wl_listener *l, void *data)
{
	(void)l;
	struct wl_client *client = data;
	struct dbg_client *c = calloc(1, sizeof *c);
	if (!c) return;
	uid_t uid; gid_t gid;
	wl_client_get_credentials(client, &c->pid, &uid, &gid);
	c->since = now_s();
	for (int i = 0; i < DBG_MAX_WATCH; i++)                  /* it connected again: it is not ending */
		if (watch[i].pid == c->pid) watch[i].pid = 0;
	c->destroy.notify = client_destroyed;
	wl_client_add_destroy_listener(client, &c->destroy);
	dbg("app pid %d connected", (int)c->pid);
}

static struct wl_listener created_listener = { .notify = client_created };

void dbg_init(struct srv *s)
{
	if (!dbg_on()) return;                    /* nothing is watched, nothing is written */
	dbg("vcomp started");
	wl_display_add_client_created_listener(s->display, &created_listener);
}

/* How soon dbg_tick wants to run again: every 100 ms while a process that disconnected is being watched, else never. */
long dbg_next_ms(void)
{
	for (int i = 0; i < DBG_MAX_WATCH; i++) if (watch[i].pid) return 100;
	return -1;
}

/* Called after every event (srv_tick): has a process that disconnected really ended? */
void dbg_tick(void)
{
	double t = now_s();
	for (int i = 0; i < DBG_MAX_WATCH; i++) {
		if (!watch[i].pid) continue;
		if (kill(watch[i].pid, 0) < 0 && errno == ESRCH) {
			dbg("process %d has ended, %.1f s after it disconnected", (int)watch[i].pid, t - watch[i].since);
			watch[i].pid = 0;
		} else if (t - watch[i].since > 120) {
			dbg("process %d is still running 120 s after it disconnected", (int)watch[i].pid);
			watch[i].pid = 0;
		}
	}
}
