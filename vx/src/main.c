/* vx: the Voidix package tool. Command-line front end. */
#define _GNU_SOURCE
#include "vx.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(void)
{
	fputs(
	"vx " VX_VERSION " - the Voidix package tool\n"
	"\n"
	"usage: vx [--root DIR] COMMAND [ARGS]\n"
	"\n"
	"  build RECIPE_DIR [options]   build a package from a recipe\n"
	"      --out DIR        where to put the .vx file      (default: .)\n"
	"      --cache DIR      downloaded sources             (default: /var/cache/vx/sources)\n"
	"      --work DIR       scratch space                  (default: /var/tmp/vx)\n"
	"      --repo DIR[:DIR] packages for the build root, earlier folders win (default: --out)\n"
	"      --flags FILE     device build flags (CFLAGS...)\n"
	"      --bootstrap DIR  bootstrap mode: build machine tools + cross toolchain in DIR\n"
	"      --jobs N         parallel jobs                  (default: number of CPUs)\n"
	"  install [--nodeps] [--force] FILE.vx...   install or upgrade packages\n"
	"  remove [--nodeps] NAME...                 remove packages\n"
	"  list                                      list installed packages\n"
	"  info NAME|FILE.vx                         show package details\n"
	"  contents NAME|FILE.vx                     list a package's files\n"
	"  owns PATH                                 which package owns a file\n"
	"  verify [NAME...]                          check installed files against their checksums\n"
	"  vercmp A B                                compare two versions\n"
	"  gen [list]                                show the system versions (generations)\n"
	"  gen previous                              start the previous version from the next restart\n"
	"\n"
	"--root DIR works on the system in DIR instead of /.\n"
	"On an installed system, install and remove prepare a new system version\n"
	"(generation) that is used from the next restart.\n", stdout);
}

static int load_any(const char *root, const char *what, struct pkg *p)
{
	size_t l = strlen(what);
	if (l > 3 && !strcmp(what + l - 3, ".vx")) return pkg_read(what, p, NULL);
	return db_load(root, what, p);
}

static void print_info(const struct pkg *p)
{
	for (size_t i = 0; i < p->meta.n; i++) printf("%-15s %s\n", p->meta.v[i].key, p->meta.v[i].val);
	printf("%-15s %zu\n", "entries", p->n);
}

int main(int argc, char **argv)
{
	const char *root = "/";
	int i = 1;
	for (; i < argc && argv[i][0] == '-'; i++) {
		if (!strcmp(argv[i], "--root") && i + 1 < argc) root = argv[++i];
		else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { usage(); return 0; }
		else if (!strcmp(argv[i], "--version")) { puts("vx " VX_VERSION); return 0; }
		else die("unknown option %s (try vx --help)", argv[i]);
	}
	if (i >= argc) { usage(); return 1; }
	const char *cmd = argv[i++];
	/* "/" as root: strip the trailing slash so paths join cleanly. */
	char *r = xstrdup(root);
	while (strlen(r) > 1 && r[strlen(r) - 1] == '/') r[strlen(r) - 1] = 0;
	if (!strcmp(r, "/")) r[0] = 0;
	root = r;

	if (!strcmp(cmd, "build")) {
		struct build_opts o = { 0 };
		o.out_dir = "."; o.cache_dir = "/var/cache/vx/sources"; o.work_dir = "/var/tmp/vx";
		o.jobs = (int)sysconf(_SC_NPROCESSORS_ONLN);
		for (; i < argc; i++) {
			const char *a = argv[i];
			const char *v = i + 1 < argc ? argv[i + 1] : NULL;
			if (!strcmp(a, "--out") && v) { o.out_dir = v; i++; }
			else if (!strcmp(a, "--cache") && v) { o.cache_dir = v; i++; }
			else if (!strcmp(a, "--work") && v) { o.work_dir = v; i++; }
			else if (!strcmp(a, "--repo") && v) { o.repo_dir = v; i++; }
			else if (!strcmp(a, "--flags") && v) { o.flags_file = v; i++; }
			else if (!strcmp(a, "--bootstrap") && v) { o.bootstrap = v; i++; }
			else if (!strcmp(a, "--jobs") && v) { o.jobs = atoi(v); i++; }
			else if (a[0] == '-') die("unknown build option %s", a);
			else if (!o.recipe_dir) o.recipe_dir = a;
			else die("only one recipe at a time");
		}
		if (!o.recipe_dir) die("vx build needs a recipe folder");
		if (!o.repo_dir) o.repo_dir = o.out_dir;
		/* Absolute paths: the sandbox binds them. --repo may list several
		 * folders separated by ':' (earlier ones win). */
		char *repos = xstrdup(o.repo_dir), *save = NULL, *joined = xstrdup("");
		for (char *r = strtok_r(repos, ":", &save); r; r = strtok_r(NULL, ":", &save)) {
			mkdir_p(r, 0755);
			char *a = realpath(r, NULL);
			if (!a) die("bad path %s", r);
			char *j = xasprintf("%s%s%s", joined, *joined ? ":" : "", a);
			free(joined); free(a);
			joined = j;
		}
		free(repos);
		o.repo_dir = joined;
		char *abs[3];
		const char **fields[3] = { &o.out_dir, &o.cache_dir, &o.work_dir };
		for (int k = 0; k < 3; k++) {
			mkdir_p(*fields[k], 0755);
			abs[k] = realpath(*fields[k], NULL);
			if (!abs[k]) die("bad path %s", *fields[k]);
			*fields[k] = abs[k];
		}
		return vx_build(&o);
	}
	if (!strcmp(cmd, "install") || !strcmp(cmd, "remove")) {
		struct install_opts o = { root, 0, 0 };
		char **list = xmalloc(argc * sizeof *list);
		int n = 0;
		for (; i < argc; i++) {
			if (!strcmp(argv[i], "--nodeps")) o.nodeps = 1;
			else if (!strcmp(argv[i], "--force")) o.force = 1;
			else list[n++] = argv[i];
		}
		if (!n) die("%s what?", cmd);
		if (!gen_enabled(root)) return cmd[0] == 'i' ? vx_install(&o, list, n) : vx_remove(&o, list, n);
		/* Installed system: build a new generation for the next restart. */
		int base, gen;
		char *stage = gen_begin(root, &base, &gen);
		o.root = stage;
		int rc = cmd[0] == 'i' ? vx_install(&o, list, n) : vx_remove(&o, list, n);
		return gen_finish(root, stage, base, gen, rc == 0);
	}
	if (!strcmp(cmd, "list")) {
		struct strlist names = { 0 };
		db_list(root, &names);
		for (size_t k = 0; k < names.n; k++) {
			struct pkg p;
			if (db_load_meta(root, names.v[k], &p)) continue;
			printf("%-24s %s-%s\n", names.v[k], kv_get(&p.meta, "version"), kv_get(&p.meta, "release"));
			pkg_free(&p);
		}
		return 0;
	}
	if (!strcmp(cmd, "info") || !strcmp(cmd, "contents")) {
		if (i >= argc) die("%s what?", cmd);
		struct pkg p;
		if (load_any(root, argv[i], &p)) die("%s: not found", argv[i]);
		if (cmd[0] == 'i') print_info(&p);
		else for (size_t k = 0; k < p.n; k++) {
			struct entry *e = &p.ent[k];
			if (e->type == ENT_LINK) printf("/%s -> %s\n", e->path, e->link);
			else printf("/%s%s\n", e->path, e->type == ENT_DIR ? "/" : "");
		}
		pkg_free(&p);
		return 0;
	}
	if (!strcmp(cmd, "owns")) {
		if (i >= argc) die("owns what?");
		const char *path = argv[i];
		while (*path == '/') path++;
		char *o = db_owner(root, path);
		if (!o) { printf("/%s is not owned by any package\n", path); return 1; }
		printf("/%s is owned by %s\n", path, o);
		free(o);
		return 0;
	}
	if (!strcmp(cmd, "gen")) {
		const char *sub = i < argc ? argv[i] : "list";
		if (!gen_enabled(root)) die("this system has no generations (/var/lib/vx/generations)");
		if (!strcmp(sub, "list")) return gen_list(root);
		if (!strcmp(sub, "previous")) return gen_use_previous(root);
		die("vx gen list | vx gen previous");
	}
	if (!strcmp(cmd, "verify")) return vx_verify(root, argv + i, argc - i);
	if (!strcmp(cmd, "vercmp")) {
		if (argc - i != 2) die("vercmp needs two versions");
		int c = vercmp(argv[i], argv[i + 1]);
		printf("%s\n", c < 0 ? "older" : c > 0 ? "newer" : "same");
		return 0;
	}
	die("unknown command %s (try vx --help)", cmd);
}
