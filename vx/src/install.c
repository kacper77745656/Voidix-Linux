/* Installing, removing and verifying packages in a root folder. */
#define _GNU_SOURCE
#include "vx.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- ownership map: every non-directory path owned by an installed package ---- */
struct own { char *path, *pkg; };
struct ownmap { struct own *v; size_t n, cap; };

static int cmpown(const void *a, const void *b)
{
	return strcmp(((const struct own *)a)->path, ((const struct own *)b)->path);
}

static void ownmap_load(const char *root, struct ownmap *m)
{
	struct strlist names = { 0 };
	db_list(root, &names);
	for (size_t i = 0; i < names.n; i++) {
		struct pkg p;
		if (db_load(root, names.v[i], &p)) continue;
		for (size_t j = 0; j < p.n; j++) {
			if (p.ent[j].type == ENT_DIR) continue;
			if (m->n == m->cap) m->v = xrealloc(m->v, (m->cap = m->cap ? m->cap * 2 : 256) * sizeof *m->v);
			m->v[m->n].path = xstrdup(p.ent[j].path);
			m->v[m->n].pkg = xstrdup(names.v[i]);
			m->n++;
		}
		pkg_free(&p);
	}
	sl_free(&names);
	if (m->n) qsort(m->v, m->n, sizeof *m->v, cmpown);
}

static const char *ownmap_find(const struct ownmap *m, const char *path)
{
	struct own key = { (char *)path, NULL };
	struct own *f = m->n ? bsearch(&key, m->v, m->n, sizeof *m->v, cmpown) : NULL;
	return f ? f->pkg : NULL;
}

static void ownmap_free(struct ownmap *m)
{
	for (size_t i = 0; i < m->n; i++) { free(m->v[i].path); free(m->v[i].pkg); }
	free(m->v);
}

/* ---- what a set of packages provides ---- */
static void add_provides(const struct pkg *p, struct strlist *names, struct strlist *libs)
{
	sl_add(names, kv_get(&p->meta, "name"));
	kv_all(&p->meta, "provides-lib", libs);
}

/* Report needs of p that names/libs don't cover. If before_names/libs are
 * given, only needs that WERE covered before count (used by remove, so
 * problems that already existed don't block it). */
static int check_needs_ex(const struct pkg *p, const struct strlist *names, const struct strlist *libs,
                          const struct strlist *bnames, const struct strlist *blibs)
{
	struct strlist need = { 0 }, needlib = { 0 };
	kv_all(&p->meta, "needs", &need);
	kv_all(&p->meta, "needs-lib", &needlib);
	int bad = 0;
	for (size_t i = 0; i < need.n; i++)
		if (!sl_has(names, need.v[i]) && (!bnames || sl_has(bnames, need.v[i]))) {
			warn("%s needs package %s, which %s", kv_get(&p->meta, "name"), need.v[i], bnames ? "would be removed" : "is not installed");
			bad = 1;
		}
	for (size_t i = 0; i < needlib.n; i++)
		if (!sl_has(libs, needlib.v[i]) && (!blibs || sl_has(blibs, needlib.v[i]))) {
			warn("%s needs library %s, which %s", kv_get(&p->meta, "name"), needlib.v[i],
			     blibs ? "would be removed" : "no installed package provides");
			bad = 1;
		}
	sl_free(&need); sl_free(&needlib);
	return bad;
}

static int check_needs(const struct pkg *p, const struct strlist *names, const struct strlist *libs)
{
	return check_needs_ex(p, names, libs, NULL, NULL);
}

static void remove_entries(const char *root, const struct pkg *old, const struct pkg *keep)
{
	/* Reverse order: files before the directories holding them. */
	for (size_t i = old->n; i-- > 0;) {
		const struct entry *e = &old->ent[i];
		int kept = 0;
		for (size_t j = 0; keep && j < keep->n && !kept; j++)
			kept = !strcmp(keep->ent[j].path, e->path);
		if (kept) continue;
		char *full = xasprintf("%s/%s", root, e->path);
		if (e->type == ENT_DIR) rmdir(full);     /* only if empty */
		else if (unlink(full) && errno != ENOENT) warn("cannot remove %s: %s", full, strerror(errno));
		free(full);
	}
}

static int install_one(const struct install_opts *o, const char *file, const struct ownmap *own)
{
	struct pkg p;
	if (pkg_read(file, &p, NULL)) return -1;
	const char *name = kv_get(&p.meta, "name");
	if (!name) { warn("%s: no name", file); pkg_free(&p); return -1; }

	/* Safety: no entry may pass through a symlink (on the system or inside
	 * the package), or a crafted package could write outside the root. */
	int bad = 0;
	for (size_t i = 0; i < p.n && !bad; i++) {
		char *path = xstrdup(p.ent[i].path);
		for (char *sl = strchr(path, '/'); sl && !bad; sl = strchr(sl + 1, '/')) {
			*sl = 0;
			char *full = xasprintf("%s/%s", o->root, path);
			struct stat st;
			if (lstat(full, &st) == 0 && S_ISLNK(st.st_mode)) {
				warn("%s: /%s goes through the symlink /%s; refusing", name, p.ent[i].path, path);
				bad = 1;
			}
			for (size_t j = 0; j < p.n && !bad; j++)
				if (p.ent[j].type == ENT_LINK && !strcmp(p.ent[j].path, path)) {
					warn("%s: /%s is inside the package's own symlink /%s; refusing", name, p.ent[i].path, path);
					bad = 1;
				}
			free(full);
			*sl = '/';
		}
		free(path);
	}
	if (bad) { pkg_free(&p); return -1; }

	/* Conflicts: a path owned by another package, or present but unowned. */
	for (size_t i = 0; i < p.n; i++) {
		struct entry *e = &p.ent[i];
		char *full = xasprintf("%s/%s", o->root, e->path);
		struct stat st;
		if (lstat(full, &st) == 0) {
			if (e->type == ENT_DIR) {
				if (!S_ISDIR(st.st_mode)) { warn("%s: %s exists and is not a directory", name, e->path); bad = 1; }
			} else if (S_ISDIR(st.st_mode)) {
				warn("%s: %s is a directory on the system", name, e->path); bad = 1;
			} else {
				const char *owner = ownmap_find(own, e->path);
				if (owner && strcmp(owner, name)) { warn("%s: %s belongs to package %s", name, e->path, owner); bad = 1; }
				else if (!owner && !o->force) { warn("%s: %s already exists (not from any package; --force overwrites)", name, e->path); bad = 1; }
			}
		}
		free(full);
	}
	if (bad) { pkg_free(&p); return -1; }

	/* Unpack file data next to its destination (*.vxnew), verified. */
	struct pkg data;
	if (pkg_read(file, &data, o->root)) {
		/* Clean up any half-unpacked files; the system is unchanged. */
		for (size_t i = 0; i < p.n; i++) {
			if (p.ent[i].type != ENT_FILE) continue;
			char *tmp = xasprintf("%s/%s.vxnew", o->root, p.ent[i].path);
			unlink(tmp);
			free(tmp);
		}
		warn("%s: not installed, nothing was changed", name);
		pkg_free(&p);
		return -1;
	}
	pkg_free(&data);

	/* Put everything in place: directories, links, then files by rename. */
	for (size_t i = 0; i < p.n; i++) {
		struct entry *e = &p.ent[i];
		char *full = xasprintf("%s/%s", o->root, e->path);
		if (e->type == ENT_DIR) {
			if (mkdir_p(full, e->mode & 07777)) die("cannot create %s: %s", full, strerror(errno));
			chmod(full, e->mode & 07777);
		} else if (e->type == ENT_LINK) {
			char *tmp = xasprintf("%s.vxnew", full);
			unlink(tmp);
			if (symlink(e->link, tmp) || rename(tmp, full)) die("cannot create link %s: %s", full, strerror(errno));
			free(tmp);
		} else {
			char *tmp = xasprintf("%s.vxnew", full);
			if (rename(tmp, full)) die("cannot install %s: %s", full, strerror(errno));
			free(tmp);
		}
		free(full);
	}

	/* Upgrade: drop files the old version had and the new one doesn't. */
	struct pkg old;
	int had_old = db_load(o->root, name, &old) == 0;
	if (had_old) {
		remove_entries(o->root, &old, &p);
		char *a = xasprintf("%s-%s", kv_get(&old.meta, "version"), kv_get(&old.meta, "release"));
		char *b = xasprintf("%s-%s", kv_get(&p.meta, "version"), kv_get(&p.meta, "release"));
		int c = vercmp(b, a);
		if (c == 0) info("reinstalled %s %s", name, b);
		else info("%s %s %s -> %s", c > 0 ? "upgraded" : "downgraded", name, a, b);
		free(a); free(b);
		pkg_free(&old);
	} else {
		info("installed %s %s-%s", name, kv_get(&p.meta, "version"), kv_get(&p.meta, "release"));
	}
	if (db_store(o->root, &p)) die("cannot record %s in the database", name);
	pkg_free(&p);
	return 0;
}

int vx_install(const struct install_opts *o, char **files, int nfiles)
{
	if (!o->nodeps) {
		struct strlist names = { 0 }, libs = { 0 }, newnames = { 0 };
		struct pkg *ps = xmalloc(nfiles * sizeof *ps);
		for (int i = 0; i < nfiles; i++) {
			if (pkg_read(files[i], &ps[i], NULL)) die("cannot read %s", files[i]);
			add_provides(&ps[i], &names, &libs);
			sl_add(&newnames, kv_get(&ps[i].meta, "name"));
		}
		struct strlist inst = { 0 };
		db_list(o->root, &inst);
		for (size_t i = 0; i < inst.n; i++) {
			if (sl_has(&newnames, inst.v[i])) continue;   /* being replaced */
			struct pkg p;
			if (db_load(o->root, inst.v[i], &p) == 0) { add_provides(&p, &names, &libs); pkg_free(&p); }
		}
		int bad = 0;
		for (int i = 0; i < nfiles; i++) { bad |= check_needs(&ps[i], &names, &libs); pkg_free(&ps[i]); }
		free(ps);
		sl_free(&names); sl_free(&libs); sl_free(&newnames); sl_free(&inst);
		if (bad) { warn("nothing installed (--nodeps skips this check)"); return 1; }
	}
	int rc = 0;
	for (int i = 0; i < nfiles; i++) {
		struct ownmap own = { 0 };
		ownmap_load(o->root, &own);
		if (install_one(o, files[i], &own)) rc = 1;
		ownmap_free(&own);
	}
	/* One write to the disk for everything installed (files were not synced one by one). */
	if (!rc && sync_fs(o->root)) rc = 1;
	return rc;
}

int vx_remove(const struct install_opts *o, char **names, int nnames)
{
	struct strlist removing = { 0 };
	for (int i = 0; i < nnames; i++) sl_add(&removing, names[i]);
	if (!o->nodeps) {
		/* What would remain must still have everything it needs. */
		struct strlist inst = { 0 }, pn = { 0 }, pl = { 0 }, bn = { 0 }, bl = { 0 };
		db_list(o->root, &inst);
		struct pkg *ps = xmalloc((inst.n + 1) * sizeof *ps);
		size_t np = 0;
		for (size_t i = 0; i < inst.n; i++) {
			struct pkg p;
			if (db_load(o->root, inst.v[i], &p)) continue;
			add_provides(&p, &bn, &bl);                 /* before */
			if (sl_has(&removing, inst.v[i])) { pkg_free(&p); continue; }
			add_provides(&p, &pn, &pl);                 /* after */
			ps[np++] = p;
		}
		int bad = 0;
		for (size_t i = 0; i < np; i++) { bad |= check_needs_ex(&ps[i], &pn, &pl, &bn, &bl); pkg_free(&ps[i]); }
		free(ps);
		sl_free(&inst); sl_free(&pn); sl_free(&pl); sl_free(&bn); sl_free(&bl);
		if (bad) { warn("nothing removed (--nodeps skips this check)"); sl_free(&removing); return 1; }
	}
	int rc = 0;
	for (int i = 0; i < nnames; i++) {
		struct pkg p;
		if (db_load(o->root, names[i], &p)) { warn("%s is not installed", names[i]); rc = 1; continue; }
		remove_entries(o->root, &p, NULL);
		db_delete(o->root, names[i]);
		info("removed %s", names[i]);
		pkg_free(&p);
	}
	sl_free(&removing);
	return rc;
}

int vx_verify(const char *root, char **names, int nnames)
{
	struct strlist list = { 0 };
	if (nnames) for (int i = 0; i < nnames; i++) sl_add(&list, names[i]);
	else db_list(root, &list);
	int problems = 0;
	for (size_t i = 0; i < list.n; i++) {
		struct pkg p;
		if (db_load(root, list.v[i], &p)) { warn("%s is not installed", list.v[i]); problems++; continue; }
		for (size_t j = 0; j < p.n; j++) {
			struct entry *e = &p.ent[j];
			char *full = xasprintf("%s/%s", root, e->path);
			struct stat st;
			const char *why = NULL;
			if (lstat(full, &st)) why = "missing";
			else if (e->type == ENT_DIR) { if (!S_ISDIR(st.st_mode)) why = "not a directory"; }
			else if (e->type == ENT_LINK) {
				char buf[4096];
				ssize_t n = readlink(full, buf, sizeof buf - 1);
				if (n < 0) why = "not a symlink";
				else { buf[n] = 0; if (strcmp(buf, e->link)) why = "symlink changed"; }
			} else {
				unsigned char d[SHA256_LEN];
				if (!S_ISREG(st.st_mode)) why = "not a regular file";
				else if ((uint64_t)st.st_size != e->size) why = "size changed";
				else if (sha256_file(full, d) || memcmp(d, e->hash, SHA256_LEN)) why = "content changed";
				else if ((st.st_mode & 07777) != (e->mode & 07777)) why = "permissions changed";
			}
			if (why) { printf("%s: /%s: %s\n", list.v[i], e->path, why); problems++; }
			free(full);
		}
		pkg_free(&p);
	}
	sl_free(&list);
	if (!problems) info("all files verified");
	return problems ? 1 : 0;
}
