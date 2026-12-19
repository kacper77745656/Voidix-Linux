/* apps.c: the app rules of milestone 9 that need to know about windows. Every app started from the
   desktop runs in its own control group /sys/fs/cgroup/apps/ID (made by vapp) and, unless it is one of Voidix's own, as
   its own user. The compositor knows which app a window belongs to from the user the kernel reports for the connection
   (vapp keeps the list of users, /var/lib/voidix/apps/uids), which an app cannot fake; for Voidix's own apps (root) it
   reads the group of the process that connected (/proc/PID/cgroup). Before the review of 2026-11 only the process was
   looked at: an app that let a short-lived child process make the connection counted as "not an app", and was then
   never frozen and never ended.
     - Freezing: an app whose windows are all minimised, or while the screen is away (lock screen, rescue terminal), is
       frozen (cgroup.freeze), so it uses no processor at all. It thaws the moment one of its windows is restored (or the
       screen comes back). A window that is only covered by other windows does not freeze its app. Not frozen: apps playing sound, Screen Recorder during capture, and apps listed in
       /etc/voidix/background ("may run in background", set in the Settings app later; one app id per line).
     - Ending: when an app's last window closes, it gets 5 seconds; then its whole group is ended (cgroup.kill), so every
       process it started ends with it, helpers included.
   While an app is frozen the compositor sends it nothing it would have to answer (no frame callbacks, no pings), so it is
   neither marked "not responding" nor disconnected for a full message buffer.
   For tests: VCOMP_APPS_CGROUP (default /sys/fs/cgroup/apps), VCOMP_BACKGROUND (default /etc/voidix/background). */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "../vkit/vk_grow.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define GRACE_MS 5000          /* last window closed -> ended */
#define HIDE_MS 400            /* hidden this long before freezing (no freeze/thaw flicker while windows move) */

struct app {
	char id[64];
	int used;
	int frozen;
	uint32_t thawed_at;          /* seat_now when it was last thawed (the frame watch counts from there) */
	int had_windows;
	long long hidden_since;     /* 0 = not hidden */
	long long nowin_since;      /* 0 = has windows */
	int nowin_holder;           /* the sandbox (its process in /run/vapp/ID.pid) when the last window closed */
	int nclients;               /* connections to the compositor it has now */
	int awake_hidden;           /* hidden, but kept running (sound, background list) */
	int sound_watch;            /* ... and its sound is looked at again every second (not when the watched list keeps it) */
	long long closing_until;    /* a window of it is being closed: not frozen until then */
	char sounding;              /* playing sound (from the last slow check) */
	int windows, visible;       /* apps_tick's count of its windows; one of them is not minimised (covered or not) */
};

struct cl { struct wl_client *c; int app; struct wl_listener gone; };

/* The apps seen since the compositor started: a slot is reused when its app has ended, and the table grows when all are in
   use (before 2026-12-06: 64 fixed slots, every one of them looked at after every event). A connection's record is found
   through its destroy listener (wl_client_get_destroy_listener), not in a table. */
static struct app *apps;
static int napps, apps_cap;              /* slots in use or free (below napps); room */
static char cg_root[256] = "/sys/fs/cgroup/apps";
static char uids_file[256] = "/var/lib/voidix/apps/uids";
#define APP_UID_FIRST 20001
#define APP_UID_LAST 29999
static int ready;
static long long slow_at;                 /* next look at apps that may have ended */
#define VAUDIO_PLAYING "/run/vaudio/playing"
static long long sound_at;                /* next look at sound and the background list (while an app is hidden) */
static char background[2048];             /* the list file's contents */
/* The list is watched (review 2026-12-06): before, an app the list kept running while hidden (Terminal, by default) woke the
   compositor every second for as long as it was hidden, to read the list and look through the sound cards again. */
static char bg_file[256] = "/etc/voidix/background";
static int bg_tried, bg_watch_ok;         /* the watch on bg_file's folder was tried; it works */
static const char *record_file = "/run/vaudio/recording";
static int record_watch_ok, recording_audio;
static int bg_changed;                    /* the list changed since the last apps_tick */

static long long ms_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void setup(void)
{
	if (ready) return;
	ready = 1;
	const char *e = getenv("VCOMP_APPS_CGROUP");
	if (e && e[0]) snprintf(cg_root, sizeof cg_root, "%s", e);
	e = getenv("VCOMP_APPS_UIDS");
	if (e && e[0]) snprintf(uids_file, sizeof uids_file, "%s", e);
	e = getenv("VCOMP_RECORDING");
	if (e && e[0] == '/') record_file = e;
	e = getenv("VCOMP_BACKGROUND");
	if (e && e[0] == '/') snprintf(bg_file, sizeof bg_file, "%s", e);
	/* Groups a crashed compositor left frozen are thawed: nobody would ever thaw them otherwise. */
	DIR *d = opendir(cg_root);
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (de->d_name[0] == '.') continue;
		char p[sizeof cg_root + 256 + 16];
		snprintf(p, sizeof p, "%s/%s/cgroup.freeze", cg_root, de->d_name);
		int fd = open(p, O_WRONLY | O_CLOEXEC);
		if (fd >= 0) { (void)!write(fd, "0", 1); close(fd); }
	}
	closedir(d);
}

static int write_cg(const char *id, const char *file, const char *text)
{
	char p[512];
	snprintf(p, sizeof p, "%s/%s/%s", cg_root, id, file);
	int fd = open(p, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = write(fd, text, strlen(text));
	close(fd);
	return n == (ssize_t)strlen(text) ? 0 : -1;
}

static int find_app(const char *id, int make)
{
	int free_slot = -1;
	for (int i = 0; i < napps; i++) {
		if (apps[i].used && !strcmp(apps[i].id, id)) return i;
		if (!apps[i].used && free_slot < 0) free_slot = i;
	}
	if (!make) return -1;
	if (free_slot < 0) {
		struct app *g = vk_grow(apps, &apps_cap, napps + 1, sizeof *apps);
		if (!g) return -1;
		apps = g;
		free_slot = napps++;
	}
	memset(&apps[free_slot], 0, sizeof apps[0]);
	apps[free_slot].used = 1;
	snprintf(apps[free_slot].id, sizeof apps[0].id, "%s", id);
	return free_slot;
}

/* Which app group a process is in: "0::/apps/ID" (or deeper below the same "apps" folder); "" if none. */
static void app_of_pid(pid_t pid, char *id, size_t n)
{
	id[0] = 0;
	char p[64], line[512];
	snprintf(p, sizeof p, "/proc/%d/cgroup", (int)pid);
	FILE *f = fopen(p, "re");
	if (!f) return;
	const char *base = strrchr(cg_root, '/');        /* the group folder's own name, normally "apps" */
	base = base ? base + 1 : cg_root;
	char key[sizeof cg_root + 4];
	snprintf(key, sizeof key, "/%s/", base);
	while (fgets(line, sizeof line, f)) {
		if (strncmp(line, "0::", 3)) continue;
		char *k = strstr(line, key);
		if (!k) break;
		k += strlen(key);
		size_t l = strcspn(k, "/\n");
		if (l > 0 && l < n) { memcpy(id, k, l); id[l] = 0; }
		break;
	}
	fclose(f);
}

/* Which app runs as this user (vapp's list: "ID UID" per line); "" if none. */
static void app_of_uid(uid_t uid, char *id, size_t n)
{
	id[0] = 0;
	if (uid < APP_UID_FIRST || uid > APP_UID_LAST) return;
	FILE *f = fopen(uids_file, "re");
	if (!f) return;
	char line[256], a[64];
	unsigned u;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%63s %u", a, &u) == 2 && u == uid) { snprintf(id, n, "%s", a); break; }
	fclose(f);
}

/* Which sandbox the app runs in now (vapp writes its first process to /run/vapp/ID.pid); 0 if none (Voidix's own apps). A new
   start of the app (vapp ends a closing copy and makes a fresh sandbox) changes it. */
static int sandbox_of(const char *id)
{
	char p[300];
	snprintf(p, sizeof p, "/run/vapp/%s.pid", id);
	FILE *f = fopen(p, "re");
	if (!f) return 0;
	int pid = 0;
	if (fscanf(f, "%d", &pid) != 1) pid = 0;
	fclose(f);
	return pid;
}

static void client_gone(struct wl_listener *l, void *data)
{
	(void)data;
	struct cl *c = wl_container_of(l, c, gone);
	if (c->app >= 0 && apps[c->app].nclients > 0) apps[c->app].nclients--;
	wl_list_remove(&l->link);
	free(c);
}

/* The app (index in apps[]) of a Wayland client, -1 if it is not an app (the shell, test programs started by hand). */
static int app_of_client(struct wl_client *wc)
{
	if (!wc) return -1;
	setup();
	struct wl_listener *l = wl_client_get_destroy_listener(wc, client_gone);
	if (l) { struct cl *c = wl_container_of(l, c, gone); return c->app; }
	pid_t pid = 0; uid_t u = 0; gid_t g;
	wl_client_get_credentials(wc, &pid, &u, &g);
	char id[64];
	app_of_uid(u, id, sizeof id);                 /* an app's own user: cannot be faked, and does not depend on a process still being there */
	if (!id[0]) app_of_pid(pid, id, sizeof id);   /* Voidix's own apps (root), by their control group */
	int a = id[0] ? find_app(id, 1) : -1;
	if (a >= 0 && apps[a].nowin_since) {          /* a new connection while its 5 s run: a fresh copy is starting, it stays */
		dbg("app %s connects again during its last 5 s: started again, not ended", apps[a].id);
		apps[a].had_windows = 0;
		apps[a].nowin_since = 0;
	}
	struct cl *c = calloc(1, sizeof *c);
	if (c) {
		c->c = wc;
		c->app = a;
		if (a >= 0) apps[a].nclients++;
		c->gone.notify = client_gone;
		wl_client_add_destroy_listener(wc, &c->gone);
	}
	return a;
}

static void freeze(int a, int on, const char *why);

/* The app a process belongs to, the same way as for a connection: its user if it is an app's own, else its control group.
   0 and the id, or -1 and "" (X11 apps: xwayland.c learns the process of a window from the X server). */
int apps_process_id(int pid, char *out, size_t n)
{
	if (n) out[0] = 0;
	if (pid <= 0 || !n) return -1;
	setup();
	char p[64], line[128];
	snprintf(p, sizeof p, "/proc/%d/status", pid);
	FILE *f = fopen(p, "re");
	unsigned uid = 0;
	int have = 0;
	if (f) {
		while (fgets(line, sizeof line, f)) if (sscanf(line, "Uid: %u", &uid) == 1) { have = 1; break; }
		fclose(f);
	}
	if (have) app_of_uid(uid, out, n);
	if (!out[0]) app_of_pid(pid, out, n);
	return out[0] ? 0 : -1;
}

/* End every process of the app (an X11 app that did not answer after it was asked to close). */
void apps_end_id(const char *id)
{
	if (!id || !id[0]) return;
	setup();
	if (write_cg(id, "cgroup.kill", "1") == 0) dbg("app %s ended (did not answer)", id);
}

/* The same for an app known by its id (an X11 app: its windows are Xwayland's, see xwayland.c). */
void apps_closing_id(const char *id)
{
	int a = id && id[0] ? find_app(id, 1) : -1;
	if (a < 0) return;
	apps[a].closing_until = ms_now() + 6000;
	freeze(a, 0, "a window is being closed");
}

/* One of the app's windows is being closed: thaw it and keep it awake for 6 s so it can answer and close. */
void apps_closing(struct wl_client *wc)
{
	int a = app_of_client(wc);
	if (a < 0) return;
	apps[a].closing_until = ms_now() + 6000;
	freeze(a, 0, "a window is being closed");
}

/* The id of the app a client belongs to (the name of its control group below apps/); 0 and the id in `out`, or -1 and "" if the
   client is not an app. */
int apps_client_id(struct wl_client *wc, char *out, size_t n)
{
	if (n) out[0] = 0;
	int a = app_of_client(wc);
	if (a < 0 || !n) return -1;
	snprintf(out, n, "%s", apps[a].id);
	return 0;
}

/* Keep the app thawed for a few seconds (something is about to be sent to it). */
void apps_keep_awake(struct wl_client *wc)
{
	int a = app_of_client(wc);
	if (a < 0) return;
	apps[a].closing_until = ms_now() + 6000;
	freeze(a, 0, "something is being sent to it");
}

int apps_client_frozen(struct wl_client *wc)
{
	int a = app_of_client(wc);
	return a >= 0 && apps[a].frozen;
}
uint32_t apps_client_thawed_at(struct wl_client *wc)
{
	int a = app_of_client(wc);
	return a >= 0 ? apps[a].thawed_at : 0;
}

static void freeze(int a, int on, const char *why)
{
	if (apps[a].frozen == on) return;
	if (write_cg(apps[a].id, "cgroup.freeze", on ? "1" : "0")) {
		if (on) return;                          /* cannot freeze (no such group): leave it running */
	}
	apps[a].frozen = on;
	if (!on) apps[a].thawed_at = seat_now();
	dbg("app %s %s (%s)", apps[a].id, on ? "frozen" : "thawed", why);
}

/* ---- the slow checks: sound, the background list, empty groups ------------------------------------------------------ */

static int listed_background(const char *id)
{
	for (const char *p = background; *p; ) {
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
		if (*p == '#') { p = strchr(p, '\n'); if (!p) break; continue; }
		size_t l = strcspn(p, " \t\r\n#");
		if (l && l == strlen(id) && !strncmp(p, id, l)) return 1;
		p += l;
		if (!*p) break;
		if (*p == '#') { p = strchr(p, '\n'); if (!p) break; }
	}
	return 0;
}

/* Which apps are playing sound now. Apps reach the speakers through vaudio (the mixer), which lists the apps that play, one
   name per line, in /run/vaudio/playing (the file is gone when vaudio is not running). An app that opens the sound card
   itself (a trusted one) is found the old way: ALSA lists every open playback stream with its state and owner process. */
static void scan_sound(void)
{
	for (int a = 0; a < napps; a++) apps[a].sounding = 0;
	const char *pp = getenv("VCOMP_PLAYING");                      /* tests */
	FILE *pf = fopen(pp ? pp : VAUDIO_PLAYING, "re");
	if (pf) {
		char line[80];
		while (fgets(line, sizeof line, pf)) {
			line[strcspn(line, "\n")] = 0;
			int a = line[0] ? find_app(line, 0) : -1;
			if (a >= 0) apps[a].sounding = 1;
		}
		fclose(pf);
	}
	DIR *d = opendir("/proc/asound");
	if (!d) return;
	struct dirent *c;
	while ((c = readdir(d))) {
		if (strncmp(c->d_name, "card", 4)) continue;
		char cp[300];
		snprintf(cp, sizeof cp, "/proc/asound/%s", c->d_name);
		DIR *pd = opendir(cp);
		if (!pd) continue;
		struct dirent *pc;
		while ((pc = readdir(pd))) {
			size_t l = strlen(pc->d_name);
			if (strncmp(pc->d_name, "pcm", 3) || l < 4 || pc->d_name[l - 1] != 'p') continue;
			for (int sub = 0; sub < 16; sub++) {
				char sp[600], line[160];
				snprintf(sp, sizeof sp, "%s/%s/sub%d/status", cp, pc->d_name, sub);
				FILE *f = fopen(sp, "re");
				if (!f) break;
				int running = 0, owner = 0;
				while (fgets(line, sizeof line, f)) {
					if (strstr(line, "state:") && strstr(line, "RUNNING")) running = 1;
					sscanf(line, "owner_pid : %d", &owner);
				}
				fclose(f);
				if (running && owner > 0) {
					char id[64];
					app_of_pid(owner, id, sizeof id);
					int a = id[0] ? find_app(id, 0) : -1;
					if (a >= 0) apps[a].sounding = 1;
				}
			}
		}
		closedir(pd);
	}
	closedir(d);
}

/* vaudio publishes listeners separately from players, even before the first sound.
   Only Screen Recorder needs this exemption. Never grant it to other recording clients. */
static int recorder_listening(void)
{
	FILE *f = fopen(record_file, "re");
	if (!f) return 0;
	char line[80];
	int found = 0;
	while (fgets(line, sizeof line, f))
		if (!strcmp(line, "snipping\n")) { found = 1; break; }
	fclose(f);
	return found;
}

static void read_background(void)
{
	background[0] = 0;
	FILE *f = fopen(bg_file, "re");
	if (f) {
		size_t n = fread(background, 1, sizeof background - 1, f);
		background[n] = 0;
		fclose(f);
	}
}

static int bg_readable(int fd, uint32_t mask, void *data)
{
	(void)mask; (void)data;
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t n;
	while ((n = read(fd, buf, sizeof buf)) > 0)
		for (char *q = buf; q + sizeof(struct inotify_event) <= buf + n; ) {
			struct inotify_event *e = (struct inotify_event *)q;
			if (e->mask & (IN_IGNORED | IN_Q_OVERFLOW)) bg_changed = 1;
			if (e->mask & IN_IGNORED) bg_watch_ok = record_watch_ok = 0;       /* the folder went away: back to looking every second */
			if (e->len && (!strcmp(e->name, strrchr(bg_file, '/') + 1) ||
			               !strcmp(e->name, strrchr(record_file, '/') + 1))) bg_changed = 1;
			q += sizeof *e + e->len;
		}
	return 0;
}

static void bg_watch_start(struct srv *s)
{
	if (bg_tried) return;
	bg_tried = 1;
	if (!s->loop) return;
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd < 0) return;
	char dir[sizeof bg_file];
	snprintf(dir, sizeof dir, "%s", bg_file);
	*strrchr(dir, '/') = 0;                       /* (bg_file starts with '/': "/x" gives "", the root) */
	if (inotify_add_watch(fd, dir[0] ? dir : "/", IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE | IN_DELETE) < 0 ||
	    !wl_event_loop_add_fd(s->loop, fd, WL_EVENT_READABLE, bg_readable, NULL)) { close(fd); return; }
	bg_watch_ok = 1;
	/* vaudio replaces the list by rename. Share the background watch, without a timer. */
	if (strlen(record_file) < sizeof dir) {
		strcpy(dir, record_file);
		*strrchr(dir, '/') = 0;
		record_watch_ok = inotify_add_watch(fd, dir[0] ? dir : "/", IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE | IN_DELETE) >= 0;
	}
}

static int app_has_client(int a) { return apps[a].nclients > 0; }   /* (counted, not searched: this is asked after every event) */

/* Forget apps whose group is gone or empty (they ended), and remove empty groups. Only apps without a connection to the
   compositor can have ended, so only those are looked at. */
static void check_ended(void)
{
	for (int a = 0; a < napps; a++) {
		if (!apps[a].used || app_has_client(a)) continue;
		char p[512], line[64];
		snprintf(p, sizeof p, "%s/%.63s/cgroup.events", cg_root, apps[a].id);
		FILE *e = fopen(p, "re");
		int populated = 0;
		if (e) {
			while (fgets(line, sizeof line, e)) if (!strncmp(line, "populated 1", 11)) populated = 1;
			fclose(e);
		}
		if (!populated) {
			snprintf(p, sizeof p, "%s/%.63s/net", cg_root, apps[a].id);
			if (e) (void)rmdir(p);                      /* pasta's own group (vapp, 2026-11-27): it goes first */
			snprintf(p, sizeof p, "%s/%.63s", cg_root, apps[a].id);
			if (e && rmdir(p) != 0) {                   /* e.g. started again this very moment: keep it */
				dbg("app %s: its group could not be removed (%s)", apps[a].id, strerror(errno));
				continue;
			}
			if (e) dbg("app %s ended (its group is removed)", apps[a].id);
			apps[a].used = 0;
		}
	}
}

/* Nothing here runs on a timer when nothing is going on: the compositor calls this
   after every event, and apps_next_ms says when it must be called again without one (a hidden app's 400 ms, the 5 s after
   a last window, once a second while an app is kept awake only by its sound or has just ended). */
static long long wake_at;                 /* 0 = no need to be called without an event */

static void want_wake(long long t) { if (!wake_at || t < wake_at) wake_at = t; }

long apps_next_ms(void)
{
	if (!wake_at) return -1;
	long long d = wake_at - ms_now();
	return d < 0 ? 0 : (long)d;
}

void apps_tick(struct srv *s)
{
	setup();
	bg_watch_start(s);
	long long now = ms_now();
	wake_at = 0;
	int any_ended = 0;
	for (int a = 0; a < napps; a++) {
		if (apps[a].used && !app_has_client(a)) any_ended = 1;
		apps[a].windows = apps[a].visible = 0;
	}
	if (any_ended) {                                             /* an app lost its connection: has it ended? */
		if (now >= slow_at) { check_ended(); slow_at = now + 1000; }
		for (int a = 0; a < napps; a++) if (apps[a].used && !app_has_client(a)) want_wake(slow_at);
	}

	struct window *w;
	wl_list_for_each(w, &s->windows, link) {                       /* top first */
		if (!w->mapped || (!w->res && !w->xw)) continue;
		int a = -1;
		if (w->res) a = app_of_client(wl_resource_get_client(w->res));
		else {                                                     /* an X11 app's window: the app is known by its process */
			char id[64];
			if (xwl_app_id(w, id, sizeof id) == 0) a = find_app(id, 1);
		}
		if (a < 0) continue;
		apps[a].windows++;
		if ((!w->minimized || w->wake_at) && !s->screen_away) apps[a].visible = 1;   /* (being brought back: it must draw) */
	}
	/* An app that has just become hidden: look at sound and the background list now, before deciding (once a second after
	   that while it is kept awake by them). */
	int look = bg_changed;                                         /* the list changed: at once (it may thaw a frozen app) */
	bg_changed = 0;
	for (int a = 0; a < napps; a++) {
		struct app *p = &apps[a];
		if (!p->used || !p->windows || p->visible || p->frozen) continue;
		if ((!p->hidden_since && !p->awake_hidden) || (p->awake_hidden && p->sound_watch && now >= sound_at)) look = 1;
	}
	if (look) { recording_audio = recorder_listening(); scan_sound(); read_background(); sound_at = now + 1000; }
	for (int a = 0; a < napps; a++) {
		struct app *p = &apps[a];
		if (!p->used) continue;
		if (p->windows) { p->had_windows = 1; p->nowin_since = 0; }
		else if (p->had_windows) {                                      /* its last window closed */
			if (!p->nowin_since) { p->nowin_since = now; p->nowin_holder = sandbox_of(p->id); dbg("app %s has no windows left: ended in 5 s", p->id); }
			else if (now - p->nowin_since >= GRACE_MS) {
				if (sandbox_of(p->id) != p->nowin_holder)                   /* started again meanwhile: the new copy stays */
					dbg("app %s was started again before its 5 s were over: the new copy is not ended", p->id);
				else if (write_cg(p->id, "cgroup.kill", "1") == 0) dbg("app %s ended (5 s after its last window)", p->id);
				p->had_windows = 0;
				p->nowin_since = 0;
				p->frozen = 0;
			}
			if (p->nowin_since) want_wake(p->nowin_since + GRACE_MS);
			freeze(a, 0, "no windows");                                /* thawed for its 5 seconds, so it can save */
			continue;
		}
		if (!p->windows) continue;                                     /* starting up: nothing to judge yet */
		int closing = now < p->closing_until;
		if (closing) want_wake(p->closing_until);
		int listed = listed_background(p->id);
		int capturing = !s->screen_away && !strcmp(p->id, "snipping") && (s->cap.rec || recording_audio);
		int keep = p->visible || closing || p->sounding || listed || capturing;
		if (keep) {
			p->hidden_since = 0;
			p->awake_hidden = !p->visible;
			/* hidden but awake: look again in a second, unless the list keeps it running and the list is watched */
			p->sound_watch = !p->visible && !(listed && bg_watch_ok) && !(capturing && (s->cap.rec || record_watch_ok));
			freeze(a, 0, p->visible ? "visible" : closing ? "closing a window" : capturing ? "recording" : p->sounding ? "playing sound" : "may run in background");
			if (p->sound_watch) want_wake(sound_at);
		} else {
			p->awake_hidden = 0;
			p->sound_watch = 0;
			if (!p->hidden_since) p->hidden_since = now;
			if (now - p->hidden_since >= HIDE_MS) freeze(a, 1, s->screen_away ? "screen away" : "minimised");
			else want_wake(p->hidden_since + HIDE_MS);
		}
	}
}
