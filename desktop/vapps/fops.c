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

/* ---- walking, safe from other programs ----------------------------------------------------------------------------------------
 * Files, Writer, Spreadsheet and Database run as root, and a sandboxed app may change its own folders (Downloads) at the same
 * moment. A path that is looked at twice can lead to two places: an app could swap a folder for a link while it is being deleted
 * or shared. So a folder is opened once, everything in it is reached from there by name, and a name that is a link is never
 * followed. On the way to a path only root's own links are followed (2026-12-22, tests/files/race-tests.c). */
struct spot { int dir; char name[NAME_MAX + 1]; };      /* a place: an open folder and a name in it */

static int in_order(const char *s) { return *s && strcmp(s, ".") && strcmp(s, ".."); }

static void close_quietly(int fd) { int e = errno; if (fd >= 0) close(fd); errno = e; }

/* make: folders that are missing on the way are made. -1 with errno. */
static int open_spot(struct spot *s, const char *path, int make)
{
	char left[PATH_MAX], part[NAME_MAX + 1];        /* left: what is still to be walked */
	if (strlen(path) >= sizeof left) { errno = ENAMETOOLONG; return -1; }
	strcpy(left, path);
	int d = open(*path == '/' ? "/" : ".", O_PATH | O_DIRECTORY | O_CLOEXEC), links = 0;
	char *at = left;
	while (d >= 0) {
		while (*at == '/') at++;
		size_t n = strcspn(at, "/");
		if (n > NAME_MAX) { errno = ENAMETOOLONG; break; }
		memcpy(part, at, n);
		part[n] = 0;
		at += n;
		while (*at == '/') at++;
		if (!*at) {                                     /* the last name: what the caller works on */
			if (!in_order(part)) { errno = EINVAL; break; }
			s->dir = d;
			strcpy(s->name, part);
			return 0;
		}
		int next = openat(d, part, O_PATH | O_NOFOLLOW | O_CLOEXEC);
		if (next < 0 && errno == ENOENT && make && (!mkdirat(d, part, 0755) || errno == EEXIST)) next = openat(d, part, O_PATH | O_NOFOLLOW | O_CLOEXEC);
		struct stat st;
		if (next < 0) break;
		if (fstat(next, &st)) { close_quietly(next); break; }
		if (!S_ISLNK(st.st_mode)) { close(d); d = next; continue; }
		char to[PATH_MAX];
		ssize_t l = readlinkat(next, "", to, sizeof to - 1);
		close_quietly(next);
		size_t rest = strlen(at);
		if (l < 0) break;
		if ((st.st_uid && st.st_uid != geteuid()) || ++links > MAX_DEPTH) { errno = ELOOP; break; }
		if (!l || (size_t)l + 1 + rest >= sizeof left) { errno = ENAMETOOLONG; break; }
		memmove(left + l + 1, at, rest + 1);
		memcpy(left, to, (size_t)l);
		left[l] = '/';
		at = left;
		if (*left == '/') { close(d); d = open("/", O_PATH | O_DIRECTORY | O_CLOEXEC); }
	}
	close_quietly(d);
	return -1;
}

static int open_spots(struct spot *a, const char *path_a, struct spot *b, const char *path_b)
{
	if (open_spot(a, path_a, 0)) return -1;
	if (open_spot(b, path_b, 0)) { close_quietly(a->dir); return -1; }
	return 0;
}

static int at_lstat(int d, const char *name, struct stat *st) { return fstatat(d, name, st, AT_SYMLINK_NOFOLLOW); }

/* The folder `name` in d, to read its entries; a link is not one. */
static DIR *open_folder(int d, const char *name)
{
	int fd = openat(d, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	DIR *r = fd < 0 ? NULL : fdopendir(fd);
	if (!r) close_quietly(fd);
	return r;
}

/* The next name in a folder, without "." and ".."; NULL at the end. */
static const char *next_name(DIR *d)
{
	struct dirent *e;
	while ((e = readdir(d))) if (in_order(e->d_name)) return e->d_name;
	return NULL;
}

static void close_folder(DIR *d) { int e = errno; closedir(d); errno = e; }

/* ---- a running count, a progress report and cancelling ---------------------------------------------------------------------- */

struct run {
	fops_progress cb;
	void *ud;
	uint64_t done, reported;
	int import, created;
	dev_t dev;                      /* the folder a copy goes to: it is not copied into itself */
	ino_t ino;
};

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

static int measure_at(int d, const char *name, uint64_t *bytes, uint64_t *items, int depth)
{
	struct stat st;
	if (at_lstat(d, name, &st)) return -1;
	(*items)++;
	if (S_ISREG(st.st_mode)) *bytes += (uint64_t)st.st_size;
	if (!S_ISDIR(st.st_mode)) return 0;
	if (depth > MAX_DEPTH) { errno = ELOOP; return -1; }
	DIR *dir = open_folder(d, name);
	if (!dir) return -1;
	const char *e;
	int r = 0;
	while (!r && (e = next_name(dir))) r = measure_at(dirfd(dir), e, bytes, items, depth + 1);
	close_folder(dir);
	return r;
}

int fops_measure(const char *path, uint64_t *bytes, uint64_t *items)
{
	struct spot s;
	*bytes = *items = 0;
	if (open_spot(&s, path, 0)) return -1;
	int r = measure_at(s.dir, s.name, bytes, items, 0);
	close_quietly(s.dir);
	return r;
}

static int remove_at(int d, const char *name, struct run *run, int depth)
{
	if (unlinkat(d, name, 0)) {
		if (errno == ENOENT) return 0;
		if (errno != EISDIR) return -1;
		if (depth > MAX_DEPTH) { errno = ELOOP; return -1; }
		DIR *dir = open_folder(d, name);
		if (!dir) return -1;
		const char *e;
		int r = 0;
		while (!r && (e = next_name(dir))) r = remove_at(dirfd(dir), e, run, depth + 1);
		close_folder(dir);
		if (r) return r;
		if (unlinkat(d, name, AT_REMOVEDIR)) return -1;
	}
	return report(run, 1, 0);
}

int fops_remove(const char *path, fops_progress progress, void *ud)
{
	struct run run = { .cb = progress, .ud = ud };
	struct spot s;
	if (open_spot(&s, path, 0)) return errno == ENOENT ? 0 : -1;
	int r = remove_at(s.dir, s.name, &run, 0);
	close_quietly(s.dir);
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

static int copy_at(int sd, const char *sn, int dd, const char *dn, struct run *run, int depth)
{
	struct stat st;
	if (at_lstat(sd, sn, &st)) return -1;
	if (S_ISLNK(st.st_mode)) {
		if (run->import) { errno = EOPNOTSUPP; return -1; }
		char t[PATH_MAX];
		ssize_t n = readlinkat(sd, sn, t, sizeof t - 1);
		if (n < 0) return -1;
		t[n] = 0;
		int r = symlinkat(t, dd, dn);
		if (!r && !depth) run->created = 1;
		return r;
	}
	if (S_ISREG(st.st_mode)) {
		int in = openat(sd, sn, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY);
		if (in < 0) return -1;
		if (fstat(in, &st) || !S_ISREG(st.st_mode)) { close(in); errno = EOPNOTSUPP; return -1; }
		int out = openat(dd, dn, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
		if (out < 0) { close_quietly(in); return -1; }
		if (!depth) run->created = 1;
		int r = copy_data(in, out, run);
		close_quietly(in);
		if (!r) {
			struct timespec ts[2] = { st.st_atim, st.st_mtim };
			if (!run->import) (void)!fchown(out, st.st_uid, st.st_gid);
			fchmod(out, run->import ? 0644 : st.st_mode & 07777);
			futimens(out, ts);
		}
		int e = errno;
		if (close(out) && !r) { e = errno; r = -1; }
		if (r) { unlinkat(dd, dn, 0); errno = e; }
		return r;
	}
	if (!S_ISDIR(st.st_mode)) {
		if (run->import) { errno = EOPNOTSUPP; return -1; }
		return 0;
	}
	if (depth > MAX_DEPTH) { errno = ELOOP; return -1; }
	if (depth && st.st_dev == run->dev && st.st_ino == run->ino) { errno = EINVAL; return -1; }
	if (mkdirat(dd, dn, 0700)) return -1;
	if (!depth) run->created = 1;
	int to = openat(dd, dn, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (to < 0) return -1;
	if (!depth) {
		struct stat made;
		if (!fstat(to, &made)) { run->dev = made.st_dev; run->ino = made.st_ino; }
	}
	DIR *from = open_folder(sd, sn);
	if (!from) { close_quietly(to); return -1; }
	const char *e;
	int r = 0;
	while (!r && (e = next_name(from))) r = copy_at(dirfd(from), e, to, e, run, depth + 1);
	close_folder(from);
	if (!r) {
		struct timespec ts[2] = { st.st_atim, st.st_mtim };
		if (!run->import) (void)!fchown(to, st.st_uid, st.st_gid);
		fchmod(to, run->import ? 0755 : st.st_mode & 07777);
		futimens(to, ts);
	}
	close_quietly(to);
	return r;
}

/* s: what, d: where to; src and dst: their paths, only to tell that a folder would go into itself. */
static int copy(struct spot *s, struct spot *d, const char *src, const char *dst, fops_progress progress, void *ud, int import)
{
	struct stat st;
	if (at_lstat(s->dir, s->name, &st)) return -1;
	if (S_ISDIR(st.st_mode) && fops_inside(src, dst)) { errno = EINVAL; return -1; }
	if (!at_lstat(d->dir, d->name, &st)) { errno = EEXIST; return -1; }
	struct run run = { .cb = progress, .ud = ud, .import = import };
	if (copy_at(s->dir, s->name, d->dir, d->name, &run, 0)) {
		int e = errno;
		struct run quiet = { 0 };
		if (run.created) remove_at(d->dir, d->name, &quiet, 0);       /* remove only our own incomplete copy */
		errno = e;
		return -1;
	}
	report(&run, 0, 1);
	return 0;
}

static int copy_paths(const char *src, const char *dst, fops_progress progress, void *ud, int import)
{
	struct spot s, d;
	if (open_spots(&s, src, &d, dst)) return -1;
	int r = copy(&s, &d, src, dst, progress, ud, import);
	close_quietly(s.dir);
	close_quietly(d.dir);
	return r;
}

int fops_copy(const char *src, const char *dst, fops_progress progress, void *ud) { return copy_paths(src, dst, progress, ud, 0); }
int fops_import(const char *src, const char *dst, fops_progress progress, void *ud) { return copy_paths(src, dst, progress, ud, 1); }

/* Rename without ever replacing something. */
static int rename_spot(struct spot *s, struct spot *d)
{
	struct stat st;
	int r = renameat2(s->dir, s->name, d->dir, d->name, RENAME_NOREPLACE);
	if (r && errno == EINVAL && at_lstat(d->dir, d->name, &st)) r = renameat(s->dir, s->name, d->dir, d->name);   /* (a file system without that flag) */
	return r;
}

int fops_mkdir(const char *path)
{
	struct spot s;
	if (open_spot(&s, path, 0)) return -1;
	int r = mkdirat(s.dir, s.name, 0755);
	close_quietly(s.dir);
	return r;
}

/* The folder's file system, written out: what was copied there is on the disk. */
static int settle(int dir)
{
	int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	int r = fd < 0 ? -1 : syncfs(fd);
	close_quietly(fd);
	return r;
}

int fops_move(const char *src, const char *dst, fops_progress progress, void *ud)
{
	struct spot s, d;
	struct stat st;
	if (open_spots(&s, src, &d, dst)) return -1;
	int r = at_lstat(s.dir, s.name, &st);
	if (!r && S_ISDIR(st.st_mode) && fops_inside(src, dst)) { errno = EINVAL; r = -1; }
	if (!r && (r = rename_spot(&s, &d)) && errno == EXDEV) {
		struct run quiet = { 0 };
		r = copy(&s, &d, src, dst, progress, ud, 0);
		if (!r) r = settle(d.dir);                       /* the original goes only after that */
		if (!r) r = remove_at(s.dir, s.name, &quiet, 0);
	}
	close_quietly(s.dir);
	close_quietly(d.dir);
	return r;
}

static int share_at(int d, const char *name, unsigned gid, int depth)
{
	int fd = openat(d, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
	if (fd < 0) return errno == ELOOP || errno == ENXIO ? 0 : -1;      /* links and sockets stay as they are */
	struct stat st;
	int r = fstat(fd, &st), folder = !r && S_ISDIR(st.st_mode);
	if (!r && (folder || S_ISREG(st.st_mode))) {
		r = fchown(fd, (uid_t)-1, gid);
		if (!r) r = fchmod(fd, folder ? (st.st_mode & 07777) | 0770 : (st.st_mode & 0777) | 0660);
	}
	DIR *dir = r || !folder || depth > MAX_DEPTH ? NULL : fdopendir(fd);
	if (!dir) { close_quietly(fd); return r; }
	const char *e;
	while (!r && (e = next_name(dir))) r = share_at(dirfd(dir), e, gid, depth + 1);
	close_folder(dir);
	return r;
}

int fops_share(const char *path, unsigned gid)
{
	struct spot s;
	if (open_spot(&s, path, 0)) return -1;
	int r = share_at(s.dir, s.name, gid, 0);
	close_quietly(s.dir);
	return r;
}

/* ---- documents ---------------------------------------------------------------------------------------------------------------- */

/* Where a document really is: the last name may be a link too, but again only one of root's own. */
static int open_real(struct spot *s, const char *path)
{
	char at[PATH_MAX], to[PATH_MAX];
	size_t n = strlen(path);
	if (n >= sizeof at) { errno = ENAMETOOLONG; return -1; }
	memcpy(at, path, n + 1);
	for (int links = 0;; links++) {
		struct stat st;
		if (open_spot(s, at, 0)) return -1;
		if (at_lstat(s->dir, s->name, &st) || !S_ISLNK(st.st_mode)) return 0;     /* (a new file is not there yet) */
		ssize_t l = readlinkat(s->dir, s->name, to, sizeof to - 1);
		close_quietly(s->dir);
		if (l < 0) return -1;
		to[l] = 0;
		char *last = strrchr(at, '/');
		size_t keep = *to == '/' || !last ? 0 : (size_t)(last + 1 - at);
		if ((st.st_uid && st.st_uid != geteuid()) || links >= MAX_DEPTH) { errno = ELOOP; return -1; }
		if (keep + (size_t)l >= sizeof at) { errno = ENAMETOOLONG; return -1; }
		memcpy(at + keep, to, (size_t)l + 1);
	}
}

const char *fops_why(int e) { return e == ELOOP ? "An app made a link there that leads somewhere else" : strerror(e); }

char *fops_read(const char *path, size_t max, size_t *n, char *err, size_t el)
{
	struct spot s;
	int fd = -1;
	if (!open_real(&s, path)) {
		fd = openat(s.dir, s.name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
		close_quietly(s.dir);
	}
	struct stat st;
	char *b = NULL;
	size_t got = 0;
	if (fd < 0 || fstat(fd, &st)) snprintf(err, el, "%s", fops_why(errno));
	else if (!S_ISREG(st.st_mode)) snprintf(err, el, "That is not a file.");
	else if ((unsigned long long)st.st_size > max) snprintf(err, el, "The file is too big.");
	else if (!(b = malloc((size_t)st.st_size + 1))) snprintf(err, el, "Out of memory.");
	while (b && got < (size_t)st.st_size) {
		ssize_t r = read(fd, b + got, (size_t)st.st_size - got);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) { snprintf(err, el, "%s", strerror(errno)); free(b); b = NULL; }       /* half a document is not opened */
		if (r <= 0) break;
		got += (size_t)r;
	}
	if (fd >= 0) close(fd);
	if (b) { b[got] = 0; *n = got; }
	return b;
}

static int write_all(int fd, const char *data, size_t n)
{
	while (n) {
		ssize_t w = write(fd, data, n);
		if (w < 0 && errno == EINTR) continue;
		if (w < 0) return -1;
		data += w;
		n -= (size_t)w;
	}
	return 0;
}

int fops_write(const char *home, unsigned apps_gid, const char *path, const void *data, size_t n, char *err, size_t el)
{
	char folder[PATH_MAX], downloads[PATH_MAX], tmp[64];
	struct spot s;
	struct stat st;
	if (open_real(&s, path)) { snprintf(err, el, "%s", fops_why(errno)); return -1; }
	if (!realpath(home, downloads) || strlen(downloads) + 11 > sizeof downloads) downloads[0] = 0;
	else strcat(downloads, "/Downloads");
	snprintf(tmp, sizeof tmp, "/proc/self/fd/%d", s.dir);
	ssize_t fl = readlink(tmp, folder, sizeof folder - 1);                       /* the path of the open folder */
	folder[fl < 0 ? 0 : fl] = 0;
	int have = !at_lstat(s.dir, s.name, &st);
	if (have && !S_ISREG(st.st_mode)) { snprintf(err, el, "%.100s is not a plain file.", s.name); close(s.dir); return -1; }
	snprintf(tmp, sizeof tmp, ".voidix-save-%d", (int)getpid());
	int flags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, fd = openat(s.dir, tmp, flags, have ? 0600 : 0644);
	if (fd < 0 && errno == EEXIST && !unlinkat(s.dir, tmp, 0)) fd = openat(s.dir, tmp, flags, have ? 0600 : 0644);      /* (left by a crash) */
	int r = fd < 0 ? -1 : write_all(fd, data, n);
	if (!r) {
		if (have) { (void)!fchown(fd, st.st_uid, st.st_gid); (void)!fchmod(fd, st.st_mode & 07777); }
		if (downloads[0] && fops_inside(downloads, folder) && !fstat(fd, &st) && !fchown(fd, (uid_t)-1, apps_gid)) (void)!fchmod(fd, (st.st_mode & 0777) | 0660);
		r = fsync(fd);
	}
	if (fd >= 0) {
		if (!r) r = renameat(s.dir, tmp, s.dir, s.name);
		int e = errno;
		close(fd);
		if (r) unlinkat(s.dir, tmp, 0);
		errno = e;
	}
	if (r) snprintf(err, el, "%s", strerror(errno));
	else {
		int dir = openat(s.dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);       /* the new name too */
		if (dir >= 0) { fsync(dir); close(dir); }
	}
	close(s.dir);
	return r;
}

void fops_stamp(const char *path, struct fstamp *s)
{
	struct stat st;
	memset(s, 0, sizeof *s);
	if (stat(path, &st)) return;
	*s = (struct fstamp){ 1, st.st_size, st.st_mtim };          /* (no file number: on a USB stick it can change by itself) */
}

int fops_changed(const char *path, const struct fstamp *s)
{
	struct fstamp now;
	fops_stamp(path, &now);
	return s->known && now.known && (s->size != now.size || s->mtime.tv_sec != now.mtime.tv_sec || s->mtime.tv_nsec != now.mtime.tv_nsec);
}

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
	if (!strpbrk(path, "\r\n")) fprintf(f, "path=%s\n", path);         /* (a name with a line break would write lines of its own) */
	fprintf(f, "date=%lld\n", (long long)time(NULL));
	if (fclose(f)) { unlink(info); return -1; }
	struct spot s, d;
	int r = open_spots(&s, path, &d, dst);
	if (!r) { r = rename_spot(&s, &d); close_quietly(s.dir); close_quietly(d.dir); }
	if (r) { int e = errno; unlink(info); errno = e; }
	return r;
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
	struct spot s, d;
	if (open_spot(&d, from, 1)) return -1;                       /* (its folder is made again if it is gone) */
	close(d.dir);
	if (fops_unique(dir, sl + 1, fresh, sizeof fresh)) { errno = ENAMETOOLONG; return -1; }
	if (pjoin(dst, sizeof dst, dir, fresh) || open_spots(&s, src, &d, dst)) return -1;
	int r = rename_spot(&s, &d);
	close_quietly(s.dir);
	close_quietly(d.dir);
	if (r) return -1;
	info_path(home, name, info, sizeof info);
	unlink(info);
	if (where) snprintf(where, wherelen, "%s", dst);
	return 0;
}

int fops_empty_trash(const char *home, fops_progress progress, void *ud)
{
	char t[PATH_MAX];
	snprintf(t, sizeof t, "%s/Trash", home);
	DIR *d = open_folder(AT_FDCWD, t);
	if (!d) return -1;
	struct run run = { .cb = progress, .ud = ud }, quiet = { 0 };
	const char *e;
	int r = 0;
	while (!r && (e = next_name(d))) if (strcmp(e, TRASH_INFO)) r = remove_at(dirfd(d), e, &run, 0);
	DIR *info = r ? NULL : open_folder(dirfd(d), TRASH_INFO);
	while (info && (e = next_name(info))) remove_at(dirfd(info), e, &quiet, 0);
	if (info) close_folder(info);
	close_folder(d);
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
		int hit = strcasestr(e->d_name, s->needle) != NULL, folder = e->d_type == DT_DIR;
		if (hit || e->d_type == DT_UNKNOWN) {                /* (most entries are only a name that does not match: not looked at) */
			struct stat st;
			if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW)) { s->rel[base ? base - 1 : 0] = 0; continue; }
			folder = S_ISDIR(st.st_mode);
			if (hit && add_hit(s, s->rel, &st) && s->truncated) {    /* the limit: stop looking */
				while (s->depth > 0) closedir(s->dir[--s->depth]);
				return 0;
			}
		}
		if (folder && s->depth < MAX_DEPTH) {                        /* links are not followed */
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
