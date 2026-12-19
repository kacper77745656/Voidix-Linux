/* fops: see fops.h. */
#define _GNU_SOURCE
#include "fops.h"
#include "../vkit/vk_grow.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#define TRASH_INFO ".info"
#define MAX_HITS 1000
#define MAX_DEPTH 40

/* ---- names ----------------------------------------------------------------------------------------------------------------- */

static int natural_cmp(const char *a, const char *b)
{
	while (*a && *b) {
		if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
			const char *ea = a, *eb = b;
			while (*a == '0') a++;
			while (*b == '0') b++;
			size_t la = 0, lb = 0;
			while (isdigit((unsigned char)a[la])) la++;
			while (isdigit((unsigned char)b[lb])) lb++;
			if (la != lb) return la < lb ? -1 : 1;
			int c = strncmp(a, b, la);
			if (c) return c < 0 ? -1 : 1;
			a += la;
			b += lb;
			(void)ea; (void)eb;
			continue;
		}
		int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
		if (ca != cb) return ca < cb ? -1 : 1;
		a++;
		b++;
	}
	if (*a) return 1;
	if (*b) return -1;
	return 0;
}

static int entry_cmp(const void *x, const void *y)
{
	const struct fentry *a = x, *b = y;
	if ((a->type == FT_DIR) != (b->type == FT_DIR)) return a->type == FT_DIR ? -1 : 1;
	int c = natural_cmp(a->name, b->name);
	return c ? c : strcmp(a->name, b->name);
}

int fops_list(const char *dir, int show_hidden, struct fentry **out)
{
	DIR *d = opendir(dir);
	if (!d) return -1;
	size_t cap = 64, n = 0;
	struct fentry *v = malloc(cap * sizeof *v);
	if (!v) { closedir(d); return -1; }
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		if (e->d_name[0] == '.' && !show_hidden) continue;
		if (n == cap) {
			cap *= 2;
			struct fentry *t = realloc(v, cap * sizeof *v);
			if (!t) { free(v); closedir(d); errno = ENOMEM; return -1; }
			v = t;
		}
		struct fentry *f = &v[n];
		memset(f, 0, sizeof *f);
		snprintf(f->name, sizeof f->name, "%s", e->d_name);
		f->hidden = e->d_name[0] == '.';
		struct stat st;
		if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW)) continue;
		f->link = S_ISLNK(st.st_mode);
		struct stat target = st;
		if (f->link && fstatat(dirfd(d), e->d_name, &target, 0)) target = st;     /* a broken link stays a link */
		f->type = S_ISDIR(target.st_mode) ? FT_DIR : S_ISREG(target.st_mode) ? FT_FILE : FT_OTHER;
		if (f->link && S_ISLNK(target.st_mode)) f->type = FT_OTHER;
		f->size = f->type == FT_FILE ? (uint64_t)target.st_size : 0;
		f->mtime = st.st_mtime;
		n++;
	}
	closedir(d);
	qsort(v, n, sizeof *v, entry_cmp);
	*out = v;
	return (int)n;
}

int fops_unique(const char *dir, const char *name, char *out, size_t outlen)
{
	char p[PATH_MAX];
	if (snprintf(p, sizeof p, "%s/%s", dir, name) >= (int)sizeof p) return -1;
	struct stat st;
	if (lstat(p, &st)) {
		if (strlen(name) >= outlen) return -1;
		strcpy(out, name);
		return 0;
	}
	size_t len = strlen(name), split = len;
	const char *dot = strrchr(name, '.');
	if (dot && dot != name && dot[1]) {
		split = (size_t)(dot - name);
		if (split > 4 && !strncmp(name + split - 4, ".tar", 4)) split -= 4;       /* name.tar.gz: the number goes before .tar */
	}
	for (int i = 2; i < 10000; i++) {
		char cand[300];
		int n = snprintf(cand, sizeof cand, "%.*s (%d)%s", (int)split, name, i, name + split);
		if (n <= 0 || (size_t)n >= sizeof cand || (size_t)n >= outlen) return -1;
		if (snprintf(p, sizeof p, "%s/%s", dir, cand) >= (int)sizeof p) return -1;
		if (lstat(p, &st)) { strcpy(out, cand); return 0; }
	}
	return -1;
}

/* ---- paths ------------------------------------------------------------------------------------------------------------------ */

static int pjoin(char *out, size_t n, const char *a, const char *b)
{
	int r = snprintf(out, n, "%s/%s", a, b);
	if (r < 0 || (size_t)r >= n) { errno = ENAMETOOLONG; return -1; }
	return 0;
}

int fops_inside(const char *dir, const char *path)
{
	size_t n = strlen(dir);
	while (n > 1 && dir[n - 1] == '/') n--;
	if (strncmp(dir, path, n)) return 0;
	if (n == 1) return path[0] == '/';
	return path[n] == 0 || path[n] == '/';
}

static int has_dotdot(const char *p)
{
	for (const char *s = p; *s;) {
		while (*s == '/') s++;
		const char *e = s;
		while (*e && *e != '/') e++;
		size_t l = (size_t)(e - s);
		if (l == 2 && s[0] == '.' && s[1] == '.') return 1;
		s = e;
	}
	return 0;
}

static void strip_slash(char *p)
{
	size_t n = strlen(p);
	while (n > 1 && p[n - 1] == '/') p[--n] = 0;
}

/* The directory a path sits in, with links resolved (the last name itself is never resolved: removing a link removes the link). */
static int real_parent(const char *path, char *out, size_t outlen)
{
	char t[PATH_MAX], r[PATH_MAX];
	snprintf(t, sizeof t, "%s", path);
	strip_slash(t);
	char *sl = strrchr(t, '/');
	if (!sl) return -1;
	if (sl == t) strcpy(r, "/");
	else { *sl = 0; if (!realpath(t, r)) return -1; }
	if (strlen(r) >= outlen) return -1;
	strcpy(out, r);
	return 0;
}

int fops_protected(const char *home, const char *path)
{
	if (path[0] != '/' || has_dotdot(path)) return 1;
	char h[PATH_MAX], p[PATH_MAX], par[PATH_MAX];
	if (!realpath(home, h)) return 1;
	snprintf(p, sizeof p, "%s", path);
	strip_slash(p);
	if (real_parent(p, par, sizeof par)) return 1;
	const char *last = strrchr(p, '/') + 1;
	char full[PATH_MAX];
	if (snprintf(full, sizeof full, "%s%s%s", par, !strcmp(par, "/") ? "" : "/", last) >= (int)sizeof full) return 1;
	if (!fops_inside(h, full) || !strcmp(full, h)) return 1;
	static const char *keep[] = { "Documents", "Downloads", "Gallery", "Trash", ".apps" };
	for (size_t i = 0; i < sizeof keep / sizeof *keep; i++) {
		char k[PATH_MAX];
		if (!pjoin(k, sizeof k, h, keep[i]) && !strcmp(full, k)) return 1;
	}
	return 0;
}

static int mkdir_p(const char *path, mode_t mode)
{
	char t[PATH_MAX];
	snprintf(t, sizeof t, "%s", path);
	for (char *p = t + 1; *p; p++)
		if (*p == '/') { *p = 0; if (mkdir(t, 0755) && errno != EEXIST) return -1; *p = '/'; }
	if (mkdir(t, mode) && errno != EEXIST) return -1;
	return 0;
}

/* ---- a running count, a progress report and cancelling ---------------------------------------------------------------------- */

struct run { fops_progress cb; void *ud; uint64_t done, reported; int import, created; };

static int report(struct run *r, uint64_t add, int force)
{
	r->done += add;
	if (!r->cb) return 0;
	if (!force && r->done - r->reported < (1u << 20)) return 0;
	r->reported = r->done;
	if (r->cb(r->done, r->ud)) { errno = ECANCELED; return -1; }
	return 0;
}

/* ---- measuring and removing -------------------------------------------------------------------------------------------------- */

static int measure_rec(const char *path, uint64_t *bytes, uint64_t *items, int depth)
{
	struct stat st;
	if (lstat(path, &st)) return -1;
	(*items)++;
	if (S_ISREG(st.st_mode)) *bytes += (uint64_t)st.st_size;
	if (!S_ISDIR(st.st_mode)) return 0;
	if (depth > MAX_DEPTH) { errno = ELOOP; return -1; }
	DIR *d = opendir(path);
	if (!d) return -1;
	struct dirent *e;
	int r = 0;
	while (!r && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char c[PATH_MAX];
		if (snprintf(c, sizeof c, "%s/%s", path, e->d_name) >= (int)sizeof c) { errno = ENAMETOOLONG; r = -1; break; }
		r = measure_rec(c, bytes, items, depth + 1);
	}
	closedir(d);
	return r;
}

int fops_measure(const char *path, uint64_t *bytes, uint64_t *items)
{
	*bytes = *items = 0;
	return measure_rec(path, bytes, items, 0);
}

static int remove_rec(const char *path, struct run *run, int depth)
{
	struct stat st;
	if (lstat(path, &st)) return errno == ENOENT ? 0 : -1;
	if (S_ISDIR(st.st_mode)) {
		if (depth > MAX_DEPTH) { errno = ELOOP; return -1; }
		DIR *d = opendir(path);
		if (!d) return -1;
		struct dirent *e;
		int r = 0;
		while (!r && (e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			char c[PATH_MAX];
			if (snprintf(c, sizeof c, "%s/%s", path, e->d_name) >= (int)sizeof c) { errno = ENAMETOOLONG; r = -1; break; }
			r = remove_rec(c, run, depth + 1);
		}
		closedir(d);
		if (r) return r;
		if (rmdir(path)) return -1;
	} else if (unlink(path)) return -1;
	return report(run, 1, 0);
}

int fops_remove(const char *path, fops_progress progress, void *ud)
{
	struct run run = { progress, ud, 0, 0 };
	int r = remove_rec(path, &run, 0);
	if (!r) report(&run, 0, 1);
	return r;
}

/* ---- copying and moving ------------------------------------------------------------------------------------------------------ */

/* The kernel copies (copy_file_range: no buffer of ours, and on one disk often no copying at all); where it cannot (another
   filesystem, a kernel without it) a buffer of 256 KB for this copy only (review 2026-12-06: it was a static buffer, kept
   by Files, Writer, Spreadsheet and Database after their first copy). */
static int copy_data(int in, int out, struct run *run)
{
	for (;;) {
		ssize_t n = copy_file_range(in, NULL, out, NULL, 1 << 20, 0);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && (errno == EXDEV || errno == ENOSYS || errno == EOPNOTSUPP || errno == EINVAL)) break;
		if (n < 0) return -1;
		if (n == 0) return 0;
		if (report(run, (uint64_t)n, 0)) return -1;
	}
	enum { BUF = 256 * 1024 };
	char *buf = malloc(BUF);
	if (!buf) return -1;
	int r = 0;
	for (;;) {
		ssize_t n = read(in, buf, BUF);
		if (n < 0) { if (errno == EINTR) continue; r = -1; break; }
		if (n == 0) break;
		for (ssize_t off = 0; off < n && !r;) {
			ssize_t w = write(out, buf + off, (size_t)(n - off));
			if (w < 0) { if (errno != EINTR) r = -1; continue; }
			off += w;
		}
		if (r || report(run, (uint64_t)n, 0)) { r = -1; break; }
	}
	int e = errno;
	free(buf);
	errno = e;
	return r;
}

static int copy_rec(const char *src, const char *dst, struct run *run, int depth)
{
	struct stat st;
	if (lstat(src, &st)) return -1;
	if (S_ISLNK(st.st_mode)) {
		if (run->import) { errno = EOPNOTSUPP; return -1; }
		char t[PATH_MAX];
		ssize_t n = readlink(src, t, sizeof t - 1);
		if (n < 0) return -1;
		t[n] = 0;
		int r = symlink(t, dst);
		if (!r && !depth) run->created = 1;
		return r;
	}
	if (S_ISREG(st.st_mode)) {
		int in = open(src, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
		if (in < 0) return -1;
		int out = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (out < 0) { int e = errno; close(in); errno = e; return -1; }
		if (!depth) run->created = 1;
		int r = copy_data(in, out, run);
		int e = errno;
		close(in);
		if (!r) {
			struct timespec ts[2] = { st.st_atim, st.st_mtim };
			if (!run->import) (void)!fchown(out, st.st_uid, st.st_gid);
			fchmod(out, run->import ? 0644 : st.st_mode & 07777);
			futimens(out, ts);
		}
		if (close(out) && !r) { e = errno; r = -1; }
		if (r) { unlink(dst); errno = e; }
		return r;
	}
	if (!S_ISDIR(st.st_mode)) {
		if (run->import) { errno = EOPNOTSUPP; return -1; }
		return 0;
	}
	if (depth > MAX_DEPTH) { errno = ELOOP; return -1; }
	if (mkdir(dst, 0700)) return -1;
	if (!depth) run->created = 1;
	DIR *d = opendir(src);
	if (!d) return -1;
	struct dirent *e;
	int r = 0;
	while (!r && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char s[PATH_MAX], t[PATH_MAX];
		if (snprintf(s, sizeof s, "%s/%s", src, e->d_name) >= (int)sizeof s || snprintf(t, sizeof t, "%s/%s", dst, e->d_name) >= (int)sizeof t) {
			errno = ENAMETOOLONG;
			r = -1;
			break;
		}
		r = copy_rec(s, t, run, depth + 1);
	}
	int saved = errno;
	closedir(d);
	if (!r) {
		struct timespec ts[2] = { st.st_atim, st.st_mtim };
		if (!run->import) (void)!chown(dst, st.st_uid, st.st_gid);
		chmod(dst, run->import ? 0755 : st.st_mode & 07777);
		utimensat(AT_FDCWD, dst, ts, 0);
	} else errno = saved;
	return r;
}

static int copy(const char *src, const char *dst, fops_progress progress, void *ud, int import)
{
	struct stat st;
	if (lstat(src, &st)) return -1;
	if (S_ISDIR(st.st_mode) && fops_inside(src, dst)) { errno = EINVAL; return -1; }       /* a folder into itself */
	struct stat dt;
	if (!lstat(dst, &dt)) { errno = EEXIST; return -1; }
	struct run run = { progress, ud, 0, 0, import };
	int r = copy_rec(src, dst, &run, 0);
	if (r) {
		int e = errno;
		if (run.created) fops_remove(dst, NULL, NULL);       /* remove only our own incomplete copy */
		errno = e;
		return -1;
	}
	report(&run, 0, 1);
	return 0;
}

int fops_copy(const char *src, const char *dst, fops_progress progress, void *ud)
{
	return copy(src, dst, progress, ud, 0);
}

int fops_import(const char *src, const char *dst, fops_progress progress, void *ud)
{
	return copy(src, dst, progress, ud, 1);
}

int fops_move(const char *src, const char *dst, fops_progress progress, void *ud)
{
	struct stat st, dt;
	if (lstat(src, &st)) return -1;
	if (S_ISDIR(st.st_mode) && fops_inside(src, dst)) { errno = EINVAL; return -1; }
	if (!lstat(dst, &dt)) { errno = EEXIST; return -1; }
	if (!renameat2(AT_FDCWD, src, AT_FDCWD, dst, RENAME_NOREPLACE)) return 0;
	if (errno != EXDEV) return -1;
	if (fops_copy(src, dst, progress, ud)) return -1;
	return fops_remove(src, NULL, NULL);
}

static int share_rec(const char *path, unsigned gid, int depth)
{
	struct stat st;
	if (lstat(path, &st)) return -1;
	if (S_ISLNK(st.st_mode)) return 0;
	if (chown(path, (uid_t)-1, gid)) return -1;
	if (chmod(path, (st.st_mode & 07777) | (S_ISDIR(st.st_mode) ? 0770 : 0660))) return -1;
	if (!S_ISDIR(st.st_mode) || depth > MAX_DEPTH) return 0;
	DIR *d = opendir(path);
	if (!d) return -1;
	struct dirent *e;
	int r = 0;
	while (!r && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char c[PATH_MAX];
		if (snprintf(c, sizeof c, "%s/%s", path, e->d_name) >= (int)sizeof c) { errno = ENAMETOOLONG; r = -1; break; }
		r = share_rec(c, gid, depth + 1);
	}
	closedir(d);
	return r;
}

int fops_share(const char *path, unsigned gid) { return share_rec(path, gid, 0); }

/* ---- the home folder and the Trash --------------------------------------------------------------------------------------------- */

int fops_prepare_home(const char *home, unsigned apps_gid)
{
	static const char *dirs[] = { "Documents", "Gallery" };
	char p[PATH_MAX];
	for (int i = 0; i < 2; i++) {
		snprintf(p, sizeof p, "%s/%s", home, dirs[i]);
		if (mkdir(p, 0755) && errno != EEXIST) return -1;
	}
	snprintf(p, sizeof p, "%s/Downloads", home);
	if (mkdir(p, 02775) && errno != EEXIST) return -1;
	struct stat st;
	if (!stat(p, &st) && (st.st_gid != apps_gid || (st.st_mode & 07777) != 02775)) {
		(void)!chown(p, (uid_t)-1, apps_gid);
		chmod(p, 02775);
	}
	snprintf(p, sizeof p, "%s/Trash", home);
	if (mkdir(p, 0700) && errno != EEXIST) return -1;
	snprintf(p, sizeof p, "%s/Trash/" TRASH_INFO, home);
	if (mkdir(p, 0700) && errno != EEXIST) return -1;
	return 0;
}

static void info_path(const char *home, const char *name, char *out, size_t n)
{
	snprintf(out, n, "%s/Trash/" TRASH_INFO "/%s.info", home, name);
}

static int read_info(const char *home, const char *name, char *from, size_t fromlen, time_t *when)
{
	char p[PATH_MAX];
	info_path(home, name, p, sizeof p);
	FILE *f = fopen(p, "re");
	from[0] = 0;
	*when = 0;
	if (!f) return -1;
	char line[PATH_MAX + 16];
	while (fgets(line, sizeof line, f)) {
		size_t l = strlen(line);
		while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
		if (!strncmp(line, "path=", 5)) snprintf(from, fromlen, "%.*s", (int)fromlen - 1, line + 5);
		else if (!strncmp(line, "date=", 5)) *when = (time_t)atoll(line + 5);
	}
	fclose(f);
	return 0;
}

int fops_trash(const char *home, const char *path)
{
	char t[PATH_MAX];
	snprintf(t, sizeof t, "%s/Trash", home);
	if (fops_protected(home, path) || fops_inside(t, path)) { errno = EPERM; return -1; }
	if (fops_prepare_home(home, 20000)) return -1;
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	if (!*base || strlen(base) > 200) { errno = ENAMETOOLONG; return -1; }
	char name[300], dst[PATH_MAX], info[PATH_MAX];
	if (fops_unique(t, base, name, sizeof name)) { errno = ENAMETOOLONG; return -1; }
	if (pjoin(dst, sizeof dst, t, name)) return -1;
	info_path(home, name, info, sizeof info);
	FILE *f = fopen(info, "we");
	if (!f) return -1;
	fprintf(f, "path=%s\ndate=%lld\n", path, (long long)time(NULL));
	if (fclose(f)) { unlink(info); return -1; }
	if (rename(path, dst)) { int e = errno; unlink(info); errno = e; return -1; }
	return 0;
}

static int trash_cmp(const void *x, const void *y)
{
	const struct ftrash *a = x, *b = y;
	if (a->when != b->when) return a->when > b->when ? -1 : 1;
	return natural_cmp(a->name, b->name);
}

int fops_trash_list(const char *home, struct ftrash **out)
{
	char t[PATH_MAX];
	snprintf(t, sizeof t, "%s/Trash", home);
	DIR *d = opendir(t);
	if (!d) return -1;
	size_t cap = 32, n = 0;
	struct ftrash *v = malloc(cap * sizeof *v);
	if (!v) { closedir(d); return -1; }
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;                   /* also the list of origins (.info) */
		if (n == cap) {
			cap *= 2;
			struct ftrash *x = realloc(v, cap * sizeof *v);
			if (!x) { free(v); closedir(d); errno = ENOMEM; return -1; }
			v = x;
		}
		struct ftrash *f = &v[n];
		memset(f, 0, sizeof *f);
		snprintf(f->name, sizeof f->name, "%s", e->d_name);
		read_info(home, e->d_name, f->from, sizeof f->from, &f->when);
		struct stat st;
		if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
			f->type = S_ISDIR(st.st_mode) ? FT_DIR : S_ISREG(st.st_mode) ? FT_FILE : FT_OTHER;
			f->size = S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0;
			if (!f->when) f->when = st.st_mtime;
		}
		n++;
	}
	closedir(d);
	qsort(v, n, sizeof *v, trash_cmp);
	*out = v;
	return (int)n;
}

int fops_restore(const char *home, const char *name, char *where, size_t wherelen)
{
	if (!name[0] || strchr(name, '/') || name[0] == '.') { errno = EINVAL; return -1; }
	char src[PATH_MAX], from[PATH_MAX], dir[PATH_MAX], fresh[300], dst[PATH_MAX], info[PATH_MAX];
	time_t when;
	snprintf(src, sizeof src, "%s/Trash/%s", home, name);
	struct stat st;
	if (lstat(src, &st)) return -1;
	read_info(home, name, from, sizeof from, &when);
	if (!from[0] || from[0] != '/' || has_dotdot(from) || !fops_inside(home, from)) snprintf(from, sizeof from, "%s/Documents/%s", home, name);
	char *sl = strrchr(from, '/');
	snprintf(dir, sizeof dir, "%.*s", (int)(sl - from), from);
	if (mkdir_p(dir, 0755)) return -1;
	if (fops_unique(dir, sl + 1, fresh, sizeof fresh)) { errno = ENAMETOOLONG; return -1; }
	if (pjoin(dst, sizeof dst, dir, fresh)) return -1;
	if (rename(src, dst)) return -1;
	info_path(home, name, info, sizeof info);
	unlink(info);
	if (where) snprintf(where, wherelen, "%s", dst);
	return 0;
}

int fops_empty_trash(const char *home, fops_progress progress, void *ud)
{
	char t[PATH_MAX];
	snprintf(t, sizeof t, "%s/Trash", home);
	DIR *d = opendir(t);
	if (!d) return -1;
	struct run run = { progress, ud, 0, 0 };
	struct dirent *e;
	int r = 0;
	while (!r && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !strcmp(e->d_name, TRASH_INFO)) continue;
		char c[PATH_MAX];
		if (pjoin(c, sizeof c, t, e->d_name)) { r = -1; break; }
		r = remove_rec(c, &run, 0);
	}
	closedir(d);
	snprintf(t, sizeof t, "%s/Trash/" TRASH_INFO, home);
	d = opendir(t);
	while (!r && d && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char c[PATH_MAX];
		if (!pjoin(c, sizeof c, t, e->d_name)) unlink(c);
	}
	if (d) closedir(d);
	if (!r) report(&run, 0, 1);
	return r;
}

/* ---- searching ----------------------------------------------------------------------------------------------------------------- */

struct fsearch {
	char root[PATH_MAX], needle[256];
	int show_hidden, depth, truncated;
	DIR *dir[MAX_DEPTH];
	size_t len[MAX_DEPTH];                                   /* length of the relative path at each level */
	char rel[PATH_MAX];
	struct fhit *hits;
	int nhits, cap;
	char *pool;                                              /* the hits' paths, one after another (2026-12-06: before, each */
	int pool_len, pool_cap;                                  /* hit had 1 KB for it; up to 1000 hits) */
};

static long long now_us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

struct fsearch *fsearch_start(const char *root, const char *needle, int show_hidden)
{
	struct fsearch *s = calloc(1, sizeof *s);
	if (!s) return NULL;
	snprintf(s->root, sizeof s->root, "%s", root);
	snprintf(s->needle, sizeof s->needle, "%s", needle);
	s->show_hidden = show_hidden;
	s->dir[0] = opendir(root);
	s->depth = s->dir[0] ? 1 : 0;
	s->len[0] = 0;
	s->rel[0] = 0;
	return s;
}

static int add_hit(struct fsearch *s, const char *rel, const struct stat *st)
{
	if (s->nhits >= MAX_HITS) { s->truncated = 1; return -1; }
	int l = (int)strlen(rel) + 1;
	char *p = vk_grow(s->pool, &s->pool_cap, s->pool_len + l, 1);
	if (!p) return -1;
	s->pool = p;
	struct fhit *t = vk_grow(s->hits, &s->cap, s->nhits + 1, sizeof *t);
	if (!t) return -1;
	s->hits = t;
	struct fhit *h = &s->hits[s->nhits++];
	h->at = s->pool_len;
	memcpy(s->pool + s->pool_len, rel, (size_t)l);
	s->pool_len += l;
	h->type = S_ISDIR(st->st_mode) ? FT_DIR : S_ISREG(st->st_mode) ? FT_FILE : FT_OTHER;
	h->size = S_ISREG(st->st_mode) ? (uint64_t)st->st_size : 0;
	h->mtime = st->st_mtime;
	return 0;
}

int fsearch_step(struct fsearch *s, int max_ms)
{
	long long end = now_us() + (long long)max_ms * 1000;
	int worked = 0;
	while (s->depth > 0) {
		if (worked && now_us() >= end) return 1;          /* at least one entry per call, so even a zero budget gets somewhere */
		worked = 1;
		DIR *d = s->dir[s->depth - 1];
		struct dirent *e = readdir(d);
		if (!e) {
			closedir(d);
			s->depth--;
			s->rel[s->len[s->depth]] = 0;
			continue;
		}
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		if (e->d_name[0] == '.' && !s->show_hidden) continue;
		size_t base = strlen(s->rel);
		if (base + strlen(e->d_name) + 2 >= sizeof s->rel) continue;
		if (base) s->rel[base++] = '/';
		strcpy(s->rel + base, e->d_name);
		struct stat st;
		if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW)) { s->rel[base ? base - 1 : 0] = 0; continue; }
		if (strcasestr(e->d_name, s->needle) && add_hit(s, s->rel, &st)) {
			if (s->truncated) {                              /* the limit: stop looking */
				while (s->depth > 0) closedir(s->dir[--s->depth]);
				return 0;
			}
		}
		if (S_ISDIR(st.st_mode) && s->depth < MAX_DEPTH) {          /* links are not followed */
			int fd = openat(dirfd(d), e->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
			DIR *sub = fd >= 0 ? fdopendir(fd) : NULL;
			if (sub) {
				s->len[s->depth] = base ? base - 1 : 0;
				s->dir[s->depth++] = sub;
				continue;
			}
			if (fd >= 0) close(fd);
		}
		s->rel[base ? base - 1 : 0] = 0;
	}
	return 0;
}

const struct fhit *fsearch_hits(const struct fsearch *s, int *n)
{
	*n = s->nhits;
	return s->hits;
}

const char *fsearch_path(const struct fsearch *s, const struct fhit *h) { return s->pool + h->at; }

int fsearch_truncated(const struct fsearch *s) { return s->truncated; }

void fsearch_free(struct fsearch *s)
{
	if (!s) return;
	while (s->depth > 0) closedir(s->dir[--s->depth]);
	free(s->hits);
	free(s->pool);
	free(s);
}
