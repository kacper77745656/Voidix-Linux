/* Whole-system generations (decided 2026-10-15).
 *
 * On an installed Voidix the system files live in
 *   /var/lib/vx/generations/N        (what is mounted read-only at /usr)
 * and /var/lib/vx/boot says which one boots next ("current"), which one to
 * fall back to ("previous") and how many boots of current have not been
 * confirmed yet ("tries", reset by vinit after a successful start).
 *
 * An install or remove builds generation N+1 beside the others: a copy of
 * the current one made of hard links (no extra disk space for unchanged
 * files), changed inside a staging folder, then switched on for the next
 * restart in one step. Interrupted updates leave only the staging folder,
 * which the next update deletes. vx writes changed files as new files and
 * renames them, so a hard-linked file is never modified in place. */
#define _GNU_SOURCE
#include "vx.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define GENS "var/lib/vx/generations"
#define STATE "var/lib/vx/boot"
#define STAGE "var/lib/vx/stage"

struct gstate { int current, previous, tries, failed; };

static char *path(const char *root, const char *rel)
{
	return xasprintf("%s/%s", root, rel);
}

int gen_enabled(const char *root)
{
	char *p = path(root, GENS);
	struct stat st;
	int r = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
	free(p);
	return r;
}

static int gen_exists(const char *root, int g)
{
	if (g <= 0) return 0;
	char *p = xasprintf("%s/" GENS "/%d", root, g);
	struct stat st;
	int r = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
	free(p);
	return r;
}

static int highest(const char *root)
{
	char *p = path(root, GENS);
	DIR *d = opendir(p);
	free(p);
	int hi = 0;
	struct dirent *e;
	while (d && (e = readdir(d))) {
		int g = atoi(e->d_name);
		if (g > hi) hi = g;
	}
	if (d) closedir(d);
	return hi;
}

static void read_state(const char *root, struct gstate *s)
{
	memset(s, 0, sizeof *s);
	char *p = path(root, STATE);
	FILE *f = fopen(p, "r");
	free(p);
	if (f) {
		char line[128], k[32];
		int v;
		while (fgets(line, sizeof line, f))
			if (sscanf(line, " %31[a-z] = %d", k, &v) == 2) {
				if (!strcmp(k, "current")) s->current = v;
				else if (!strcmp(k, "previous")) s->previous = v;
				else if (!strcmp(k, "tries")) s->tries = v;
				else if (!strcmp(k, "failed")) s->failed = v;
			}
		fclose(f);
	}
	if (!gen_exists(root, s->current)) s->current = highest(root);
}

static int write_state(const char *root, const struct gstate *s)
{
	char text[512];
	int n = snprintf(text, sizeof text,
			 "# System versions (generations). Written by vx; vunlock and vinit update tries.\n"
			 "current = %d\nprevious = %d\ntries = %d\n", s->current, s->previous, s->tries);
	if (s->failed) n += snprintf(text + n, sizeof text - n, "failed = %d\n", s->failed);
	char *p = path(root, STATE);
	int r = write_file(p, text, n, 0644);
	free(p);
	return r;
}

/* Copy a folder tree as hard links (folders and symlinks are recreated). */
static int link_tree(int src, int dst)
{
	DIR *d = fdopendir(dup(src));
	if (!d) return -1;
	struct dirent *e;
	int r = 0;
	while (!r && (e = readdir(d))) {
		const char *n = e->d_name;
		if (!strcmp(n, ".") || !strcmp(n, "..")) continue;
		struct stat st;
		if (fstatat(src, n, &st, AT_SYMLINK_NOFOLLOW)) { r = -1; break; }
		if (S_ISDIR(st.st_mode)) {
			if (mkdirat(dst, n, 0700)) { r = -1; break; }
			int s2 = openat(src, n, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			int d2 = openat(dst, n, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			if (s2 < 0 || d2 < 0) r = -1;
			else r = link_tree(s2, d2);
			if (!r) r = fchmod(d2, st.st_mode & 07777);
			if (s2 >= 0) close(s2);
			if (d2 >= 0) close(d2);
		} else if (S_ISLNK(st.st_mode)) {
			char buf[4096];
			ssize_t l = readlinkat(src, n, buf, sizeof buf - 1);
			if (l < 0) { r = -1; break; }
			buf[l] = 0;
			r = symlinkat(buf, dst, n);
		} else if (S_ISREG(st.st_mode)) {
			r = linkat(src, n, dst, n, 0);
		}
	}
	closedir(d);
	return r;
}

static void remove_tree_at(int dir, const char *name)
{
	int fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd >= 0) {
		DIR *d = fdopendir(fd);
		struct dirent *e;
		while (d && (e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			if (e->d_type == DT_DIR) remove_tree_at(fd, e->d_name);
			else if (unlinkat(fd, e->d_name, 0) && errno == EISDIR) remove_tree_at(fd, e->d_name);
		}
		if (d) closedir(d); else close(fd);
	}
	unlinkat(dir, name, AT_REMOVEDIR);
}

static void remove_tree(const char *p)
{
	char *parent = xstrdup(p), *slash = strrchr(parent, '/');
	if (!slash) { free(parent); return; }
	*slash = 0;
	int d = open(*parent ? parent : "/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (d >= 0) { remove_tree_at(d, slash + 1); close(d); }
	free(parent);
}

/* The generation this system is running, 0 if unknown. vinit tells its services (VOIDIX_GENERATION), but a shell started
 * from the terminal does not get that variable: so, failing that, find the folder that is mounted at /usr (the same
 * device and inode as one of the generation folders). Without this, two vx runs in one boot (kit m15: install, then
 * remove) deleted the generation that was running, and the running system lost /usr until the restart (2026-11-21). */
static int running(const char *root)
{
	const char *g = *root ? NULL : getenv("VOIDIX_GENERATION");
	if (g && atoi(g) > 0) return atoi(g);
	struct stat u, s;
	char *usr = path(root, "usr");               /* (in another root: the one that is there as /usr, if any) */
	int none = stat(usr, &u);
	free(usr);
	if (none) return 0;
	for (int n = highest(root); n > 0; n--) {
		char *p = xasprintf("%s/" GENS "/%d", root, n);
		int same = stat(p, &s) == 0 && s.st_dev == u.st_dev && s.st_ino == u.st_ino;
		free(p);
		if (same) return n;
	}
	return 0;
}

/* Start an update: returns the staging root to install into. */
char *gen_begin(const char *root, int *base_out, int *new_out)
{
	char *stage = path(root, STAGE);
	struct stat st;
	if (lstat(stage, &st) == 0) {
		warn("removing an unfinished update from before");
		remove_tree(stage);
	}
	struct gstate s;
	read_state(root, &s);
	if (!gen_exists(root, s.current)) die("no system version found in /" GENS);
	int n = highest(root) + 1;
	char *src = xasprintf("%s/" GENS "/%d", root, s.current);
	char *usr = xasprintf("%s/usr", stage);
	if (mkdir(stage, 0755) || mkdir(usr, 0755)) die("cannot create %s: %s", stage, strerror(errno));
	int sfd = open(src, O_RDONLY | O_DIRECTORY | O_CLOEXEC), dfd = open(usr, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (sfd < 0 || dfd < 0 || link_tree(sfd, dfd)) die("cannot copy system version %d: %s", s.current, strerror(errno));
	if (fstat(sfd, &st) == 0) fchmod(dfd, st.st_mode & 07777);
	close(sfd);
	close(dfd);
	free(src);
	free(usr);
	*base_out = s.current;
	*new_out = n;
	info("preparing system version %d from version %d", n, s.current);
	return stage;
}

/* Finish an update: ok != 0 makes it the version used at the next restart. */
int gen_finish(const char *root, char *stage, int base, int n, int ok)
{
	if (!ok) {
		remove_tree(stage);
		free(stage);
		warn("update failed: nothing changed (system version %d stays)", base);
		return 1;
	}
	char *usr = xasprintf("%s/usr", stage), *dst = xasprintf("%s/" GENS "/%d", root, n);
	if (rename(usr, dst)) die("cannot finish system version %d: %s", n, strerror(errno));
	rmdir(stage);
	struct gstate s;
	read_state(root, &s);
	int run = running(root);
	s.previous = gen_exists(root, run) ? run : base;
	s.current = n;
	s.tries = 0;
	s.failed = 0;
	if (write_state(root, &s)) die("cannot write /" STATE);
	/* Keep the new version and the fallback; delete the rest. */
	for (int g = highest(root); g > 0; g--) {
		if (g == s.current || g == s.previous || g == run || !gen_exists(root, g)) continue;
		char *old = xasprintf("%s/" GENS "/%d", root, g);
		remove_tree(old);
		free(old);
		info("removed old system version %d", g);
	}
	info("system version %d is ready; it starts at the next restart (fallback: version %d)", n, s.previous);
	free(usr);
	free(dst);
	free(stage);
	return 0;
}

int gen_list(const char *root)
{
	struct gstate s;
	read_state(root, &s);
	int run = running(root);
	for (int g = 1; g <= highest(root); g++) {
		if (!gen_exists(root, g)) continue;
		printf("%4d  %s%s%s%s\n", g, g == s.current ? "next start  " : "",
		       g == s.previous ? "fallback  " : "", g == run ? "running now  " : "",
		       g == s.failed ? "failed to start" : "");
	}
	if (s.tries) printf("version %d has started %d time(s) without being confirmed\n", s.current, s.tries);
	return 0;
}

int gen_use_previous(const char *root)
{
	struct gstate s;
	read_state(root, &s);
	if (!gen_exists(root, s.previous)) { warn("there is no previous system version"); return 1; }
	int c = s.current;
	s.current = s.previous;
	s.previous = c;
	s.tries = 0;
	if (write_state(root, &s)) die("cannot write /" STATE);
	info("system version %d starts at the next restart (version %d becomes the fallback)", s.current, c);
	return 0;
}
