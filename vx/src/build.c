/* vx build: recipe -> sandboxed build -> .vx package.
 *
 * A recipe is a folder with:
 *   info   "key = value" metadata (read as data, never executed)
 *   build  a short shell script, run inside the sandbox with:
 *          $S (unpacked source folder), $DEST (install here), $JOBS,
 *          $CFLAGS/$CXXFLAGS/$LDFLAGS (Voidix flags), $VX_HOST (configure
 *          --host option in bootstrap mode, empty otherwise)
 *
 * Two kinds of build root:
 *   normal     only Voidix packages: build-base + the recipe's build-needs,
 *              installed from the package folder (--repo)
 *   bootstrap  (--bootstrap DIR) the build machine's /usr read-only plus the
 *              cross toolchain; only for the temporary tools that start a new
 *              system (milestone 4), whose packages are rebuilt normally later */
#define _GNU_SOURCE
#include "vx.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SOURCE_DATE_EPOCH "1760400000"

static const char *base(const char *path)
{
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

/* Stream local sources to a temporary file and publish only verified bytes. */
static int cache_local_source(const char *source, const char *dest, const unsigned char expected[SHA256_LEN])
{
	int in = open(source, O_RDONLY | O_CLOEXEC);
	if (in < 0) return -1;
	char *tmp = xasprintf("%s.XXXXXX", dest);
	int out = mkstemp(tmp);
	if (out < 0) { close(in); free(tmp); return -1; }
	struct sha256 hash;
	sha256_init(&hash);
	unsigned char buf[65536], actual[SHA256_LEN];
	int error = 0;
	for (;;) {
		ssize_t n = read(in, buf, sizeof buf);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) { error = errno; break; }
		if (!n) break;
		sha256_update(&hash, buf, (size_t)n);
		for (ssize_t pos = 0; pos < n;) {
			ssize_t written = write(out, buf + pos, (size_t)(n - pos));
			if (written < 0 && errno == EINTR) continue;
			if (written <= 0) { error = written < 0 ? errno : EIO; break; }
			pos += written;
		}
		if (error) break;
	}
	sha256_final(&hash, actual);
	if (!error && memcmp(actual, expected, SHA256_LEN)) error = EINVAL;
	if (!error && fchmod(out, 0644)) error = errno;
	if (!error && fsync(out)) error = errno;
	if (close(out) && !error) error = errno;
	close(in);
	if (!error && rename(tmp, dest)) error = errno;
	if (error) unlink(tmp);
	free(tmp);
	if (error) { errno = error; return -1; }
	return 0;
}

/* Download (with the build machine's curl, for now) and check sources. */
static void fetch_sources(const struct build_opts *o, struct strlist *src, struct strlist *sum)
{
	mkdir_p(o->cache_dir, 0755);
	for (size_t i = 0; i < src->n; i++) {
		char *dst = xasprintf("%s/%s", o->cache_dir, base(src->v[i]));
		unsigned char want[SHA256_LEN], got[SHA256_LEN];
		if (sha256_unhex(sum->v[i], want)) die("bad sha256 for %s", src->v[i]);
		if (!exists(dst) || sha256_file(dst, got) || memcmp(got, want, SHA256_LEN)) {
			if (strstr(src->v[i], "://")) {
				info("downloading %s", src->v[i]);
				char *tmp = xasprintf("%s.part", dst);
				char *argv[] = { "curl", "-fsSL", "--proto", "=https", "-o", tmp, src->v[i], NULL };
				if (run(argv)) die("download failed: %s", src->v[i]);
				if (rename(tmp, dst)) die("rename %s: %s", tmp, strerror(errno));
				free(tmp);
			} else {
				/* Local files may be large, so copy and verify without loading them into RAM. */
				char *local = xasprintf("%s/%s", o->recipe_dir, src->v[i]);
				if (cache_local_source(local, dst, want)) die("cannot copy or verify %s: %s", local, strerror(errno));
				free(local);
				free(dst);
				continue;
			}
			if (sha256_file(dst, got) || memcmp(got, want, SHA256_LEN)) {
				char hex[65];
				sha256_hex(got, hex);
				die("checksum mismatch for %s\n  expected %s\n  got      %s", src->v[i], sum->v[i], hex);
			}
		}
		free(dst);
	}
}

/* Find the newest package called name in one repo folder. */
static char *repo_find_one(const char *repo, const char *name)
{
	DIR *d = opendir(repo);
	if (!d) return NULL;
	char *best = NULL, *bestver = NULL;
	struct dirent *e;
	size_t nl = strlen(name);
	while ((e = readdir(d))) {
		const char *f = e->d_name;
		size_t fl = strlen(f);
		if (fl < nl + 4 || strncmp(f, name, nl) || f[nl] != '-' || strcmp(f + fl - 3, ".vx")) continue;
		char *path = xasprintf("%s/%s", repo, f);
		struct pkg p;
		if (pkg_read(path, &p, NULL) == 0 && !strcmp(kv_get(&p.meta, "name"), name)) {
			char *ver = xasprintf("%s-%s", kv_get(&p.meta, "version"), kv_get(&p.meta, "release"));
			if (!bestver || vercmp(ver, bestver) > 0) { free(best); free(bestver); best = path; bestver = ver; path = NULL; }
			else free(ver);
			pkg_free(&p);
		}
		free(path);
	}
	closedir(d);
	free(bestver);
	return best;
}

/* repos is a ':'-separated list; earlier folders win (e.g. "final:temporary"). */
static char *repo_find(const char *repos, const char *name)
{
	char *copy = xstrdup(repos), *save = NULL, *found = NULL;
	for (char *r = strtok_r(copy, ":", &save); r && !found; r = strtok_r(NULL, ":", &save))
		found = repo_find_one(r, name);
	free(copy);
	return found;
}

static void install_from_repo(const char *repo, const char *root, struct strlist *names)
{
	char **files = xmalloc((names->n + 1) * sizeof *files);
	for (size_t i = 0; i < names->n; i++) {
		files[i] = repo_find(repo, names->v[i]);
		if (!files[i]) die("build needs %s, but no %s package is in %s", names->v[i], names->v[i], repo);
	}
	struct install_opts io = { root, 1, 0 };
	if (names->n && vx_install(&io, files, names->n)) die("cannot assemble the build root");
	for (size_t i = 0; i < names->n; i++) free(files[i]);
	free(files);
}

/* Collected package contents. */
struct item { char *rel, *src; char type; };
struct items { struct item *v; size_t n, cap; };

/* Merged /usr: fold bin, sbin, lib, lib64, usr/sbin, usr/lib64 into usr/bin and usr/lib. */
static char *fold(const char *rel)
{
	static const char *map[][2] = {
		{ "bin", "usr/bin" }, { "sbin", "usr/bin" }, { "lib64", "usr/lib" }, { "lib", "usr/lib" },
		{ "usr/sbin", "usr/bin" }, { "usr/lib64", "usr/lib" },
	};
	for (size_t i = 0; i < sizeof map / sizeof *map; i++) {
		size_t l = strlen(map[i][0]);
		if (!strncmp(rel, map[i][0], l) && (rel[l] == 0 || rel[l] == '/'))
			return xasprintf("%s%s", map[i][1], rel + l);
	}
	return xstrdup(rel);
}

static void walk(const char *disk, const char *rel, struct items *out)
{
	DIR *d = opendir(disk);
	if (!d) die("cannot read %s", disk);
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char *cd = xasprintf("%s/%s", disk, e->d_name);
		char *cr = *rel ? xasprintf("%s/%s", rel, e->d_name) : xstrdup(e->d_name);
		struct stat st;
		if (lstat(cd, &st)) die("lstat %s", cd);
		char t = S_ISDIR(st.st_mode) ? ENT_DIR : S_ISLNK(st.st_mode) ? ENT_LINK : S_ISREG(st.st_mode) ? ENT_FILE : 0;
		if (!t) die("%s: unsupported file type (only files, folders and symlinks)", cr);
		if (out->n == out->cap) out->v = xrealloc(out->v, (out->cap = out->cap ? out->cap * 2 : 256) * sizeof *out->v);
		out->v[out->n++] = (struct item){ fold(cr), xstrdup(cd), t };
		if (t == ENT_DIR) walk(cd, cr, out);
		free(cd); free(cr);
	}
	closedir(d);
}

static int cmpitem(const void *a, const void *b)
{
	return strcmp(((const struct item *)a)->rel, ((const struct item *)b)->rel);
}

/* Documentation is dropped (decided 2026-10-15) unless the recipe says docs = keep. */
static int is_doc(const char *rel)
{
	static const char *docs[] = { "usr/share/man", "usr/share/info", "usr/share/doc" };
	for (size_t i = 0; i < 3; i++) {
		size_t l = strlen(docs[i]);
		if (!strncmp(rel, docs[i], l) && (rel[l] == 0 || rel[l] == '/')) return 1;
	}
	return 0;
}

/* Write one package from the items assigned to it (owner[i] == which). */
static void write_one(const struct build_opts *o, struct kvlist *rmeta, const char *pname, int is_main,
                      struct items *it, const int *owner, int which, const char *device)
{
	struct pkg p = { 0 };
	struct strlist provides = { 0 }, needs_lib = { 0 };
	uint64_t total = 0;
	for (size_t i = 0; i < it->n; i++) {
		struct item *x = &it->v[i];
		if (owner[i] != which) continue;
		struct stat st;
		lstat(x->src, &st);
		struct entry e = { 0 };
		e.type = x->type;
		e.mode = st.st_mode & 07777;
		e.path = xstrdup(x->rel);
		if (x->type == ENT_LINK) {
			char buf[4096];
			ssize_t n = readlink(x->src, buf, sizeof buf - 1);
			if (n < 0) die("readlink %s", x->src);
			buf[n] = 0;
			e.link = xstrdup(buf);
			e.mode = 0777;
		} else if (x->type == ENT_FILE) {
			e.size = st.st_size;
			total += st.st_size;
			if (sha256_file(x->src, e.hash)) die("cannot hash %s", x->src);
			e.src = xstrdup(x->src);
			char *soname = NULL;
			if (elf_deps(x->src, &needs_lib, &soname) == 1 && soname) {
				if (!strncmp(x->rel, "usr/lib/", 8) && !sl_has(&provides, soname)) sl_add(&provides, soname);
				free(soname);
			}
		}
		pkg_add_entry(&p, e);
	}
	struct strlist ext = { 0 };
	for (size_t i = 0; i < needs_lib.n; i++)
		if (!sl_has(&provides, needs_lib.v[i])) sl_add(&ext, needs_lib.v[i]);
	sl_sort(&ext); sl_sort(&provides);

	kv_add(&p.meta, "name", pname);
	static const char *copy[] = { "version", "release", "description", "license", "url" };
	for (size_t i = 0; i < sizeof copy / sizeof *copy; i++) {
		const char *v = kv_get(rmeta, copy[i]);
		if (!v) continue;
		if (!is_main && !strcmp(copy[i], "description")) {
			char *d = xasprintf("%s (part of %s)", v, kv_get(rmeta, "name"));
			kv_add(&p.meta, "description", d);
			free(d);
		} else kv_add(&p.meta, copy[i], v);
	}
	if (is_main) {
		struct strlist needs = { 0 };
		kv_all(rmeta, "needs", &needs);
		sl_sort(&needs);
		for (size_t i = 0; i < needs.n; i++) kv_add(&p.meta, "needs", needs.v[i]);
		sl_free(&needs);
	}
	for (size_t i = 0; i < ext.n; i++) kv_add(&p.meta, "needs-lib", ext.v[i]);
	for (size_t i = 0; i < provides.n; i++) kv_add(&p.meta, "provides-lib", provides.v[i]);
	if (device) kv_add(&p.meta, "device", device);
	char *sz = xasprintf("%llu", (unsigned long long)total);
	kv_add(&p.meta, "installed-size", sz);
	free(sz);

	mkdir_p(o->out_dir, 0755);
	char *out = xasprintf("%s/%s-%s-%s.vx", o->out_dir, pname, kv_get(rmeta, "version"), kv_get(rmeta, "release"));
	if (pkg_write(&p, out)) die("cannot write %s", out);
	char hex[65];
	unsigned char d[SHA256_LEN];
	sha256_file(out, d);
	sha256_hex(d, hex);
	struct stat st;
	stat(out, &st);
	info("built %s (%zu entries, %llu KB installed, %lld KB package)", out, p.n,
		(unsigned long long)(total + 1023) / 1024, (long long)(st.st_size + 1023) / 1024);
	info("  sha256 %s", hex);
	for (size_t i = 0; i < ext.n; i++) info("  needs library %s", ext.v[i]);
	for (size_t i = 0; i < provides.n; i++) info("  provides library %s", provides.v[i]);
	free(out);
	sl_free(&ext); sl_free(&provides); sl_free(&needs_lib);
	pkg_free(&p);
}

static void make_package(const struct build_opts *o, struct kvlist *rmeta, const char *dest, const char *device)
{
	struct items all = { 0 }, it = { 0 };
	walk(dest, "", &all);
	if (all.n) qsort(all.v, all.n, sizeof *all.v, cmpitem);
	const char *name = kv_get(rmeta, "name");
	const char *docs = kv_get(rmeta, "docs");
	int keep_docs = docs && !strcmp(docs, "keep");

	/* Checks, merging of folded directories, documentation dropping. */
	for (size_t i = 0; i < all.n; i++) {
		struct item *x = &all.v[i];
		if (it.n && !strcmp(x->rel, it.v[it.n - 1].rel)) {
			if (x->type == ENT_DIR && it.v[it.n - 1].type == ENT_DIR) { free(x->rel); free(x->src); continue; }
			die("%s: /%s is installed twice (merged /usr folds bin, sbin, lib)", name, x->rel);
		}
		if (strcmp(x->rel, "usr") && strncmp(x->rel, "usr/", 4)) {
			if (!strcmp(x->rel, "etc") || !strncmp(x->rel, "etc/", 4))
				die("%s: installs /%s, but packages must not touch /etc (Voidix keeps defaults in /usr)", name, x->rel);
			die("%s: installs /%s; Voidix packages may only install under /usr", name, x->rel);
		}
		if (!keep_docs && is_doc(x->rel)) { free(x->rel); free(x->src); continue; }
		/* libtool archives (.la) hard-code build paths and break later
		 * builds; nothing needs them with shared libraries. */
		size_t rl = strlen(x->rel);
		if (x->type == ENT_FILE && rl > 3 && !strcmp(x->rel + rl - 3, ".la") && !strncmp(x->rel, "usr/lib/", 8)) {
			free(x->rel); free(x->src); continue;
		}
		if (it.n == it.cap) it.v = xrealloc(it.v, (it.cap = it.cap ? it.cap * 2 : 256) * sizeof *it.v);
		it.v[it.n++] = *x;
	}
	free(all.v);

	/* Split packages: "split = SUBNAME pattern..." (patterns match /usr paths, * spans folders). */
	struct strlist subs = { 0 };
	struct kvlist pats = { 0 };   /* key = sub name, val = pattern */
	for (size_t i = 0; i < rmeta->n; i++) {
		if (strcmp(rmeta->v[i].key, "split")) continue;
		char *copy = xstrdup(rmeta->v[i].val), *save = NULL;
		char *sub = strtok_r(copy, " \t", &save);
		if (!sub) die("%s: empty split line", name);
		if (!sl_has(&subs, sub)) sl_add(&subs, sub);
		for (char *pt = strtok_r(NULL, " \t", &save); pt; pt = strtok_r(NULL, " \t", &save)) {
			while (*pt == '/') pt++;
			kv_add(&pats, sub, pt);
		}
		free(copy);
	}
	int *owner = xmalloc((it.n + 1) * sizeof *owner);
	for (size_t i = 0; i < it.n; i++) {
		owner[i] = 0;
		if (it.v[i].type == ENT_DIR) continue;
		for (size_t k = 0; k < pats.n && !owner[i]; k++)
			if (fnmatch(pats.v[k].val, it.v[i].rel, 0) == 0)
				for (size_t sidx = 0; sidx < subs.n; sidx++)
					if (!strcmp(subs.v[sidx], pats.v[k].key)) { owner[i] = (int)sidx + 1; break; }
	}
	/* Directories go to every package with something inside them; empty
	 * ones stay in the main package. Written per package below. */
	for (size_t sidx = 0; sidx <= subs.n; sidx++) {
		int which = (int)sidx;
		int *own2 = xmalloc((it.n + 1) * sizeof *own2);
		int any = 0;
		for (size_t i = 0; i < it.n; i++) {
			own2[i] = -1;
			if (it.v[i].type != ENT_DIR) { if (owner[i] == which) { own2[i] = which; any = 1; } continue; }
			size_t l = strlen(it.v[i].rel);
			int used = 0, used_any = 0;
			for (size_t j = 0; j < it.n; j++) {
				if (it.v[j].type == ENT_DIR) continue;
				if (!strncmp(it.v[j].rel, it.v[i].rel, l) && it.v[j].rel[l] == '/') {
					used_any = 1;
					if (owner[j] == which) used = 1;
				}
			}
			if (used || (!used_any && which == 0)) own2[i] = which;
		}
		if (which > 0 && !any) die("%s: split %s matched no files", name, subs.v[which - 1]);
		write_one(o, rmeta, which ? subs.v[which - 1] : name, which == 0, &it, own2, which, device);
		free(own2);
	}
	free(owner);
	sl_free(&subs);
	kv_free(&pats);
	for (size_t i = 0; i < it.n; i++) { free(it.v[i].rel); free(it.v[i].src); }
	free(it.v);
}

static void chown_tree(const char *path, unsigned uid)
{
	struct stat st;
	if (lstat(path, &st)) return;
	lchown(path, uid, uid);
	if (!S_ISDIR(st.st_mode)) return;
	DIR *d = opendir(path);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char *c = xasprintf("%s/%s", path, e->d_name);
		chown_tree(c, uid);
		free(c);
	}
	closedir(d);
}

int vx_build(const struct build_opts *o)
{
	char *ipath = xasprintf("%s/info", o->recipe_dir), *bpath = xasprintf("%s/build", o->recipe_dir);
	char *itext = read_file(ipath, NULL);
	if (!itext) die("cannot read %s", ipath);
	if (!exists(bpath)) die("missing %s", bpath);
	struct kvlist rmeta = { 0 };
	if (kv_parse(&rmeta, itext, ipath)) die("%s has errors", ipath);
	free(itext);
	const char *name = kv_get(&rmeta, "name"), *ver = kv_get(&rmeta, "version"), *rel = kv_get(&rmeta, "release");
	if (!name || !ver || !rel) die("%s needs name, version and release", ipath);
	struct strlist src = { 0 }, sum = { 0 }, bneeds = { 0 };
	for (size_t i = 0; i < rmeta.n; i++) {
		if (!strcmp(rmeta.v[i].key, "source")) sl_add(&src, rmeta.v[i].val);
		if (!strcmp(rmeta.v[i].key, "sha256")) sl_add(&sum, rmeta.v[i].val);
	}
	if (src.n != sum.n) die("%s: every source needs its own sha256 line", ipath);
	kv_all(&rmeta, "build-needs", &bneeds);

	/* Device flags (CFLAGS etc.) from the device profile. */
	struct kvlist flags = { 0 };
	if (o->flags_file) {
		char *ft = read_file(o->flags_file, NULL);
		if (!ft || kv_parse(&flags, ft, o->flags_file)) die("cannot read %s", o->flags_file);
		free(ft);
	}
	const char *device = kv_get(&flags, "DEVICE");

	info("building %s %s-%s (%s mode)", name, ver, rel, o->bootstrap ? "bootstrap" : "normal");
	fetch_sources(o, &src, &sum);

	char *work = xasprintf("%s/%s", o->work_dir, name);
	char *wsrc = xasprintf("%s/src", work), *wdest = xasprintf("%s/dest", work);
	char *wroot = xasprintf("%s/root", work), *wvx = xasprintf("%s/vx", work), *wdeps = xasprintf("%s/deps", work);
	rm_rf(work);
	if (mkdir_p(wsrc, 0755) || mkdir_p(wdest, 0755) || mkdir_p(wvx, 0755)) die("cannot create %s", work);
	unsigned uid = sandbox_outside_uid();
	chown_tree(wsrc, uid); chown_tree(wdest, uid);

	struct sandbox sb = { 0 };
	if (o->bootstrap) {
		/* Build machine tools, read-only; cross toolchain at its own path. */
		sl_add(&sb.ro_binds, "/usr:/usr");
		sl_add(&sb.ro_binds, "/etc:/etc");
		char *b = xasprintf("%s:%s", o->bootstrap, o->bootstrap);
		sl_add(&sb.ro_binds, b);
		free(b);
		if (bneeds.n) {
			mkdir_p(wdeps, 0755);
			install_from_repo(o->repo_dir, wdeps, &bneeds);
			b = xasprintf("%s:/deps", wdeps);
			sl_add(&sb.ro_binds, b);
			free(b);
		}
	} else {
		/* Only Voidix packages: build-base + build-needs. */
		struct strlist all = { 0 };
		char *bb = xasprintf("%s/../build-base", o->recipe_dir);
		char *bbt = read_file(bb, NULL);
		if (bbt) {
			struct kvlist k = { 0 };
			kv_parse(&k, bbt, bb);
			kv_all(&k, "package", &all);
			kv_free(&k);
			free(bbt);
		}
		free(bb);
		for (size_t i = 0; i < bneeds.n; i++) if (!sl_has(&all, bneeds.v[i])) sl_add(&all, bneeds.v[i]);
		/* build-tools: only in normal mode (bootstrap uses the machine's own). */
		struct strlist tools = { 0 };
		kv_all(&rmeta, "build-tools", &tools);
		for (size_t i = 0; i < tools.n; i++) if (!sl_has(&all, tools.v[i])) sl_add(&all, tools.v[i]);
		sl_free(&tools);
		mkdir_p(wroot, 0755);
		install_from_repo(o->repo_dir, wroot, &all);
		char *b = xasprintf("%s/usr:/usr", wroot);
		sl_add(&sb.ro_binds, b);
		free(b);
		/* Minimal /etc for programs that look up users. */
		char *etc = xasprintf("%s/etc", work);
		mkdir_p(etc, 0755);
		char *pw = xasprintf("%s/passwd", etc), *gr = xasprintf("%s/group", etc);
		write_file(pw, "root:x:0:0:root:/tmp:/bin/sh\n", 29, 0644);
		write_file(gr, "root:x:0:\n", 10, 0644);
		free(pw); free(gr);
		b = xasprintf("%s:/etc", etc);
		sl_add(&sb.ro_binds, b);
		free(b); free(etc);
		sl_free(&all);
	}
	char *b = xasprintf("%s:/sources", o->cache_dir); sl_add(&sb.ro_binds, b); free(b);
	b = xasprintf("%s:/vx", wvx); sl_add(&sb.ro_binds, b); free(b);
	b = xasprintf("%s:/src", wsrc); sl_add(&sb.rw_binds, b); free(b);
	b = xasprintf("%s:/dest", wdest); sl_add(&sb.rw_binds, b); free(b);

	/* The script vx runs: unpack, then the recipe, then strip. */
	char *script = xasprintf("%s/run", wvx);
	char *recipe_copy = xasprintf("%s/build", wvx);
	size_t blen;
	char *btext = read_file(bpath, &blen);
	if (!btext || write_file(recipe_copy, btext, blen, 0644)) die("cannot stage %s", bpath);
	free(btext);
	size_t cap = 4096, len = 0;
	char *s = xmalloc(cap);
#define ADD(...) do { \
		char *_t = xasprintf(__VA_ARGS__); \
		size_t _l = strlen(_t); \
		while (len + _l + 1 > cap) s = xrealloc(s, cap *= 2); \
		memcpy(s + len, _t, _l + 1); \
		len += _l; \
		free(_t); \
	} while (0)
	ADD("set -e\ncd /src\n");
	for (size_t i = 0; i < src.n; i++) {
		const char *f = base(src.v[i]);
		if (strstr(f, ".tar") || strstr(f, ".tgz")) ADD("tar --no-same-owner -xf '/sources/%s'\n", f);
		else ADD("cp '/sources/%s' .\n", f);
	}
	ADD("set -- */\nif [ $# -eq 1 ] && [ -d \"$1\" ]; then S=/src/${1%%/}; else S=/src; fi\nexport S\ncd \"$S\"\n");
	ADD("echo \"vx: running recipe in $S\"\n. /vx/build\n");
	const char *strip = kv_get(&rmeta, "strip");
	if (!strip || strcmp(strip, "no")) {
		ADD("cd /dest\nfind . -type f | while read -r f; do\n"
		    "  case \"$f\" in *.o|*.ko) continue;; esac\n"
		    "  set -- $(od -An -tx1 -N4 \"$f\")\n"
		    "  if [ \"${1-}\" = 7f ] && [ \"${2-}\" = 45 ] && [ \"${3-}\" = 4c ] && [ \"${4-}\" = 46 ]; then\n"
		    "    \"$STRIP\" --strip-unneeded \"$f\" 2>/dev/null || true\n"
		    "  fi\ndone\n");
	}
#undef ADD
	if (write_file(script, s, len, 0644)) die("cannot write %s", script);
	free(s);

	/* Environment: nothing from the caller leaks in. */
	struct strlist env = { 0 };
	char *jobs = xasprintf("%d", o->jobs > 0 ? o->jobs : 1);
	const char *target = "x86_64-voidix-linux-gnu";
	char *e;
#define ENV(...) do { e = xasprintf(__VA_ARGS__); sl_add(&env, e); free(e); } while (0)
	if (o->bootstrap) ENV("PATH=%s/tools/bin:/usr/bin", o->bootstrap);
	else ENV("PATH=/usr/bin");
	ENV("HOME=/tmp"); ENV("TMPDIR=/tmp"); ENV("LC_ALL=C"); ENV("TZ=UTC"); ENV("SHELL=/bin/sh");
	ENV("SOURCE_DATE_EPOCH=" SOURCE_DATE_EPOCH);
	ENV("NAME=%s", name); ENV("VERSION=%s", ver); ENV("RELEASE=%s", rel);
	ENV("SRC=/src"); ENV("DEST=/dest"); ENV("JOBS=%s", jobs); ENV("MAKEFLAGS=-j%s", jobs);
	const char *cfl = kv_get(&flags, "CFLAGS"), *cxx = kv_get(&flags, "CXXFLAGS"), *ldf = kv_get(&flags, "LDFLAGS");
	const char *depsI = (o->bootstrap && bneeds.n) ? " -I/deps/usr/include" : "";
	const char *depsL = (o->bootstrap && bneeds.n) ? " -L/deps/usr/lib -Wl,-rpath-link,/deps/usr/lib" : "";
	ENV("CFLAGS=%s -ffile-prefix-map=/src=/usr/src/%s", cfl ? cfl : "-O2", name);
	ENV("CXXFLAGS=%s -ffile-prefix-map=/src=/usr/src/%s", cxx ? cxx : "-O2", name);
	ENV("CPPFLAGS=%s", depsI + (*depsI == ' '));
	ENV("LDFLAGS=%s%s", ldf ? ldf : "", depsL);
	if (o->bootstrap) {
		/* Both --build and --host: otherwise configure may run a test
		 * program, see it work (same CPU family) and wrongly decide this
		 * is not a cross build. */
		ENV("VX_HOST=--build=x86_64-pc-linux-gnu --host=%s", target);
		ENV("VX_TARGET=%s", target);
		ENV("CC=%s-gcc", target); ENV("CXX=%s-g++", target); ENV("AR=%s-ar", target);
		ENV("RANLIB=%s-ranlib", target); ENV("STRIP=%s-strip", target);
		if (bneeds.n) ENV("VX_DEPS=/deps");
	} else {
		ENV("VX_HOST="); ENV("VX_TARGET="); ENV("CC=gcc"); ENV("CXX=g++"); ENV("STRIP=strip");
	}
	if (device) ENV("DEVICE=%s", device);
#undef ENV
	char **envp = xmalloc((env.n + 1) * sizeof *envp);
	for (size_t i = 0; i < env.n; i++) envp[i] = env.v[i];
	envp[env.n] = NULL;
	char *argv[] = { "/bin/sh", "/vx/run", NULL };
	sb.argv = argv;
	sb.envp = envp;

	/* The build's output goes to work/build.log only; the terminal gets its last 25 lines if it fails. */
	char *logp = xasprintf("%s/build.log", work);
	int logfd = open(logp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (logfd < 0) die("cannot create %s", logp);
	int saved_out = dup(1), saved_err = dup(2);
	fflush(stdout);
	dup2(logfd, 1); dup2(logfd, 2);
	time_t t0 = time(NULL);
	int rc = sandbox_run(&sb);
	fflush(stdout);
	dup2(saved_out, 1); dup2(saved_err, 2);
	close(saved_out); close(saved_err); close(logfd);
	if (rc) {
		char *tail[] = { "tail", "-n", "25", logp, NULL };
		run(tail);
		die("build of %s failed (exit %d); full log: %s", name, rc, logp);
	}
	info("build finished in %lds; log: %s", (long)(time(NULL) - t0), logp);
	make_package(o, &rmeta, wdest, device);
	/* Success: keep only the log (failed builds keep everything for debugging). */
	rm_rf(wsrc); rm_rf(wdest); rm_rf(wroot); rm_rf(wdeps);

	free(logp); free(jobs); free(envp); free(script); free(recipe_copy);
	sl_free(&env); sl_free(&sb.ro_binds); sl_free(&sb.rw_binds);
	sl_free(&src); sl_free(&sum); sl_free(&bneeds);
	kv_free(&rmeta); kv_free(&flags);
	free(work); free(wsrc); free(wdest); free(wroot); free(wvx); free(wdeps); free(ipath); free(bpath);
	return 0;
}
