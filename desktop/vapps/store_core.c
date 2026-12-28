/* See store_core.h. */
#define _GNU_SOURCE
#include "store_core.h"
#include "vk.h"
#include "vk_grow.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char *sc_path(const char *fmt, ...)
{
	static char b[8][700];
	static int k;
	static const char *root;
	if (!root) root = getenv("VSTORE_ROOT") ? getenv("VSTORE_ROOT") : "";
	char *o = b[k++ & 7], t[600];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	snprintf(o, 700, "%.90s%s", root, t);
	return o;
}

const char *sc_home(void)
{
	static char h[256];
	if (!h[0]) {
		struct passwd *pw = getpwuid(0);
		snprintf(h, sizeof h, "%s", pw && pw->pw_dir && pw->pw_dir[0] == '/' && pw->pw_dir[1] ? pw->pw_dir : "/home/voidix");
	}
	return h;
}

int sc_valid_id(const char *s)
{
	size_t n = strlen(s);
	if (!n || n > 63 || s[0] == '.') return 0;
	for (size_t i = 0; i < n; i++)
		if (!(isalnum((unsigned char)s[i]) || s[i] == '-' || s[i] == '_' || s[i] == '.')) return 0;
	return 1;
}

/* Numbers in it are compared as numbers, the rest as text. */
int sc_vercmp(const char *a, const char *b)
{
	while (*a || *b) {
		if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
			while (*a == '0') a++;
			while (*b == '0') b++;
			size_t la = strspn(a, "0123456789"), lb = strspn(b, "0123456789");
			if (la != lb) return la < lb ? -1 : 1;
			int c = strncmp(a, b, la);
			if (c) return c;
			a += la;
			b += lb;
			continue;
		}
		if (*a != *b) return (unsigned char)*a < (unsigned char)*b ? -1 : 1;
		a++;
		b++;
	}
	return 0;
}

char *sc_read(const char *path, size_t max)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	struct stat st;
	if (fd < 0) return NULL;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { close(fd); return NULL; }
	/* As much memory as the file is long. One of /proc and /sys says 0 or 4096: more when it is full. */
	size_t n = 0, cap = st.st_size > 0 && (size_t)st.st_size < max ? (size_t)st.st_size + 1 : max < 4096 ? max : 4096;
	char *b = malloc(cap + 1);
	ssize_t r;
	while (b && n < max && (r = read(fd, b + n, cap - n)) > 0) {
		if ((n += (size_t)r) < cap || cap == max) continue;
		cap = cap < max / 2 ? 2 * cap : max;
		char *g = realloc(b, cap + 1);
		if (!g) free(b);
		b = g;
	}
	close(fd);
	if (b) b[n] = 0;
	return b;
}

int sc_write(const char *path, const char *text, unsigned mode)
{
	char t[720];
	snprintf(t, sizeof t, "%s.new", path);
	unlink(t);
	int fd = open(t, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, mode);
	if (fd < 0) return -1;
	size_t n = strlen(text);
	int bad = write(fd, text, n) != (ssize_t)n || fchmod(fd, mode) || fsync(fd);
	if (close(fd)) bad = 1;
	if (bad || rename(t, path)) { unlink(t); return -1; }
	return 0;
}

static void trim(char *s)
{
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
	char *p = s;
	while (isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

static char *text_of(const char *s) { char *d = strdup(s); if (!d) abort(); return d; }

static const char *const keys[SCK_N] = { "name", "about", "text", "note", "group", "icon", "version", "from", "uses", "place", "keep", "own",
                                         "data", "package", "source", "check", "user", "gpu", "source-intel", "source-amd", "source-nvidia" };

int sc_read_info(const char *path, struct sc_app *a)
{
	for (int i = 0; i < SCK_N; i++) if (!a->text[i]) a->text[i] = text_of("");
	char *b = sc_read(path, 256 * 1024), *sv = NULL;
	if (!b) return -1;
	for (char *l = strtok_r(b, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		if (l[0] == '#') continue;
		char *eq = strchr(l, '='), *v = eq + 1;
		if (!eq) continue;
		*eq = 0;
		trim(l);
		trim(v);
		if (!strcmp(l, "download")) a->download = atoll(v);
		else if (!strcmp(l, "size")) a->size = atoll(v);
		else if (!strcmp(l, "internet")) a->internet = !strcmp(v, "yes");
		else if (!strcmp(l, "background")) a->background = !strcmp(v, "yes");
		else if (!strcmp(l, "updates")) a->itself = !strcmp(v, "itself");
		else if (!strcmp(l, "system")) a->system = !strcmp(v, "yes");
		else for (int i = 0; i < SCK_N; i++) {
			if (strcmp(l, keys[i])) continue;
			char *n = NULL;                          /* a key given again adds a line */
			if (a->text[i][0]) { if (asprintf(&n, "%s\n%s", a->text[i], v) < 0) abort(); }
			else n = text_of(v);
			free(a->text[i]);
			a->text[i] = n;
		}
	}
	free(b);
	return 0;
}

void sc_free(struct sc_app *a)
{
	for (int i = 0; i < SCK_N; i++) free(a->text[i]);
	memset(a, 0, sizeof *a);
}

struct sc_app *sc_find(struct sc_app *list, int n, const char *id)
{
	for (int i = 0; i < n; i++) if (!strcmp(list[i].id, id)) return &list[i];
	return NULL;
}

/* Its state file: "WORDS<tab>DONE<tab>TOTAL<tab>PID" while there is work, "!WHY" after it failed. */
void sc_state(struct sc_app *a)
{
	a->doing[0] = a->error[0] = 0;
	a->done = a->total = 0;
	char *b = sc_read(sc_path(SC_RUN "/%s", a->id), 1000);
	if (!b) return;
	b[strcspn(b, "\n")] = 0;
	int pid = 0;
	if (b[0] == '!') snprintf(a->error, sizeof a->error, "%s", b + 1);
	else if (sscanf(b, "%39[^\t]\t%lld\t%lld\t%d", a->doing, &a->done, &a->total, &pid) == 4) {
		char p[40];
		snprintf(p, sizeof p, "/proc/%d", pid);
		if (access(p, F_OK)) { a->doing[0] = 0; snprintf(a->error, sizeof a->error, "It was stopped before it was done. Try again."); }
	} else a->doing[0] = 0;
	free(b);
}

static int group_running(const char *id)
{
	char *b = sc_read(sc_path("/sys/fs/cgroup/apps/%s/cgroup.procs", id), 64);
	int yes = b && b[0];
	free(b);
	return yes;
}

int sc_look_running(struct sc_app *list, int n)
{
	int other = 0;
	for (int i = 0; i < n; i++) {
		int now = group_running(list[i].id);
		other |= now != list[i].running;
		list[i].running = now;
	}
	return other;
}

/* The version of the system that starts next. (vx makes a new one for every change.) */
static int next_system(void)
{
	char *b = sc_read(sc_path("/var/lib/vx/boot"), 4000), *c = b ? strstr(b, "current") : NULL;
	int gen = 0;
	if (c && (c = strchr(c, '='))) gen = atoi(c + 1);
	free(b);
	return gen;
}

/* Is a package's file gone in it? */
static int gone_next(const char *id, int gen)
{
	return gen > 0 && !access(sc_path("/var/lib/vx/generations/%d/share/apps", gen), F_OK) && access(sc_path("/var/lib/vx/generations/%d/share/apps/%s.app", gen, id), F_OK);
}

/* An installed app the catalogue does not know: its name and icon from its description file. */
static void from_app_file(struct sc_app *a, const char *path)
{
	struct sc_app t = { 0 };
	sc_read_info(path, &t);
	if (!SC(a, NAME)[0]) { free(SC(a, NAME)); SC(a, NAME) = text_of(SC(&t, NAME)[0] ? SC(&t, NAME) : a->id); }
	if (SC(&t, ICON)[0]) {                          /* an installed app has its own picture */
		int keep = !strncmp(SC(&t, ICON), "vk:", 3) && SC(a, ICON)[0];
		if (!keep) { free(SC(a, ICON)); SC(a, ICON) = text_of(SC(&t, ICON)); }
	}
	sc_free(&t);
}

/* Bit 0: a card by Intel, 1: AMD, 2: NVIDIA. By the card itself, not by its driver: a new card may have none yet. */
static const char *const gpu_makers[3] = { "intel", "amd", "nvidia" };

static int gpu_cards(void)
{
	static int have = -1;
	if (have >= 0) return have;
	have = 0;
	DIR *d = opendir(sc_path("/sys/bus/pci/devices"));
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char *class = sc_read(sc_path("/sys/bus/pci/devices/%.40s/class", e->d_name), 20), *maker = NULL;
		if (class && !strncmp(class, "0x03", 4) && (maker = sc_read(sc_path("/sys/bus/pci/devices/%.40s/vendor", e->d_name), 20))) {
			long v = strtol(maker, NULL, 16);
			have |= v == 0x8086 ? 1 : v == 0x1002 ? 2 : v == 0x10de ? 4 : 0;
		}
		free(class);
		free(maker);
	}
	if (d) closedir(d);
	return have;
}

static int word_in(const char *words, const char *w)
{
	size_t n = strlen(w);
	for (const char *p = words; (p = strstr(p, w)); p += n)
		if ((p == words || isspace((unsigned char)p[-1])) && (!p[n] || isspace((unsigned char)p[n]))) return 1;
	return 0;
}

const char *sc_gpus(const struct sc_app *a, char *out, size_t cap)
{
	size_t n = 0;
	out[0] = 0;
	if (!SC(a, GPU)[0]) return out;
	int have = gpu_cards();
	for (int i = 0; i < 3; i++)
		if (have >> i & 1 && word_in(SC(a, GPU), gpu_makers[i]) && n < cap) n += (size_t)snprintf(out + n, cap - n, "%s%s", n ? " " : "", gpu_makers[i]);
	return out;
}

/* Was the installed app made (its .store: gpu = MAKER...) for the graphics cards that are in this computer now? */
static int lacks_drivers(const struct sc_app *a, const char *store)
{
	char now[40], made[80] = "", *sv = NULL;
	if (!sc_gpus(a, now, sizeof now)[0]) return 0;
	const char *v = strstr(store, "gpu = ");
	if (v) sscanf(v + 6, "%79[^\n]", made);
	else snprintf(made, sizeof made, "intel");      /* (before 2026-12-27 Steam had only Intel's) */
	for (char *w = strtok_r(now, " ", &sv); w; w = strtok_r(NULL, " ", &sv)) if (!word_in(made, w)) return 1;
	return 0;
}

/* gen: next_system(); newer: what the last look for updates found, a line for each app. */
static void installed(struct sc_app *a, int gen, const char *newer)
{
	char *n = NULL;
	a->where = SC_NONE;
	a->have[0] = a->newest[0] = 0;
	a->gone = a->update = a->fit = 0;
	const char *sys = sc_path("/usr/share/apps/%s.app", a->id), *add = sc_path(SC_APPS "/%s.app", a->id);
	if (!access(sys, F_OK)) { a->where = SC_SYSTEM; a->gone = gone_next(a->id, gen); }
	if (!access(add, F_OK) && (a->where == SC_NONE || a->gone)) { a->where = SC_ADDON; a->gone = 0; }     /* (a kit moved it here: from the restart on) */
	if (a->where != SC_NONE) from_app_file(a, a->where == SC_ADDON ? add : sys);
	if (a->where == SC_ADDON && (n = sc_read(sc_path(SC_APPS "/%s/.store", a->id), 2000))) {
		char *v = strstr(n, "version = ");
		if (v) sscanf(v + 10, "%63[^\n]", a->have);
		if ((v = strstr(n, "size = "))) a->size = atoll(v + 7);
		a->fit = lacks_drivers(a, n);
	}
	free(n);
	if (a->where == SC_SYSTEM && !a->system) {
		n = sc_read(sc_path("/usr/lib/vx/db/%s/meta", SC(a, PACKAGE)[0] ? SC(a, PACKAGE) : a->id), 4000);
		char *v = n ? strstr(n, "version = ") : NULL;
		if (v) sscanf(v + 10, "%63[^\n]", a->have);
		free(n);
	}
	snprintf(a->newest, sizeof a->newest, "%s", SC(a, VERSION));
	if (SC(a, CHECK)[0]) {
		char line[200], id[64], v[64];
		for (const char *l = newer; l && *l; l += strcspn(l, "\n"), l += *l == '\n') {
			snprintf(line, sizeof line, "%.*s", (int)strcspn(l, "\n"), l);
			if (sscanf(line, "%63s %63s", id, v) == 2 && !strcmp(id, a->id)) snprintf(a->newest, sizeof a->newest, "%s", v);
		}
	}
	/* (an app that updates itself: `version` counts what Voidix adds to it, and an update is only that) */
	a->update = a->where == SC_ADDON && a->have[0] && a->newest[0] && sc_vercmp(a->have, a->newest) < 0;
	a->update |= a->fit;
	a->running = group_running(a->id);
}

static struct sc_app *add(struct sc_app **list, int *cap, int *n, const char *id)
{
	struct sc_app *g = vk_grow(*list, cap, *n + 1, sizeof **list);
	if (!g) return NULL;
	*list = g;
	struct sc_app *a = &g[*n];
	memset(a, 0, sizeof *a);
	snprintf(a->id, sizeof a->id, "%s", id);
	for (int i = 0; i < SCK_N; i++) a->text[i] = text_of("");
	(*n)++;
	return a;
}

static int by_name(const void *x, const void *y) { return strcasecmp(SC((const struct sc_app *)x, NAME), SC((const struct sc_app *)y, NAME)); }

int sc_load(struct sc_app **list, int *cap, int n)
{
	for (int i = 0; i < n; i++) sc_free(&(*list)[i]);
	n = 0;
	struct dirent *e;
	DIR *d = opendir(sc_path(SC_STORE "/catalog"));
	while (d && (e = readdir(d))) {
		if (!sc_valid_id(e->d_name) || access(sc_path(SC_STORE "/catalog/%s/info", e->d_name), R_OK)) continue;
		struct sc_app *a = add(list, cap, &n, e->d_name);
		if (a) sc_read_info(sc_path(SC_STORE "/catalog/%s/info", e->d_name), a);
	}
	if (d) closedir(d);
	static const char *const dirs[2] = { "/usr/share/apps", SC_APPS };
	for (int k = 0; k < 2; k++) {
		d = opendir(sc_path("%s", dirs[k]));
		while (d && (e = readdir(d))) {
			size_t l = strlen(e->d_name);
			char id[64];
			if (l < 5 || l > 67 || strcmp(e->d_name + l - 4, ".app")) continue;
			snprintf(id, sizeof id, "%.*s", (int)l - 4, e->d_name);
			if (!sc_valid_id(id) || sc_find(*list, n, id)) continue;
			struct sc_app *a = add(list, cap, &n, id);
			if (a) a->local = 1;
		}
		if (d) closedir(d);
	}
	int gen = next_system();
	char *newer = sc_read(sc_path(SC_STORE "/newest"), 16000);
	for (int i = 0; i < n; i++) { installed(&(*list)[i], gen, newer); sc_state(&(*list)[i]); }
	free(newer);
	if (n > 1) qsort(*list, (size_t)n, sizeof **list, by_name);
	return n;
}
