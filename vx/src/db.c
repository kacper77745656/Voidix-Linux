/* Installed-package database. It lives inside the system it describes
 * (ROOT/usr/lib/vx/db/NAME/), so with generations it rolls back together
 * with the files it lists.
 *   meta   the package's "key = value" metadata
 *   files  one line per entry: type TAB mode(octal) TAB size TAB sha256 TAB path [TAB link] */
#define _GNU_SOURCE
#include "vx.h"

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

char *db_dir(const char *root)
{
	return xasprintf("%s/usr/lib/vx/db", root);
}

int db_list(const char *root, struct strlist *names)
{
	char *d = db_dir(root);
	DIR *dir = opendir(d);
	free(d);
	if (!dir) return 0;
	struct dirent *e;
	while ((e = readdir(dir)))
		if (e->d_name[0] != '.') sl_add(names, e->d_name);
	closedir(dir);
	sl_sort(names);
	return 0;
}

/* Load package metadata without parsing its file list. */
int db_load_meta(const char *root, const char *name, struct pkg *p)
{
	memset(p, 0, sizeof *p);
	char *dir = db_dir(root);
	char *mp = xasprintf("%s/%s/meta", dir, name);
	char *fp = xasprintf("%s/%s/files", dir, name);
	free(dir);
	char *meta = read_file(mp, NULL);
	int fd = open(fp, O_RDONLY | O_CLOEXEC);
	free(mp);
	free(fp);
	if (!meta || fd < 0) {
		free(meta);
		if (fd >= 0) close(fd);
		return -1;
	}
	close(fd);
	kv_parse(&p->meta, meta, name);
	free(meta);
	return 0;
}

int db_load(const char *root, const char *name, struct pkg *p)
{
	memset(p, 0, sizeof *p);
	char *d = db_dir(root);
	char *mp = xasprintf("%s/%s/meta", d, name), *fp = xasprintf("%s/%s/files", d, name);
	free(d);
	char *meta = read_file(mp, NULL), *files = read_file(fp, NULL);
	free(mp); free(fp);
	if (!meta || !files) { free(meta); free(files); return -1; }
	kv_parse(&p->meta, meta, name);
	free(meta);
	char *next;
	for (char *line = files; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next) *next++ = 0;
		char *f[6] = { 0 };
		int nf = 0;
		for (char *s = line; nf < 6; nf++) {
			f[nf] = s;
			char *t = strchr(s, '\t');
			if (!t) { nf++; break; }
			*t = 0;
			s = t + 1;
		}
		if (nf < 5) continue;
		struct entry e = { 0 };
		e.type = f[0][0];
		e.mode = strtoul(f[1], NULL, 8);
		e.size = strtoull(f[2], NULL, 10);
		if (e.type == ENT_FILE) sha256_unhex(f[3], e.hash);
		e.path = xstrdup(f[4]);
		if (nf > 5 && f[5]) e.link = xstrdup(f[5]);
		pkg_add_entry(p, e);
	}
	free(files);
	return 0;
}

int db_store(const char *root, const struct pkg *p)
{
	const char *name = kv_get(&p->meta, "name");
	char *d = db_dir(root);
	char *pd = xasprintf("%s/%s", d, name);
	free(d);
	if (mkdir_p(pd, 0755)) { free(pd); return -1; }
	size_t cap = 4096, len = 0;
	char *buf = xmalloc(cap);
	for (size_t i = 0; i < p->n; i++) {
		const struct entry *e = &p->ent[i];
		char hex[65] = "-";
		if (e->type == ENT_FILE) sha256_hex(e->hash, hex);
		char *line = xasprintf("%c\t%o\t%llu\t%s\t%s%s%s\n", e->type, (unsigned)e->mode,
			(unsigned long long)e->size, hex, e->path, e->link ? "\t" : "", e->link ? e->link : "");
		size_t l = strlen(line);
		while (len + l + 1 > cap) buf = xrealloc(buf, cap *= 2);
		memcpy(buf + len, line, l);
		len += l;
		free(line);
	}
	char *meta = kv_format(&p->meta);
	char *mp = xasprintf("%s/meta", pd), *fp = xasprintf("%s/files", pd);
	int r = write_file(fp, buf, len, 0644) || write_file(mp, meta, strlen(meta), 0644);
	free(buf); free(meta); free(mp); free(fp); free(pd);
	return r ? -1 : 0;
}

int db_delete(const char *root, const char *name)
{
	char *d = db_dir(root);
	char *pd = xasprintf("%s/%s", d, name);
	int r = rm_rf(pd);
	free(d); free(pd);
	return r;
}

char *db_owner(const char *root, const char *rel)
{
	struct strlist names = { 0 };
	db_list(root, &names);
	char *owner = NULL;
	for (size_t i = 0; i < names.n && !owner; i++) {
		struct pkg p;
		if (db_load(root, names.v[i], &p)) continue;
		for (size_t j = 0; j < p.n; j++)
			if (p.ent[j].type != ENT_DIR && !strcmp(p.ent[j].path, rel)) { owner = xstrdup(names.v[i]); break; }
		pkg_free(&p);
	}
	sl_free(&names);
	return owner;
}
