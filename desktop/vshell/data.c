/* What the shell knows: the apps (description files), the windows (from vcomp), the pinned apps, the battery, the clock,
   the link to vpower (volume, brightness, Wi-Fi, power) and starting apps through vinit. See shell.h. */
#define _GNU_SOURCE
#include "shell.h"
#include <sys/inotify.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <limits.h>
#include <malloc.h>
#include <pthread.h>
#include <signal.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <linux/netlink.h>
#include <time.h>
#include <unistd.h>

long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* ---- the app description files ----------------------------------------------------------------------------------------- */

static void trim(char *s)
{
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
	char *p = s;
	while (*p && isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

static int yes(const char *v) { return !strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcmp(v, "1"); }

static int valid_id(const char *s)
{
	size_t n = strlen(s);
	if (!n || n > 63 || s[0] == '.') return 0;
	for (size_t i = 0; i < n; i++)
		if (!(isalnum((unsigned char)s[i]) || s[i] == '-' || s[i] == '_' || s[i] == '.')) return 0;
	return 1;
}

static int parse_app(struct shell *sh, const char *dir, const char *file, struct app *a)
{
	char path[600];
	snprintf(path, sizeof path, "%s/%s", dir, file);
	FILE *f = fopen(path, "r");
	if (!f) return -1;
	memset(a, 0, sizeof *a);
	a->vk_icon = VK_ICON_NONE;
	char id[64], name[600] = "", command[600] = "", icon[600] = "";
	snprintf(id, sizeof id, "%.*s", (int)(strlen(file) - 4), file);
	char line[600];
	int lines = 0;
	while (fgets(line, sizeof line, f) && lines++ < 64) {
		char *hash = strchr(line, '#');
		if (hash && (hash == line || isspace((unsigned char)hash[-1]))) *hash = 0;     /* a comment */
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq = 0;
		char *key = line, *val = eq + 1;
		trim(key);
		trim(val);
		if (!strcmp(key, "name")) snprintf(name, sizeof name, "%s", val);
		else if (!strcmp(key, "command")) snprintf(command, sizeof command, "%s", val);
		else if (!strcmp(key, "icon")) snprintf(icon, sizeof icon, "%s", val);
		else if (!strcmp(key, "trusted")) a->trusted = yes(val);
		else if (!strcmp(key, "network")) a->network = yes(val);
		else if (!strcmp(key, "windows")) a->many = !strcmp(val, "many");
		else if (!strcmp(key, "join")) a->join = !strcmp(val, "yes");
	}
	fclose(f);
	if (strlen(file) - 4 >= sizeof id || !valid_id(id) || !command[0]) { shell_log("app file %s ignored (%s)", file, !command[0] ? "no command" : "bad name"); return -1; }
	if (!name[0]) snprintf(name, sizeof name, "%s", id);
	size_t li = strlen(id) + 1, ln = strlen(name) + 1, lc = strlen(command) + 1, lk = strlen(icon) + 1;
	char *b = malloc(li + ln + lc + lk);
	if (!b) return -1;
	a->id = memcpy(b, id, li);
	a->name = memcpy(b + li, name, ln);
	a->command = memcpy(b + li + ln, command, lc);
	a->icon = memcpy(b + li + ln + lc, icon, lk);
	if (!strncmp(a->icon, "vk:", 3)) a->vk_icon = vk_icon_by_name(a->icon + 3);
	(void)sh;
	return 0;
}

static int by_name(const void *x, const void *y)
{
	return strcasecmp(((const struct app *)x)->name, ((const struct app *)y)->name);
}

/* What the app files look like now: their names, sizes and times, and the folder's time, in one number. */
static long long folder_stamp(const char *dir)
{
	unsigned long long h = 1469598103934665603ULL;
	struct stat st;
	DIR *d = opendir(dir);
	if (!d) return 1;
	if (!fstat(dirfd(d), &st)) h = (h ^ (unsigned long long)st.st_mtim.tv_sec ^ ((unsigned long long)st.st_mtim.tv_nsec << 32)) * 1099511628211ULL;
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t n = strlen(e->d_name);
		if (n < 5 || strcmp(e->d_name + n - 4, ".app") || fstatat(dirfd(d), e->d_name, &st, 0)) continue;
		unsigned long long f = (unsigned long long)st.st_mtim.tv_sec * 1000003ULL + (unsigned long long)st.st_mtim.tv_nsec + (unsigned long long)st.st_size * 7919ULL;
		for (size_t i = 0; i < n; i++) f = (f ^ (unsigned char)e->d_name[i]) * 1099511628211ULL;
		h += f;                                              /* the order in which the folder lists them does not matter */
	}
	closedir(d);
	return (long long)(h | 2);                                   /* never 0 (nothing read yet) or 1 (no folder) */
}

/* The packages' apps and the ones the Apps app installed (/var/apps, 2026-12-24). */
static long long apps_stamp(struct shell *sh)
{
	unsigned long long a = (unsigned long long)folder_stamp(sh->apps_dir), b = (unsigned long long)folder_stamp(sh->addons_dir);
	return (long long)((a ^ (b << 7) ^ (b >> 57)) | 2);
}

/* Read the app files, when they changed since the last time (the home menu asks each time it opens, so a new app shows up
   without a restart). Until the review of 2026-11 they were read at every opening, which also forgot that an app was still
   starting (a second click then started it twice), threw the icons away and left the pills pointing at the wrong apps when
   the list had changed. Returns 1 if the list was read. */
int data_load_apps(struct shell *sh)
{
	long long stamp = apps_stamp(sh);
	if (stamp == sh->apps_stamp) return 0;
	sh->apps_stamp = stamp;
	int nwas = 0;
	for (int i = 0; i < sh->napps; i++) nwas += sh->apps[i].starting_until != 0;
	struct was { char id[64]; long long until; } *was = nwas ? malloc(sizeof *was * (size_t)nwas) : NULL;
	nwas = 0;
	for (int i = 0; i < sh->napps; i++) {
		if (sh->apps[i].starting_until && was) { snprintf(was[nwas].id, sizeof was[nwas].id, "%s", sh->apps[i].id); was[nwas++].until = sh->apps[i].starting_until; }
		vk_image_free(sh->apps[i].img);
		sh->apps[i].img = NULL;
		free(sh->apps[i].id);                                    /* (the block of its four texts) */
	}
	sh->napps = 0;
	const char *dirs[2] = { sh->apps_dir, sh->addons_dir };
	for (int k = 0; k < 2; k++) {
		int before = sh->napps;                                  /* an id the packages have counts, not a second one of that name */
		DIR *d = opendir(dirs[k]);
		struct dirent *e;
		while (d && (e = readdir(d))) {
			size_t n = strlen(e->d_name);
			if (n < 5 || strcmp(e->d_name + n - 4, ".app")) continue;
			int have = 0;
			for (int i = 0; k && i < before && !have; i++) have = strlen(sh->apps[i].id) == n - 4 && !strncmp(sh->apps[i].id, e->d_name, n - 4);
			if (have) continue;
			struct app *g = vk_grow(sh->apps, &sh->apps_cap, sh->napps + 1, sizeof *sh->apps);
			if (!g) break;
			sh->apps = g;
			if (parse_app(sh, dirs[k], e->d_name, &sh->apps[sh->napps]) == 0) sh->napps++;
		}
		if (d) closedir(d);
	}
	if (sh->napps > 1) qsort(sh->apps, (size_t)sh->napps, sizeof sh->apps[0], by_name);
	for (int k = 0; k < nwas; k++) {
		struct app *a = app_by_id(sh, was[k].id);
		if (a) a->starting_until = was[k].until;
	}
	free(was);
	bar_rebuild(sh, 1);                                          /* the pills hold places in the list */
	return 1;
}

int app_index(struct shell *sh, const char *id)
{
	for (int i = 0; i < sh->napps; i++) if (!strcmp(sh->apps[i].id, id)) return i;
	return -1;
}

struct app *app_by_id(struct shell *sh, const char *id)
{
	int i = app_index(sh, id);
	return i < 0 ? NULL : &sh->apps[i];
}

/* ---- pinned apps -------------------------------------------------------------------------------------------------------- */

static void pins_path(struct shell *sh, char *out, size_t n) { snprintf(out, n, "%s/pinned", sh->state_dir); }

static void pins_load(struct shell *sh)
{
	char path[400];
	pins_path(sh, path, sizeof path);
	FILE *f = fopen(path, "r");
	sh->npinned = 0;
	if (!f) return;
	char line[128];
	while (fgets(line, sizeof line, f) && sh->npinned < MAX_PINNED) {
		trim(line);
		if (!valid_id(line)) continue;
		char (*g)[64] = vk_grow(sh->pinned, &sh->pinned_cap, sh->npinned + 1, sizeof sh->pinned[0]);
		if (!g) break;
		sh->pinned = g;
		snprintf(sh->pinned[sh->npinned++], sizeof sh->pinned[0], "%.63s", line);
	}
	fclose(f);
}

static void pins_save(struct shell *sh)
{
	char path[400], tmp[420];
	pins_path(sh, path, sizeof path);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	mkdir(sh->state_dir, 0700);
	FILE *f = fopen(tmp, "w");
	if (!f) { shell_log("cannot save the pinned apps: %s", strerror(errno)); return; }
	for (int i = 0; i < sh->npinned; i++) fprintf(f, "%s\n", sh->pinned[i]);
	if (fclose(f) || rename(tmp, path)) shell_log("cannot save the pinned apps: %s", strerror(errno));
}

int is_pinned(struct shell *sh, const char *id)
{
	for (int i = 0; i < sh->npinned; i++) if (!strcmp(sh->pinned[i], id)) return 1;
	return 0;
}

void pin_app(struct shell *sh, const char *id)
{
	if (is_pinned(sh, id) || sh->npinned >= MAX_PINNED || !valid_id(id)) return;
	char (*g)[64] = vk_grow(sh->pinned, &sh->pinned_cap, sh->npinned + 1, sizeof sh->pinned[0]);
	if (!g) return;
	sh->pinned = g;
	snprintf(sh->pinned[sh->npinned++], sizeof sh->pinned[0], "%s", id);
	pins_save(sh);
	bar_rebuild(sh, 0);
}

void unpin_app(struct shell *sh, const char *id)
{
	for (int i = 0; i < sh->npinned; i++)
		if (!strcmp(sh->pinned[i], id)) {
			memmove(sh->pinned[i], sh->pinned[i + 1], (size_t)(sh->npinned - i - 1) * sizeof sh->pinned[0]);
			sh->npinned--;
			pins_save(sh);
			bar_rebuild(sh, 0);
			return;
		}
}

/* ---- icons -------------------------------------------------------------------------------------------------------------- */

static void letter_tile(struct shell *sh, struct vk_canvas *c, const char *name, int x, int y, int size)
{
	vk_rrect(c, (float)x, (float)y, (float)size, (float)size, (float)size * 0.3f, C_TILE);
	char l[8] = "?";
	if (name && name[0]) {
		unsigned char ch = (unsigned char)name[0];
		int n = ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
		if (n >= (int)sizeof l) n = 1;
		memcpy(l, name, (size_t)n);
		l[n] = 0;
		if (n == 1) l[0] = (char)toupper(ch);
	}
	int px = size * 11 / 20;                         /* the letter is 55 % of the tile */
	int w = vk_text_width(sh->font, VK_SEMIBOLD, px, l);
	vk_text(c, sh->font, VK_SEMIBOLD, px, x + (size - w) / 2, y, size, l, C_TEXT, size);
}

void draw_app_icon(struct shell *sh, struct vk_canvas *c, struct app *a, const char *fallback_name, int x, int y, int size)
{
	if (!a) { letter_tile(sh, c, fallback_name, x, y, size); return; }
	if (a->vk_icon != VK_ICON_NONE) { vk_icon(c, a->vk_icon, x, y, size, C_TEXT); return; }
	if (a->icon[0] && (!a->img || a->img_px != size) && !(a->img_tried && a->img_px == size)) {
		char err[128] = "";
		struct vk_image *im = vk_png_load(a->icon, err, sizeof err);
		a->img_tried = 1;
		a->img_px = size;
		vk_image_free(a->img);
		a->img = NULL;
		if (!im) shell_log("icon of %s: %s: %s", a->id, a->icon, err);
		else {
			a->img = vk_image_scaled(im, size, size);
			vk_image_free(im);
		}
	}
	if (a->img) vk_image_draw(c, a->img, x, y);
	else letter_tile(sh, c, a->name, x, y, size);
}

/* ---- windows ------------------------------------------------------------------------------------------------------------ */

struct win *window_find(struct shell *sh, uint32_t id)
{
	for (int i = 0; i < sh->nwins; i++) if (sh->wins[i].used && sh->wins[i].id == id) return &sh->wins[i];
	return NULL;
}

void window_event(struct shell *sh, uint32_t id, const char *app_id, const char *title, uint32_t flags)
{
	struct win *w = window_find(sh, id);
	if (!w) {
		for (int i = 0; i < sh->nwins && !w; i++) if (!sh->wins[i].used) w = &sh->wins[i];
		if (!w) {
			struct win *g = vk_grow(sh->wins, &sh->wins_cap, sh->nwins + 1, sizeof *sh->wins);
			if (!g) return;
			sh->wins = g;
			w = &sh->wins[sh->nwins++];
		}
		memset(w, 0, sizeof *w);
		w->app_id = w->title = vk_nothing;
		w->used = 1;
		w->id = id;
		w->stamp = ++sh->stamp;
	}
	char t[256];                                           /* (cut as before: app_id 127 bytes, title 255) */
	snprintf(t, 128, "%s", app_id ? app_id : "");
	if (strcmp(w->app_id, t)) vk_set(&w->app_id, "%s", t);
	struct app *ap = app_by_id(sh, w->app_id);
	if (ap) ap->starting_until = 0;                        /* its window is here: it has started */
	snprintf(t, sizeof t, "%s", title ? title : "");
	if (strcmp(w->title, t)) vk_set(&w->title, "%s", t);
	if ((flags & VOIDIX_SHELL_WINDOW_FLAG_ACTIVE) && !(w->flags & VOIDIX_SHELL_WINDOW_FLAG_ACTIVE)) w->stamp = ++sh->stamp;
	w->flags = flags;
	bar_rebuild(sh, 0);
	preview_windows_changed(sh);
	ask_windows_changed(sh);
}

void window_closed(struct shell *sh, uint32_t id)
{
	struct win *w = window_find(sh, id);
	if (w) { w->used = 0; vk_unset(&w->app_id); vk_unset(&w->title); }
	bar_rebuild(sh, 0);
	preview_windows_changed(sh);
	ask_window_closed(sh, id);
}

struct win *window_active(struct shell *sh)
{
	for (int i = 0; i < sh->nwins; i++)
		if (sh->wins[i].used && (sh->wins[i].flags & VOIDIX_SHELL_WINDOW_FLAG_ACTIVE)) return &sh->wins[i];
	return NULL;
}

struct win *window_latest_of(struct shell *sh, const char *app_id)
{
	struct win *best = NULL;
	for (int i = 0; i < sh->nwins; i++) {
		struct win *w = &sh->wins[i];
		if (w->used && !strcmp(w->app_id, app_id) && (!best || w->stamp > best->stamp)) best = w;
	}
	return best;
}

/* Asked to start, and no window yet (at most 20 s): another click starts nothing. */
int app_starting(struct shell *sh, const char *app_id)
{
	struct app *a = app_by_id(sh, app_id);
	return a && a->starting_until && now_ms() < a->starting_until;
}

int windows_of(struct shell *sh, const char *app_id)
{
	int n = 0;
	for (int i = 0; i < sh->nwins; i++) if (sh->wins[i].used && !strcmp(sh->wins[i].app_id, app_id)) n++;
	return n;
}

/* ---- clock and battery -------------------------------------------------------------------------------------------------- */

void clock_update(struct shell *sh, long long now)
{
	/* The exact clock, not time(): that one is only moved on at the kernel's ticks and can still say :59 in the first
	   milliseconds of a minute, which is just when the minute timer wakes us (the pill then stayed a minute behind). */
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	time_t t = ts.tv_sec;
	struct tm tm;
	localtime_r(&t, &tm);
	int h = tm.tm_hour % 12;
	if (h == 0) h = 12;
	char a[32], b[48];
	snprintf(a, sizeof a, "%d:%02d %s", h, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
	snprintf(b, sizeof b, "%02d/%02d/%04d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900);
	int changed = strcmp(a, sh->clock_time) || strcmp(b, sh->clock_date);
	snprintf(sh->clock_time, sizeof sh->clock_time, "%.15s", a);
	snprintf(sh->clock_date, sizeof sh->clock_date, "%.15s", b);
	sh->clock_at = now + (60 - tm.tm_sec) * 1000LL;
	if (changed) bar_redraw(sh);
}

/* The clock's timer: it fires at the next full minute of the wall clock, and also the moment that clock is set (the time
   from the network after the start) or jumps (waking from sleep). Until the review of 2026-11 the shell counted sixty seconds
   of running time instead, so after a sleep the pill showed the time from before it for up to a minute, and after the clock
   was set, the old time. The battery is read with it: one wake-up a minute for both (it was three). */
static void clock_arm(struct shell *sh)
{
	if (sh->clock_fd < 0) return;
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	struct itimerspec it = { .it_value = { .tv_sec = now.tv_sec - now.tv_sec % 60 + 60 } };
	if (timerfd_settime(sh->clock_fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &it, NULL)) {
		close(sh->clock_fd);
		sh->clock_fd = -1;                                        /* back to counting (data_tick) */
	}
}

void clock_event(struct shell *sh)
{
	uint64_t n;
	if (sh->clock_fd >= 0) (void)!read(sh->clock_fd, &n, sizeof n);       /* fails with ECANCELED when the clock was set: all the same here */
	clock_update(sh, now_ms());
	battery_update(sh);
	if (sh->rec_fd < 0) rec_init(sh);
	clock_arm(sh);
}

static int read_text(const char *path, char *out, size_t n)
{
	/* (not through stdio: the battery's thread uses it, and a program that ends waits for a file that is being read) */
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t r = read(fd, out, n - 1);
	close(fd);
	if (r <= 0) return -1;
	out[r] = 0;
	out[strcspn(out, "\n")] = 0;
	trim(out);
	return 0;
}

/* The charger plugged in or out (or the battery's state changed): the kernel sends a "change" device event for the
   power_supply device at once, so the bolt comes and goes when it happens instead of at the next minute. Only with the real /sys. */
static void battery_watch(struct shell *sh)
{
	sh->ue_fd = -1;
	if (strcmp(sh->sys_dir, "/sys")) return;
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
	if (fd < 0) return;
	struct sockaddr_nl a = { .nl_family = AF_NETLINK, .nl_groups = 1 };
	if (bind(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return; }
	sh->ue_fd = fd;
}

void battery_event(struct shell *sh)
{
	char buf[4096];
	int power = 0;
	for (int n = 0; n < 64; n++) {
		ssize_t r = recv(sh->ue_fd, buf, sizeof buf - 1, 0);
		if (r <= 0) break;
		buf[r] = 0;
		for (ssize_t i = 0; i < r; i += (ssize_t)strlen(buf + i) + 1)
			if (!strcmp(buf + i, "SUBSYSTEM=power_supply")) power = 1;
	}
	if (power) battery_update(sh);
}

/* The battery is read on a thread of its own, which ends with the reading. The laptop's controller takes a tenth of a second to
   answer, and until 2026-12-26 the whole shell stood still for it: at its start, every minute, at every message about the charger
   and each time the quick panel opened. The answer comes through a pipe. */
struct battery { int found, pct, charging; };
struct battery_job { char dir[300]; int fd; };

static void *battery_read(void *arg)
{
	struct battery_job j = *(struct battery_job *)arg;       /* (its own copy: the next reading may begin before this thread has ended) */
	struct battery b = { 0 };
	char p[640], v[64];
	DIR *d = opendir(j.dir);
	struct dirent *e;
	while (d && (e = readdir(d)) && !b.found) {
		if (e->d_name[0] == '.') continue;
		snprintf(p, sizeof p, "%s/%s/type", j.dir, e->d_name);
		if (read_text(p, v, sizeof v) || strcmp(v, "Battery")) continue;
		snprintf(p, sizeof p, "%s/%s/capacity", j.dir, e->d_name);
		if (read_text(p, v, sizeof v)) continue;
		b.pct = atoi(v);
		if (b.pct < 0) b.pct = 0;
		if (b.pct > 100) b.pct = 100;
		snprintf(p, sizeof p, "%s/%s/status", j.dir, e->d_name);
		b.charging = !read_text(p, v, sizeof v) && !strcmp(v, "Charging");
		b.found = 1;
	}
	if (d) closedir(d);
	if (write(j.fd, &b, sizeof b) < 0) { /* the shell ended */ }
	close(j.fd);
	return NULL;
}

void battery_update(struct shell *sh)
{
	sh->battery_at = now_ms() + 60000;
	if (sh->bat_fd >= 0) { sh->bat_again = 1; return; }
	int p[2];
	if (pipe2(p, O_CLOEXEC)) return;
	static struct battery_job job;
	snprintf(job.dir, sizeof job.dir, "%s/class/power_supply", sh->sys_dir);
	job.fd = p[1];
	sigset_t all, old;
	sigfillset(&all);
	pthread_sigmask(SIG_SETMASK, &all, &old);                /* signals are for the main thread: they must end its poll */
	pthread_attr_t at;
	pthread_attr_init(&at);
	pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
	pthread_t t;
	if (pthread_create(&t, &at, battery_read, &job)) battery_read(&job);
	pthread_attr_destroy(&at);
	pthread_sigmask(SIG_SETMASK, &old, NULL);
	sh->bat_fd = p[0];
}

void battery_begin(struct shell *sh)
{
	mallopt(M_ARENA_MAX, 1);                                 /* no memory pool of its own for that thread */
	sh->bat_fd = -1;
	battery_watch(sh);
	battery_update(sh);
}

static void battery_set(struct shell *sh, int found, int pct, int charging)
{
	if (found != sh->have_battery || pct != sh->battery_pct || charging != sh->battery_charging) {
		sh->have_battery = found;
		sh->battery_pct = pct;
		sh->battery_charging = charging;
		bar_redraw(sh);
		quick_state_changed(sh);
	}
	/* Cards at 15% and at 5% while not charging; each once per discharge (it starts again after charging or above 15%). */
	if (!found || charging || pct > 15) sh->battery_warned = 0;
	else {
		char detail[96];
		snprintf(detail, sizeof detail, "%d%% left. Plug in the charger.", pct);
		if (pct <= 5 && sh->battery_warned < 2) { sh->battery_warned = 2; cards_notify(sh, "battery", "Battery very low", detail); }
		else if (pct > 5 && sh->battery_warned < 1) { sh->battery_warned = 1; cards_notify(sh, "battery", "Battery low", detail); }
	}
}

void battery_answer(struct shell *sh)
{
	struct battery b;
	ssize_t n = read(sh->bat_fd, &b, sizeof b);
	close(sh->bat_fd);
	sh->bat_fd = -1;
	if (n == (ssize_t)sizeof b) battery_set(sh, b.found, b.pct, b.charging);
	if (sh->bat_again) { sh->bat_again = 0; battery_update(sh); }
}

/* ---- vpower -------------------------------------------------------------------------------------------------------------- */

static int unix_connect(const char *path, int nonblock)
{
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0), 0);
	if (fd < 0) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(path) >= sizeof a.sun_path) { close(fd); return -1; }
	strcpy(a.sun_path, path);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}

void power_connect(struct shell *sh)
{
	if (sh->power_fd >= 0) return;
	sh->power_fd = unix_connect(sh->power_path, 1);
	sh->power_inlen = 0;
	sh->have_power = sh->power_fd >= 0;
	if (sh->power_fd < 0) {
		/* vinit starts vpower again within a second or two when it stops, so the first tries come quickly; a vpower that
		   stays away is looked for less and less often (review 2026-11: every 2 seconds for ever kept the shell awake). */
		sh->power_retry_ms = sh->power_retry_ms ? (sh->power_retry_ms >= 15000 ? 30000 : sh->power_retry_ms * 2) : 2000;
		sh->power_retry_at = now_ms() + sh->power_retry_ms;
	} else {
		sh->power_retry_ms = 0;
		power_send(sh, "asks");                      /* it may ask here before going off (ask.c) */
		quick_state_changed(sh);
	}
}

void power_send(struct shell *sh, const char *fmt, ...)
{
	if (sh->power_fd < 0) return;
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	if (n <= 0) return;
	b[n++] = '\n';
	if (send(sh->power_fd, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) {
		close(sh->power_fd);
		sh->power_fd = -1;
		sh->have_power = 0;
		sh->power_retry_at = now_ms() + 2000;
	}
}

static void power_line(struct shell *sh, char *line)
{
	int a, b;
	char word[sizeof sh->wifi_state];
	if (sscanf(line, "volume %d %d", &a, &b) == 2) {
		sh->volume = a < 0 ? 0 : a > 100 ? 100 : a;
		sh->muted = b != 0;
	} else if (sscanf(line, "brightness %d %d", &a, &b) == 2 && b > 0) {
		sh->bright_steps = b;
		sh->bright = a < 0 ? 0 : a > b ? b : a;
	} else if (sscanf(line, "kbdlight %d %d", &a, &b) == 2 && b > 0) {
		sh->kbd_max = b;
		sh->kbd_light = a < 0 ? 0 : a > b ? b : a;
	} else if (sscanf(line, "airplane %d", &a) == 1) {
		sh->airplane = a != 0;
	} else if (sscanf(line, "powersaver %d", &a) == 1) {
		sh->saver = a != 0;
	} else if (sscanf(line, "mic %d", &a) == 1) {
		sh->mic = a != 0;
	} else if (!strncmp(line, "wifi ", 5)) {
		char ssid[80] = "";
		if (sscanf(line + 5, "%23s", word) == 1) {
			const char *rest = line + 5 + strlen(word);
			while (*rest == ' ') rest++;
			snprintf(ssid, sizeof ssid, "%s", strcmp(rest, "-") ? rest : "");
			snprintf(sh->wifi_state, sizeof sh->wifi_state, "%s", word);
			snprintf(sh->wifi_ssid, sizeof sh->wifi_ssid, "%s", ssid);
		}
	} else if (!strncmp(line, "ask poweroff", 12) || !strncmp(line, "ask reboot", 10)) {
		ask_power(sh, line[4] == 'r', strstr(line, " button") != NULL);
		return;
	} else if (!strcmp(line, "notice restarted")) {
		cards_notify(sh, "restart", "Desktop restarted", "It stopped because of a problem and was started again.");
		return;
	} else if (sscanf(line, "notice wifi-off %d", &a) == 1) {    /* vpower's search time limit (2026-11-22) */
		char d[160];
		snprintf(d, sizeof d, "No saved network was found for %d minute%s. It stays off until you turn it on with the Wi-Fi tile.",
		         a, a == 1 ? "" : "s");
		cards_notify(sh, "wifi-off", "Wi-Fi turned off", d);
		return;
	} else if (!strncmp(line, "osd ", 4)) {
		char text[64];
		int v, m;
		const char *p = line + 4;
		const char *bar1 = strchr(p, '|');
		if (bar1 && sscanf(bar1 + 1, "%d|%d", &v, &m) == 2) {
			snprintf(text, sizeof text, "%.*s", (int)(bar1 - p) < 63 ? (int)(bar1 - p) : 63, p);
			cards_level(sh, text, v, m);
		}
		return;
	} else return;
	bar_redraw(sh);
	quick_state_changed(sh);
}

void power_read(struct shell *sh)
{
	if (sh->power_fd < 0) return;
	ssize_t n = recv(sh->power_fd, sh->power_in + sh->power_inlen, sizeof sh->power_in - 1 - sh->power_inlen, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
		close(sh->power_fd);
		sh->power_fd = -1;
		sh->have_power = 0;
		sh->power_retry_at = now_ms() + 2000;
		return;
	}
	if (n < 0) return;
	sh->power_inlen += (size_t)n;
	sh->power_in[sh->power_inlen] = 0;
	char *nl;
	while ((nl = memchr(sh->power_in, '\n', sh->power_inlen))) {
		*nl = 0;
		power_line(sh, sh->power_in);
		size_t used = (size_t)(nl - sh->power_in) + 1;
		memmove(sh->power_in, sh->power_in + used, sh->power_inlen - used);
		sh->power_inlen -= used;
		sh->power_in[sh->power_inlen] = 0;
	}
	if (sh->power_inlen >= sizeof sh->power_in - 1) sh->power_inlen = 0;     /* a line that is far too long */
}

/* ---- starting an app ----------------------------------------------------------------------------------------------------- */

/* ---- the internet question ------------------------------------------------------------
   An app that is not on the trusted list (Voidix's own apps: the files in /usr/share/voidix/trusted.d, plus
   /etc/voidix/trusted) is asked about once, at its first start: "Allow internet for APP?". The answer goes to
   /etc/voidix/network ("ID allow" or "ID deny", the last line counts); vapp reads it when it makes the app's sandbox. */

static int in_list(const char *path, const char *id)
{
	FILE *f = fopen(path, "re");
	if (!f) return 0;
	char line[256];
	int yes = 0;
	while (!yes && fgets(line, sizeof line, f)) {
		char *h = strchr(line, '#');
		if (h) *h = 0;
		for (char *t = strtok(line, " \t\r\n"); t; t = strtok(NULL, " \t\r\n"))
			if (!strcmp(t, id)) { yes = 1; break; }
	}
	fclose(f);
	return yes;
}

int app_trusted(const char *id)
{
	DIR *d = opendir("/usr/share/voidix/trusted.d");
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.') continue;
			char p[512];
			snprintf(p, sizeof p, "/usr/share/voidix/trusted.d/%s", e->d_name);
			if (in_list(p, id)) { closedir(d); return 1; }
		}
		closedir(d);
	}
	return in_list("/etc/voidix/trusted", id);
}

static int net_decided(const char *id)
{
	FILE *f = fopen("/etc/voidix/network", "re");
	if (!f) return -1;
	char line[256], a[64], b[16];
	int d = -1;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%63s %15s", a, b) == 2 && !strcmp(a, id)) d = !strcmp(b, "allow");
	fclose(f);
	return d;
}

int net_decide(const char *id, int allow)
{
	mkdir("/etc/voidix", 0755);
	FILE *f = fopen("/etc/voidix/network", "ae");
	if (!f) { shell_log("cannot save the internet choice for %s: %s", id, strerror(errno)); return -1; }
	fprintf(f, "%s %s\n", id, allow ? "allow" : "deny");
	fclose(f);
	shell_log("internet for %s: %s", id, allow ? "allowed" : "not allowed");
	return 0;
}

int launch_app(struct shell *sh, struct app *a)
{
	if (!app_trusted(a->id) && net_decided(a->id) < 0) {
		cards_ask_network(sh, a);                 /* it starts when the question is answered */
		return 0;
	}
	return launch_app_now(sh, a);
}

/* Ask vinit to start the app: "launch ID" on its socket, answered by "ok" or "error REASON". The answer is read later from
   the main loop (launches_events), so the shell never waits for it. Returns 0, or -1 if vinit cannot be
   reached at all. A start that is still under way (no window yet) is not asked for again. */
#define START_MS 20000
int launch_app_now(struct shell *sh, struct app *a)
{
	long long now = now_ms();
	if (a->starting_until && now < a->starting_until) { shell_log("%s is still starting: not started again", a->id); return 0; }
	int slot = -1;
	for (int i = 0; i < MAX_LAUNCHES; i++) if (sh->launches[i].fd <= 0) { slot = i; break; }
	if (slot < 0) { shell_log("cannot start %s: too many starts at once", a->id); return -1; }
	int fd = unix_connect(sh->launch_path, 1);                   /* never waits: process 1 answers at once or not at all */
	if (fd < 0) { shell_log("cannot start %s: no connection to vinit (%s)", a->id, strerror(errno)); return -1; }
	char msg[100];
	int n = snprintf(msg, sizeof msg, "launch %s\n", a->id);
	if (send(fd, msg, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) != n) {
		shell_log("cannot start %s: %s", a->id, strerror(errno));
		close(fd);
		return -1;
	}
	sh->launches[slot] = (struct launch){ .fd = fd, .until = now + 3000 };
	snprintf(sh->launches[slot].id, sizeof sh->launches[slot].id, "%s", a->id);
	a->starting_until = now + START_MS;
	return 0;
}

static void launch_done(struct shell *sh, struct launch *l, const char *answer)
{
	struct app *a = app_by_id(sh, l->id);
	close(l->fd);
	l->fd = 0;
	if (!a || !strncmp(answer, "ok", 2)) return;
	a->starting_until = 0;
	shell_log("cannot start %s: %s", a->id, answer[0] ? answer : "no answer");
	char t[160];
	snprintf(t, sizeof t, "Could not start %s", a->name);
	cards_notify(sh, "close", t, "The system would not start it. The reason is in the log.");
}

int launches_pollfds(struct shell *sh, struct pollfd *pf, int *idx, int np)
{
	for (int i = 0; i < MAX_LAUNCHES; i++) {
		idx[i] = -1;
		if (sh->launches[i].fd > 0) { idx[i] = np; pf[np++] = (struct pollfd){ .fd = sh->launches[i].fd, .events = POLLIN }; }
	}
	return np;
}

void launches_events(struct shell *sh, const struct pollfd *pf, const int *idx)
{
	for (int i = 0; i < MAX_LAUNCHES; i++) {
		struct launch *l = &sh->launches[i];
		if (idx[i] < 0 || l->fd <= 0 || !(pf[idx[i]].revents & (POLLIN | POLLHUP | POLLERR))) continue;
		char buf[200] = "";
		ssize_t r = recv(l->fd, buf, sizeof buf - 1, MSG_DONTWAIT);
		if (r < 0 && errno == EAGAIN) continue;
		if (r > 0) { buf[r] = 0; buf[strcspn(buf, "\n")] = 0; }
		launch_done(sh, l, buf);
	}
}

long long launches_deadline(struct shell *sh)
{
	long long d = LLONG_MAX;
	for (int i = 0; i < MAX_LAUNCHES; i++) if (sh->launches[i].fd > 0 && sh->launches[i].until < d) d = sh->launches[i].until;
	return d;
}

void launches_tick(struct shell *sh, long long now)
{
	for (int i = 0; i < MAX_LAUNCHES; i++)
		if (sh->launches[i].fd > 0 && now >= sh->launches[i].until) launch_done(sh, &sh->launches[i], "");
}

/* ---- timers --------------------------------------------------------------------------------------------------------------- */

/* ---- who is recording --------------------------------------------------------------------------------- */

/* vaudio (the sound mixer) lists the apps that are recording, one name per line ("-" = a program that is not an app), in
   /run/vaudio/recording. The shell watches that file (inotify: it costs nothing while nothing changes) and shows a card when
   a name appears that was not there before. The card is only for the user's information; nothing here can allow or stop a
   recording. */

static void rec_read(struct shell *sh, char names[][64], int *n)
{
	*n = 0;
	FILE *f = fopen(sh->rec_path, "re");
	if (!f) return;
	char line[64];
	while (*n < 6 && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!line[0]) continue;
		snprintf(names[*n], 64, "%.63s", line);
		(*n)++;
	}
	fclose(f);
}

void rec_event(struct shell *sh)
{
	if (sh->rec_fd >= 0) {
		char b[1024];
		while (read(sh->rec_fd, b, sizeof b) > 0) {}                   /* only "something changed" matters: the file is read again */
	}
	char now[6][64];
	int n;
	rec_read(sh, now, &n);
	for (int i = 0; i < n; i++) {
		int known = 0;
		for (int k = 0; k < sh->rec_n; k++) if (!strcmp(now[i], sh->rec_names[k])) known = 1;
		if (known) continue;
		char detail[160];
		struct app *a = strcmp(now[i], "-") ? app_by_id(sh, now[i]) : NULL;
		if (!strcmp(now[i], "-")) snprintf(detail, sizeof detail, "A program that is not an app is recording.");
		else snprintf(detail, sizeof detail, "%.100s is recording.", a ? a->name : now[i]);
		cards_notify(sh, "mic", "Microphone in use", detail);
	}
	for (int i = 0; i < n; i++) memcpy(sh->rec_names[i], now[i], 64);
	sh->rec_n = n;
}

void rec_init(struct shell *sh)
{
	sh->rec_fd = -1;
	if (!sh->rec_path) sh->rec_path = "/run/vaudio/recording";
	char dir[300];
	snprintf(dir, sizeof dir, "%s", sh->rec_path);
	char *sl = strrchr(dir, '/');
	if (!sl) return;
	*sl = 0;
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd < 0) return;
	if (inotify_add_watch(fd, dir[0] ? dir : "/", IN_MOVED_TO | IN_CLOSE_WRITE | IN_CREATE | IN_DELETE) < 0) { close(fd); return; }   /* retried with the clock */
	sh->rec_fd = fd;
	rec_read(sh, sh->rec_names, &sh->rec_n);                           /* who records now: no card for that (the shell was restarted) */
}

void data_init(struct shell *sh)
{
	sh->power_fd = -1;
	sh->rec_fd = -1;
	snprintf(sh->wifi_state, sizeof sh->wifi_state, "unknown");
	sh->bright_steps = 0;                               /* until vpower says there is a screen whose brightness it can set */
	data_load_apps(sh);
	pins_load(sh);
	rec_init(sh);
	long long now = now_ms();
	clock_update(sh, now);
	struct pollfd bat = { .fd = sh->bat_fd, .events = POLLIN };
	if (sh->bat_fd >= 0 && poll(&bat, 1, 300) > 0) battery_answer(sh);     /* (asked for at the start: there by now) */
	sh->clock_fd = timerfd_create(CLOCK_REALTIME, TFD_NONBLOCK | TFD_CLOEXEC);
	clock_arm(sh);
}

/* When something here is due (LLONG_MAX: nothing; the clock and the battery have their timer). */
long long data_next_deadline(struct shell *sh)
{
	long long d = LLONG_MAX;
	if (sh->clock_fd < 0) {                                      /* no timer on the wall clock: count the time, as it used to be */
		d = sh->clock_at;
		if (sh->battery_at < d) d = sh->battery_at;
	}
	if (sh->power_fd < 0 && sh->power_retry_at < d) d = sh->power_retry_at;
	return d;
}

void data_tick(struct shell *sh, long long now)
{
	if (sh->clock_fd < 0) {
		if (now >= sh->clock_at) clock_update(sh, now);
		if (now >= sh->battery_at) { battery_update(sh); if (sh->rec_fd < 0) rec_init(sh); }
	}
	if (sh->power_fd < 0 && now >= sh->power_retry_at) power_connect(sh);
}
