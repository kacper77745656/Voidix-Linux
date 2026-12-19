/* Tests of the files app's file operations (desktop/vapps/fops.c) on real folders under /tmp.
   Build and run: tests/files/run-tests.sh */
#define _GNU_SOURCE
#include "../../desktop/vapps/fops.h"
#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int pass, fail;
#define CHECK(name, cond) do { if (cond) { pass++; printf("PASS  %s\n", name); } else { fail++; printf("FAIL  %s  (line %d, errno %d)\n", name, __LINE__, errno); } } while (0)

static char T[PATH_MAX], H[PATH_MAX], OUT[PATH_MAX];

static void sh(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void sh(const char *fmt, ...)
{
	char cmd[2048];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(cmd, sizeof cmd, fmt, ap);
	va_end(ap);
	if (system(cmd)) fprintf(stderr, "command failed: %s\n", cmd);
}

static char *slurp(const char *path)
{
	static char b[1 << 16];
	FILE *f = fopen(path, "r");
	if (!f) return NULL;
	size_t n = fread(b, 1, sizeof b - 1, f);
	fclose(f);
	b[n] = 0;
	return b;
}

static int exists(const char *p) { struct stat st; return lstat(p, &st) == 0; }
static int isdir(const char *p) { struct stat st; return lstat(p, &st) == 0 && S_ISDIR(st.st_mode); }

static int calls, cancel_after;
static uint64_t last_done;
static int prog(uint64_t done, void *ud)
{
	(void)ud;
	calls++;
	last_done = done;
	return cancel_after && calls >= cancel_after;
}

int main(void)
{
	snprintf(T, sizeof T, "%s/voidix-fops-tests", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	sh("rm -rf '%s'; mkdir -p '%s/home' '%s/outside'", T, T, T);
	snprintf(H, sizeof H, "%s/home", T);
	char outside[PATH_MAX];
	snprintf(outside, sizeof outside, "%s/outside", T);
	snprintf(OUT, sizeof OUT, "%s", outside);
	char p[PATH_MAX], q[PATH_MAX];

	/* ---- the home folder ---- */
	CHECK("prepare_home makes the default folders", fops_prepare_home(H, 20000) == 0);
	snprintf(p, sizeof p, "%s/Documents", H); CHECK("Documents exists", isdir(p));
	snprintf(p, sizeof p, "%s/Gallery", H); CHECK("Gallery exists", isdir(p));
	snprintf(p, sizeof p, "%s/Downloads", H);
	struct stat st;
	CHECK("Downloads is made with the sticky group mode 2775", stat(p, &st) == 0 && (st.st_mode & 07777) == 02775);
	snprintf(p, sizeof p, "%s/Trash/.info", H); CHECK("Trash and its list of origins exist", isdir(p));
	CHECK("prepare_home twice is fine", fops_prepare_home(H, 20000) == 0);

	/* ---- unique names ---- */
	sh("cd '%s/Documents' && touch a.txt b 'c.tar.gz' .hid 'x (2).txt' x.txt", H);
	snprintf(p, sizeof p, "%s/Documents", H);
	char n[300];
	CHECK("a free name stays", fops_unique(p, "free.txt", n, sizeof n) == 0 && !strcmp(n, "free.txt"));
	CHECK("a.txt -> a (2).txt", fops_unique(p, "a.txt", n, sizeof n) == 0 && !strcmp(n, "a (2).txt"));
	CHECK("no extension: b -> b (2)", fops_unique(p, "b", n, sizeof n) == 0 && !strcmp(n, "b (2)"));
	CHECK("c.tar.gz -> c (2).tar.gz", fops_unique(p, "c.tar.gz", n, sizeof n) == 0 && !strcmp(n, "c (2).tar.gz"));
	CHECK(".hid -> .hid (2)", fops_unique(p, ".hid", n, sizeof n) == 0 && !strcmp(n, ".hid (2)"));
	CHECK("x.txt skips the taken x (2).txt -> x (3).txt", fops_unique(p, "x.txt", n, sizeof n) == 0 && !strcmp(n, "x (3).txt"));

	/* ---- listing ---- */
	sh("rm -rf '%s/Documents'/* '%s/Documents'/.hid; mkdir '%s/Documents/Zed' '%s/Documents/alpha'; touch '%s/Documents/file10' '%s/Documents/file2' '%s/Documents/File1' '%s/Documents/.secret'; ln -s '%s' '%s/Documents/linkdir'; ln -s nothing '%s/Documents/broken'; echo hello > '%s/Documents/hello.txt'",
	   H, H, H, H, H, H, H, H, outside, H, H, H);
	struct fentry *v = NULL;
	int cnt = fops_list(p, 0, &v);
	CHECK("list without hidden: 8 entries", cnt == 8);
	CHECK("folders first (alpha, linkdir, Zed), then files in natural order", cnt == 8 && !strcmp(v[0].name, "alpha") && !strcmp(v[1].name, "linkdir") && !strcmp(v[2].name, "Zed") &&
	      !strcmp(v[3].name, "broken") && !strcmp(v[4].name, "File1") && !strcmp(v[5].name, "file2") && !strcmp(v[6].name, "file10") && !strcmp(v[7].name, "hello.txt"));
	CHECK("a link to a folder counts as a folder and is marked as a link", cnt == 8 && v[1].type == FT_DIR && v[1].link);
	CHECK("a broken link is kept, as other", cnt == 8 && v[3].type == FT_OTHER && v[3].link);
	CHECK("size and type of a file", cnt == 8 && v[7].type == FT_FILE && v[7].size == 6 && v[7].mtime > 0);
	free(v);
	cnt = fops_list(p, 1, &v);
	CHECK("list with hidden: 9 entries and .secret is marked hidden", cnt == 9 && ({ int h = 0; for (int i = 0; i < cnt; i++) if (!strcmp(v[i].name, ".secret") && v[i].hidden) h = 1; h; }));
	free(v);
	snprintf(q, sizeof q, "%s/nothing", H);
	CHECK("a folder that does not exist: -1", fops_list(q, 0, &v) == -1 && errno == ENOENT);

	/* ---- copy ---- */
	sh("rm -rf '%s/Documents'/*; mkdir -p '%s/Documents/tree/sub/deep'; echo one > '%s/Documents/tree/one.txt'; head -c 3000000 /dev/urandom > '%s/Documents/tree/sub/big.bin'; echo two > '%s/Documents/tree/sub/deep/two.txt'; chmod 600 '%s/Documents/tree/one.txt'; ln -s one.txt '%s/Documents/tree/link'; mkfifo '%s/Documents/tree/fifo'",
	   H, H, H, H, H, H, H, H);
	snprintf(p, sizeof p, "%s/Documents/tree", H);
	snprintf(q, sizeof q, "%s/Documents/tree copy", H);
	calls = 0; cancel_after = 0;
	CHECK("copy a folder", fops_copy(p, q, prog, NULL) == 0);
	CHECK("the copy has the same content (diff -r, the fifo is skipped)", ({ char c[1200]; snprintf(c, sizeof c, "diff -r --no-dereference '%s' '%s' 2>&1 | grep -v 'fifo' | grep -q . ", p, q); system(c) != 0; }));
	CHECK("progress was reported and ended at the full size", calls >= 2 && last_done >= 3000000);
	snprintf(p, sizeof p, "%s/Documents/tree copy/one.txt", H);
	CHECK("modes are kept (600)", stat(p, &st) == 0 && (st.st_mode & 0777) == 0600);
	snprintf(p, sizeof p, "%s/Documents/tree copy/link", H);
	CHECK("a link is copied as a link", ({ char b[64]; ssize_t r = readlink(p, b, sizeof b - 1); r == 7 && !strncmp(b, "one.txt", 7); }));
	snprintf(p, sizeof p, "%s/Documents/tree copy/fifo", H);
	CHECK("a pipe is skipped", !exists(p));
	snprintf(p, sizeof p, "%s/Documents/tree", H);
	CHECK("copy onto something that exists: refused (EEXIST)", fops_copy(p, q, NULL, NULL) == -1 && errno == EEXIST);
	snprintf(q, sizeof q, "%s/Documents/tree/sub/inside", H);
	CHECK("a folder into itself: refused (EINVAL)", fops_copy(p, q, NULL, NULL) == -1 && errno == EINVAL && !exists(q));
	snprintf(q, sizeof q, "%s/Documents/cancelled", H);
	calls = 0; cancel_after = 2;
	CHECK("cancel: stops with ECANCELED", fops_copy(p, q, prog, NULL) == -1 && errno == ECANCELED);
	CHECK("cancel: no half copy is left", !exists(q));
	cancel_after = 0;
	snprintf(q, sizeof q, "%s/nodir/x", H);
	CHECK("copy to a folder that does not exist: error, nothing left", fops_copy(p, q, NULL, NULL) == -1);
	uint64_t bytes, items;
	CHECK("measure counts bytes and items (folders and files)", fops_measure(p, &bytes, &items) == 0 && bytes >= 3000000 && items == 8);

	/* Importing an external file must never create a setuid executable or
	   a link to an arbitrary local path, even when Files runs as root. */
	snprintf(p, sizeof p, "%s/Documents/tree/one.txt", H);
	snprintf(q, sizeof q, "%s/Documents/imported.txt", H);
	chmod(p, 04755);
	CHECK("external import copies contents and strips special permissions", fops_import(p, q, NULL, NULL) == 0 &&
	      stat(q, &st) == 0 && (st.st_mode & 07777) == 0644 && !strcmp(slurp(q), "one\n"));
	snprintf(p, sizeof p, "%s/Documents/tree", H);
	snprintf(q, sizeof q, "%s/Documents/imported folder", H);
	CHECK("external import rejects a tree containing links or special files", fops_import(p, q, NULL, NULL) == -1 && !exists(q));
	chmod(p, 0755);

	/* ---- share ---- */
	snprintf(q, sizeof q, "%s/Documents/tree copy", H);
	if (geteuid() == 0) {
		CHECK("share: group and g+rw, folders g+rwx", fops_share(q, 20000) == 0 && stat(q, &st) == 0 && st.st_gid == 20000 && (st.st_mode & 0070) == 0070);
		snprintf(p, sizeof p, "%s/Documents/tree copy/one.txt", H);
		CHECK("share: a file gets g+rw", stat(p, &st) == 0 && st.st_gid == 20000 && (st.st_mode & 0060) == 0060);
	}

	/* ---- move ---- */
	snprintf(p, sizeof p, "%s/Documents/tree copy", H);
	snprintf(q, sizeof q, "%s/Gallery/moved", H);
	CHECK("move a folder", fops_move(p, q, NULL, NULL) == 0 && !exists(p) && isdir(q));
	snprintf(p, sizeof p, "%s/Documents/tree", H);
	CHECK("move onto something that exists: refused", fops_move(p, q, NULL, NULL) == -1 && errno == EEXIST && isdir(p));
	snprintf(q, sizeof q, "%s/Documents/tree/sub/x", H);
	CHECK("move a folder into itself: refused", fops_move(p, q, NULL, NULL) == -1 && errno == EINVAL);

	/* ---- remove ---- */
	sh("mkdir -p '%s/keepme'; echo precious > '%s/keepme/file'; mkdir -p '%s/Documents/rm/a/b'; touch '%s/Documents/rm/a/b/c' '%s/Documents/rm/a/d'; ln -s '%s/keepme' '%s/Documents/rm/a/linkout'",
	   outside, outside, H, H, H, outside, H);
	snprintf(p, sizeof p, "%s/Documents/rm", H);
	calls = 0;
	CHECK("remove a tree", fops_remove(p, prog, NULL) == 0 && !exists(p));
	snprintf(q, sizeof q, "%s/keepme/file", outside);
	CHECK("a link out of the tree is removed, not followed (the target is untouched)", exists(q) && !strcmp(slurp(q), "precious\n"));
	CHECK("progress counted the items (7: rm, a, b, c, d, linkout... )", calls >= 1 && last_done == 6);
	CHECK("removing what is not there is fine", fops_remove(p, NULL, NULL) == 0);

	/* ---- protected paths ---- */
	char t[PATH_MAX];
	CHECK("the home folder is protected", fops_protected(H, H) == 1);
	snprintf(t, sizeof t, "%s/", H);
	CHECK("the home folder with a slash is protected", fops_protected(H, t) == 1);
	static const char *dflt[] = { "Documents", "Downloads", "Gallery", "Trash", ".apps" };
	for (int i = 0; i < 5; i++) {
		snprintf(t, sizeof t, "%s/%s", H, dflt[i]);
		char label[100]; snprintf(label, sizeof label, "%s is protected", dflt[i]);
		CHECK(label, fops_protected(H, t) == 1);
	}
	snprintf(t, sizeof t, "%s/Documents/tree", H);
	CHECK("a normal folder is not protected", fops_protected(H, t) == 0);
	CHECK("outside the home folder is protected", fops_protected(H, "/etc/passwd") == 1 && fops_protected(H, outside) == 1);
	snprintf(t, sizeof t, "%s/Documents/../../outside/keepme", H);
	CHECK("a path with .. is protected", fops_protected(H, t) == 1);
	snprintf(p, sizeof p, "%s/escape", H);
	if (symlink(outside, p)) {}
	snprintf(t, sizeof t, "%s/escape/keepme", H);
	CHECK("a path through a link that leads out of the home folder is protected", fops_protected(H, t) == 1);
	snprintf(t, sizeof t, "%s/escape", H);
	CHECK("the link itself (inside the home folder) may be removed", fops_protected(H, t) == 0);
	CHECK("a relative path is protected", fops_protected(H, "Documents/tree") == 1);
	unlink(p);

	/* ---- the Trash ---- */
	sh("echo trashme > '%s/Documents/t.txt'; mkdir '%s/Documents/tf'; echo in > '%s/Documents/tf/in'; mkdir -p '%s/Gallery/Pictures'; echo other > '%s/Gallery/Pictures/t.txt'", H, H, H, H, H);
	snprintf(p, sizeof p, "%s/Documents/t.txt", H);
	CHECK("trash a file", fops_trash(H, p) == 0 && !exists(p));
	snprintf(q, sizeof q, "%s/Trash/t.txt", H);
	CHECK("it is in the Trash", !strcmp(slurp(q), "trashme\n"));
	snprintf(q, sizeof q, "%s/Trash/.info/t.txt.info", H);
	char *info = slurp(q);
	CHECK("the origin is recorded", info && strstr(info, "path=") && strstr(info, "/Documents/t.txt\n") && strstr(info, "date="));
	snprintf(p, sizeof p, "%s/Gallery/Pictures/t.txt", H);
	CHECK("trash a file with a taken name: kept under another name", fops_trash(H, p) == 0);
	snprintf(q, sizeof q, "%s/Trash/t (2).txt", H);
	CHECK("... t (2).txt", !strcmp(slurp(q), "other\n"));
	snprintf(p, sizeof p, "%s/Documents/tf", H);
	CHECK("trash a folder", fops_trash(H, p) == 0 && !exists(p));
	snprintf(p, sizeof p, "%s/Trash/t.txt", H);
	CHECK("things already in the Trash cannot be trashed again (EPERM)", fops_trash(H, p) == -1 && errno == EPERM);
	snprintf(p, sizeof p, "%s/Documents", H);
	CHECK("a default folder cannot be trashed (EPERM)", fops_trash(H, p) == -1 && errno == EPERM);
	CHECK("outside the home folder cannot be trashed (EPERM)", fops_trash(H, "/etc/hostname") == -1 && errno == EPERM);
	struct ftrash *tv = NULL;
	int tc = fops_trash_list(H, &tv);
	CHECK("trash list: 3 items, no .info entry", tc == 3);
	CHECK("trash list: items know where they came from", tc == 3 && ({ int ok = 0; for (int i = 0; i < tc; i++) if (!strcmp(tv[i].name, "tf") && strstr(tv[i].from, "/Documents/tf") && tv[i].type == FT_DIR) ok = 1; ok; }));
	free(tv);
	/* restore: original place taken, and original folder gone */
	sh("echo new > '%s/Documents/t.txt'", H);
	char where[PATH_MAX];
	CHECK("restore into a place where the name is taken: renamed", fops_restore(H, "t.txt", where, sizeof where) == 0 && strstr(where, "Documents/t (2).txt"));
	CHECK("restored content is right and the old file is untouched", ({ snprintf(p, sizeof p, "%s/Documents/t (2).txt", H); !strcmp(slurp(p), "trashme\n"); }) &&
	      ({ snprintf(p, sizeof p, "%s/Documents/t.txt", H); !strcmp(slurp(p), "new\n"); }));
	snprintf(p, sizeof p, "%s/Trash/.info/t.txt.info", H);
	CHECK("restored: its origin note is gone", !exists(p));
	sh("rm -rf '%s/Gallery/Pictures'", H);
	CHECK("restore when the original folder is gone: the folder is made again and the file goes back under its own name", fops_restore(H, "t (2).txt", where, sizeof where) == 0 && strstr(where, "Gallery/Pictures/t.txt") && !strcmp(slurp(where), "other\n"));
	CHECK("restore a name that is not there: error", fops_restore(H, "nope", NULL, 0) == -1);
	CHECK("restore refuses odd names", fops_restore(H, "../x", NULL, 0) == -1 && fops_restore(H, ".info", NULL, 0) == -1);
	CHECK("restore a folder", fops_restore(H, "tf", where, sizeof where) == 0 && isdir(where));
	CHECK("empty the Trash", ({ fops_trash(H, where); fops_empty_trash(H, NULL, NULL) == 0; }));
	tc = fops_trash_list(H, &tv);
	CHECK("the Trash is empty and its folders stay", tc == 0 && ({ snprintf(p, sizeof p, "%s/Trash/.info", H); isdir(p); }));
	free(tv);
	snprintf(p, sizeof p, "%s/Trash/.info", H);
	CHECK("the list of origins is emptied too", ({ int c = 0; struct fentry *e; int k = fops_list(p, 1, &e); c = k; free(e); c == 0; }));

	/* ---- search ---- */
	sh("rm -rf '%s'/*; mkdir -p '%s/Documents/Reports/2024' '%s/Documents/.hidden/deep' '%s/Gallery'; touch '%s/Documents/Reports/Budget.txt' '%s/Documents/Reports/2024/budget-final.ods' '%s/Documents/notes.txt' '%s/Documents/.hidden/deep/BUDGET-secret' '%s/Documents/.budget-dot'; ln -s '%s' '%s/Documents/linkout'; mkdir -p '%s/outside/budget-dir'",
	   H, H, H, H, H, H, H, H, H, outside, H, T);
	struct fsearch *s = fsearch_start(H, "budget", 0);
	while (fsearch_step(s, 5)) {}
	int nh;
	const struct fhit *h = fsearch_hits(s, &nh);
	CHECK("search finds names containing the text, ignoring case, in sub folders (2 hits)", nh == 2);
	CHECK("... paths are relative to the search folder", nh == 2 && ({ int a = 0, b = 0; for (int i = 0; i < nh; i++) { if (!strcmp(fsearch_path(s, &h[i]), "Documents/Reports/Budget.txt")) a = 1; if (!strcmp(fsearch_path(s, &h[i]), "Documents/Reports/2024/budget-final.ods")) b = 1; } a && b; }));
	CHECK("... a link to a folder outside is not followed", nh == 2);
	fsearch_free(s);
	s = fsearch_start(H, "budget", 1);
	while (fsearch_step(s, 5)) {}
	h = fsearch_hits(s, &nh);
	CHECK("with hidden shown: 4 hits (also inside .hidden and the hidden file)", nh == 4);
	fsearch_free(s);
	s = fsearch_start(H, "reports", 0);
	while (fsearch_step(s, 1)) {}
	h = fsearch_hits(s, &nh);
	CHECK("a folder name matches too and says it is a folder", nh == 1 && h[0].type == FT_DIR);
	fsearch_free(s);
	s = fsearch_start(H, "nomatchatall", 0);
	CHECK("no match: done at once, no hits", fsearch_step(s, 100) == 0 && ({ int k; fsearch_hits(s, &k); k == 0; }));
	fsearch_free(s);
	sh("mkdir -p '%s/Gallery/many'; cd '%s/Gallery/many' && seq 1 1200 | sed 's/^/pic-/' | xargs touch", H, H);
	s = fsearch_start(H, "pic-", 0);
	while (fsearch_step(s, 5)) {}
	fsearch_hits(s, &nh);
	CHECK("the limit: 1000 hits and the search says it stopped early", nh == 1000 && fsearch_truncated(s));
	fsearch_free(s);
	s = fsearch_start("/nonexistent/folder", "x", 0);
	CHECK("a folder that cannot be opened: search ends at once", s && fsearch_step(s, 10) == 0);
	fsearch_free(s);

	/* a 1 ms budget still gets there, in steps */
	s = fsearch_start(H, "pic-1", 0);
	int steps = 0;
	while (fsearch_step(s, 0)) steps++;
	fsearch_hits(s, &nh);
	CHECK("zero-millisecond steps still finish (many small steps) with the right count (pic-1, pic-10..19, pic-100..199, pic-1000..1200 = 1+10+100+201)", steps > 10 && nh == 1 + 10 + 100 + 201);
	fsearch_free(s);

	printf("\nRESULT SUMMARY pass=%d fail=%d\n", pass, fail);
	sh("rm -rf '%s'", T);
	return fail != 0;
}
