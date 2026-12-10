/* vx: the Voidix package tool. Shared declarations. */
#ifndef VX_H
#define VX_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define VX_VERSION "0.6"

/* ---- util.c ---- */
_Noreturn void die(const char *fmt, ...);
void warn(const char *fmt, ...);
int sync_fs(const char *dir);
void info(const char *fmt, ...);
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xasprintf(const char *fmt, ...);
int mkdir_p(const char *path, unsigned mode);
int rm_rf(const char *path);
char *read_file(const char *path, size_t *len); /* NUL-terminated, NULL on error */
int write_file(const char *path, const void *data, size_t len, unsigned mode);
int run(char *const argv[]);                     /* fork+exec, returns exit status */
int is_dir(const char *path);
int exists(const char *path);                    /* lstat succeeds */
char *trim(char *s);

/* Growable list of strings. */
struct strlist { char **v; size_t n, cap; };
void sl_add(struct strlist *l, const char *s);
int sl_has(const struct strlist *l, const char *s);
void sl_sort(struct strlist *l);
void sl_free(struct strlist *l);

/* ---- sha256.c (Mbed TLS / PSA) ---- */
#define SHA256_LEN 32
struct sha256 { _Alignas(max_align_t) unsigned char opaque[512]; };   /* holds a psa_hash_operation_t: aligned like one */
void sha256_init(struct sha256 *h);
void sha256_update(struct sha256 *h, const void *data, size_t len);
void sha256_final(struct sha256 *h, unsigned char out[SHA256_LEN]);
int sha256_file(const char *path, unsigned char out[SHA256_LEN]);
void sha256_hex(const unsigned char d[SHA256_LEN], char hex[65]);
int sha256_unhex(const char *hex, unsigned char d[SHA256_LEN]);

/* ---- keyval.c: "key = value" files (recipes, package metadata) ---- */
struct kv { char *key, *val; };
struct kvlist { struct kv *v; size_t n, cap; };
int kv_parse(struct kvlist *l, const char *text, const char *origin);
const char *kv_get(const struct kvlist *l, const char *key);  /* first value */
void kv_all(const struct kvlist *l, const char *key, struct strlist *out);
void kv_add(struct kvlist *l, const char *key, const char *val);
char *kv_format(const struct kvlist *l);
void kv_free(struct kvlist *l);

/* ---- vercmp.c ---- */
int vercmp(const char *a, const char *b);

/* ---- elf.c ---- */
/* Fills needed (DT_NEEDED) and soname (DT_SONAME) for a 64-bit ELF file.
 * Returns 1 if the file is a dynamic ELF, 0 if not ELF / static, -1 error. */
int elf_deps(const char *path, struct strlist *needed, char **soname);
int is_elf(const char *path);

/* ---- pkg.c: the .vx package format ---- */
enum { ENT_FILE = 'f', ENT_DIR = 'd', ENT_LINK = 'l' };
struct entry {
	char type;
	uint32_t mode;
	uint64_t size;
	unsigned char hash[SHA256_LEN];
	char *path;   /* relative, e.g. "usr/bin/vx" */
	char *link;   /* symlink target */
	char *src;    /* writer only: file on disk to read data from */
};
struct pkg {
	struct kvlist meta;
	struct entry *ent;
	size_t n, cap;
};
void pkg_add_entry(struct pkg *p, struct entry e);
int pkg_write(const struct pkg *p, const char *outpath);
/* Reads a package. If extract_root is non-NULL, file data is written to
 * extract_root/<path>.vxnew (verified) and the caller renames it. */
int pkg_read(const char *path, struct pkg *p, const char *extract_root);
void pkg_free(struct pkg *p);

/* ---- db.c: installed-package database inside a root ---- */
char *db_dir(const char *root);
int db_list(const char *root, struct strlist *names);
int db_load(const char *root, const char *name, struct pkg *p);       /* meta + entries */
int db_load_meta(const char *root, const char *name, struct pkg *p);  /* meta only (for vx list) */
int db_store(const char *root, const struct pkg *p);
int db_delete(const char *root, const char *name);
/* Who owns relative path rel? Returns malloc'd package name or NULL. */
char *db_owner(const char *root, const char *rel);

/* ---- install.c ---- */
struct install_opts { const char *root; int nodeps, force; };
int vx_install(const struct install_opts *o, char **files, int nfiles);
int vx_remove(const struct install_opts *o, char **names, int nnames);
int vx_verify(const char *root, char **names, int nnames);

/* ---- gen.c: whole-system generations ---- */
int gen_enabled(const char *root);
char *gen_begin(const char *root, int *base, int *n);
int gen_finish(const char *root, char *stage, int base, int n, int ok);
int gen_list(const char *root);
int gen_use_previous(const char *root);

/* ---- build.c / sandbox.c ---- */
struct build_opts {
	const char *recipe_dir;
	const char *out_dir;      /* where .vx files go */
	const char *cache_dir;    /* downloaded sources */
	const char *work_dir;     /* scratch space */
	const char *repo_dir;     /* packages to assemble the build root from */
	const char *flags_file;   /* device build flags (KEY=VALUE) */
	const char *bootstrap;    /* non-NULL: bootstrap mode, value = cross tools dir */
	int jobs;
};
int vx_build(const struct build_opts *o);

struct sandbox {
	const char *root;         /* new root (already populated) */
	struct strlist ro_binds;  /* "src:dst" pairs, read-only */
	struct strlist rw_binds;  /* "src:dst" pairs, writable */
	char **argv;
	char **envp;
};
int sandbox_run(const struct sandbox *sb);
unsigned sandbox_outside_uid(void);

#endif
