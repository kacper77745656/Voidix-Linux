/* The work of the Apps app: installing, updating, removing (see store_core.h). `vstore` with a command, as root:
 *
 *   vstore list                    all apps and what is installed
 *   vstore install ID [--close]    download and install it, or a newer version (--close: end it first if it is open)
 *   vstore remove ID [--data]      delete it (--data: and what it keeps in ~/.apps/ID, or its folder in the home folder)
 *   vstore cancel ID               stop the work on it
 *   vstore fit [--list]            the apps that lack the drivers for a graphics card of this computer get them (--list: only their names)
 *   vstore check                   fetch the newest catalogue and look for newer versions
 *   vstore adopt ID                bring an app that is a system package into /var/apps (its package can then go)
 *   vstore catalog FILE.tar.gz     use this catalogue        (kits; also --from DIR before a command: Voidix's downloads are there,
 *                                  and an app may be installed that is still in a system package)
 *
 * What an app's maker sends is never touched as root before it is in its place: curl, the checksum programs, tar and the recipe's
 * script run as the user STORE_UID in namespaces of their own, where they see /usr, the downloads, the recipe and the new folder,
 * and only curl has the internet. Then root goes through the new folder without following links (only files, folders and links
 * stay; everything belongs to root, nothing is setuid) and puts it in place with a rename.
 *
 * Each app's work runs in the control group /sys/fs/cgroup/store/ID, so it does not end with the window that asked for it, and
 * writes how far it is into /run/vstore/ID. Nothing stays running when it is done. */
#define _GNU_SOURCE
#include "store_core.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STORE_UID 19997                 /* the numbers from 19998 on: core/vinit/vinit.h */
#define WORK SC_APPS "/.work"

static char job[64];                    /* the app this is about; "" before there is one */
static char now_doing[40];
static long long now_done, now_total;
static long long now_most;              /* fetch: no file gets larger than this (0: no limit) */
static int moving;                      /* adopt: what the user decided about the app (internet) stays as it is */
static const char *from_dir;            /* --from DIR: Voidix's own downloads are here, not on the internet */

/* ---- telling how far it is ---------------------------------------------------------------------------------------------- */

static long long ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void tell(int force)
{
	static long long last;
	if (!job[0] || (!force && ms() - last < 250)) return;
	last = ms();
	char b[200];
	snprintf(b, sizeof b, "%s\t%lld\t%lld\t%d\n", now_doing, now_done, now_total > now_done ? now_total : now_done, (int)getpid());
	sc_write(sc_path(SC_RUN "/%s", job), b, 0644);
}

static void doing(const char *what, long long total)
{
	snprintf(now_doing, sizeof now_doing, "%s", what);
	now_done = 0;
	now_total = total;
	tell(1);
	if (job[0]) { printf("%s: %s\n", job, what); fflush(stdout); }
}

static void rm_tree(const char *path);

static void die(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
static void die(const char *fmt, ...)
{
	char b[240], f[260];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	fprintf(stderr, "vstore: %s%s%s\n", job, job[0] ? ": " : "", b);
	if (job[0]) {
		snprintf(f, sizeof f, "!%s\n", b);
		sc_write(sc_path(SC_RUN "/%s", job), f, 0644);
		rm_tree(sc_path(WORK "/%s/dest", job));      /* (the downloads stay: trying again goes on where it stopped) */
	}
	exit(1);
}

/* ---- folders ------------------------------------------------------------------------------------------------------------- */

static void mkdirs(const char *path, unsigned mode)
{
	char t[700];
	snprintf(t, sizeof t, "%s", path);
	for (char *p = t + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(t, 0755); *p = '/'; }
	mkdir(t, mode);
}

static int rm_at(int dir, const char *name)
{
	if (!unlinkat(dir, name, 0) || errno == ENOENT) return 0;
	int fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return -1;
	DIR *d = fdopendir(fd);
	if (!d) { close(fd); return -1; }
	struct dirent *e;
	int bad = 0;
	while ((e = readdir(d))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && rm_at(fd, e->d_name)) bad = 1;
	closedir(d);
	return unlinkat(dir, name, AT_REMOVEDIR) || bad ? -1 : 0;
}

/* Deletes a folder with everything in it. Links are deleted, never followed; a folder with something mounted in it is refused. */
static int mounted_in(const char *path)
{
	FILE *f = fopen("/proc/self/mountinfo", "re");
	char line[2000], at[1000], real[4096];
	int yes = 0;
	size_t n;
	if (!realpath(path, real)) return 0;
	n = strlen(real);
	while (f && !yes && fgets(line, sizeof line, f))
		if (sscanf(line, "%*s %*s %*s %*s %999s", at) == 1) yes = !strncmp(at, real, n) && (at[n] == '/' || !at[n]);
	if (f) fclose(f);
	return yes;
}

static void rm_tree(const char *path)
{
	struct stat st;
	if (lstat(path, &st)) return;
	if (S_ISDIR(st.st_mode) && mounted_in(path)) { fprintf(stderr, "vstore: something is mounted in %s: not deleted\n", path); return; }
	if (rm_at(AT_FDCWD, path)) fprintf(stderr, "vstore: %s could not be deleted completely: %s\n", path, strerror(errno));
}

/* A new folder from outside becomes a clean one: only folders, files and links, all root's, nobody else may write, nothing
   setuid. Returns the bytes it takes on the disk. */
static long long clean_at(int dir, const char *name, int depth)
{
	struct stat st;
	if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW)) return 0;
	if (S_ISLNK(st.st_mode)) { (void)!fchownat(dir, name, 0, 0, AT_SYMLINK_NOFOLLOW); return 0; }
	if (S_ISREG(st.st_mode)) {
		int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
		if (fd < 0 || fchown(fd, 0, 0) || fchmod(fd, st.st_mode & 0111 ? 0755 : 0644)) die("cannot take over the file %s: %s", name, strerror(errno));
		close(fd);
		return st.st_blocks * 512LL;
	}
	if (!S_ISDIR(st.st_mode)) { unlinkat(dir, name, 0); return 0; }
	if (depth > 60) die("its folders are too deep");
	int fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 || fchown(fd, 0, 0) || fchmod(fd, 0755)) die("cannot take over the folder %s: %s", name, strerror(errno));
	DIR *d = fdopendir(fd);
	struct dirent *e;
	long long sum = st.st_blocks * 512LL;
	while (d && (e = readdir(d))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) sum += clean_at(fd, e->d_name, depth + 1);
	if (d) closedir(d);
	return sum;
}

/* ---- the sandbox for work on what comes from outside --------------------------------------------------------------------- */

struct box { int net; const char *src; int src_rw; const char *dest, *recipe, *uses, *gpu; int out; };

static void need(int bad, const char *what) { if (bad) { fprintf(stderr, "vstore: sandbox: %s: %s\n", what, strerror(errno)); _exit(125); } }

static void bind_in(const char *R, const char *from, const char *to, int rw, unsigned long flags)
{
	char d[300];
	struct stat st;
	snprintf(d, sizeof d, "%s%s", R, to);
	need(stat(from, &st), from);
	if (S_ISDIR(st.st_mode)) mkdir(d, 0755);
	else { int fd = open(d, O_WRONLY | O_CREAT | O_CLOEXEC, 0644); if (fd >= 0) close(fd); }
	need(mount(from, d, NULL, MS_BIND, NULL), to);
	if (S_ISDIR(st.st_mode)) need(mount(NULL, d, NULL, MS_BIND | MS_REMOUNT | MS_NOSUID | flags | (rw ? 0 : MS_RDONLY), NULL), to);
}

static void box_inside(const struct box *b, char *const argv[]) __attribute__((noreturn));
static void box_inside(const struct box *b, char *const argv[])
{
	const char *R = SC_RUN "/.root";
	char d[300], l[300];
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	need(mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL), "private mounts");
	mkdirs(R, 0755);
	need(mount("vstore", R, "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755,size=1m"), "new root");
	static const char *dirs[] = { "etc", "dev", "proc", "tmp", ".old" };
	for (size_t i = 0; i < 5; i++) { snprintf(d, sizeof d, "%s/%s", R, dirs[i]); mkdir(d, 0755); }
	bind_in(R, "/usr", "/usr", 0, MS_NODEV);
	static const char *links[] = { "bin", "sbin", "lib", "lib64" };
	for (size_t i = 0; i < 4; i++) {
		snprintf(d, sizeof d, "/%s", links[i]);
		ssize_t n = readlink(d, l, sizeof l - 1);
		if (n <= 0) continue;
		l[n] = 0;
		snprintf(d, sizeof d, "%s/%s", R, links[i]);
		(void)!symlink(l, d);
	}
	snprintf(d, sizeof d, "%s/etc/passwd", R);
	sc_write(d, "root:x:0:0::/:/usr/bin/false\nstore:x:19997:19997::/tmp:/usr/bin/false\n", 0644);
	static const char *etc[] = { "resolv.conf", "nsswitch.conf", "hosts", "ld.so.cache" };
	for (size_t i = 0; i < 4; i++) {
		snprintf(l, sizeof l, "/etc/%s", etc[i]);
		snprintf(d, sizeof d, "/etc/%s", etc[i]);
		if (!access(l, R_OK)) bind_in(R, l, d, 0, 0);
	}
	static const char *dev[] = { "/dev/null", "/dev/zero", "/dev/urandom", "/dev/random" };
	for (size_t i = 0; i < 4; i++) bind_in(R, dev[i], dev[i], 1, 0);
	snprintf(d, sizeof d, "%s/dev/fd", R);
	(void)!symlink("/proc/self/fd", d);
	snprintf(d, sizeof d, "%s/tmp", R);
	need(mount("tmp", d, "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777,size=25%"), "tmp");
	if (b->src) bind_in(R, b->src, "/src", b->src_rw, MS_NODEV);
	if (b->recipe) bind_in(R, b->recipe, "/recipe", 0, MS_NODEV);
	if (b->dest) bind_in(R, b->dest, "/dest", 1, MS_NODEV);
	if (b->uses && !access(b->uses, F_OK)) bind_in(R, b->uses, "/uses", 0, MS_NODEV);
	need(chdir(R), "new root");
	need((int)syscall(SYS_pivot_root, ".", ".old"), "new root");
	need(chroot(".") || chdir("/"), "new root");
	need(umount2("/.old", MNT_DETACH), "old root");
	need(mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL), "proc");
	need(mount(NULL, "/", NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOSUID | MS_NODEV, NULL), "read-only root");
	setsid();
	need(setgroups(0, NULL) || setgid(STORE_UID) || setuid(STORE_UID) || !setuid(0), "own user");
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	umask(022);
	if (b->dest) (void)!chdir("/dest");
	char gpu[60];
	snprintf(gpu, sizeof gpu, "GPU=%s", b->gpu ? b->gpu : "");
	char *env[] = { gpu, "PATH=/usr/bin", "HOME=/tmp", "LANG=C.UTF-8", "SRC=/src", "DEST=/dest", "HERE=/recipe", "CC=gcc", "CFLAGS=-O2", "LDFLAGS=",
	                "SSL_CERT_FILE=/usr/lib/ssl/cert.pem", NULL };
	execve(argv[0], argv, env);
	need(1, argv[0]);
	_exit(127);
}

/* Starts argv in the sandbox; its output goes to b->out (-1: to the app's log). Returns the process to wait for. */
static pid_t box_start(const struct box *b, char *const argv[])
{
	fflush(NULL);
	pid_t p = fork();
	if (p < 0) die("no more processes: %s", strerror(errno));
	if (p) return p;
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	int nul = open("/dev/null", O_RDONLY | O_CLOEXEC);
	int log = open(sc_path(SC_RUN "/%s.log", job[0] ? job : ".check"), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	dup2(nul, 0);
	dup2(b->out >= 0 ? b->out : log >= 0 ? log : nul, 1);
	dup2(log >= 0 ? log : nul, 2);
	need(unshare(CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWIPC | CLONE_NEWUTS | (b->net ? 0 : CLONE_NEWNET)), "namespaces");
	pid_t in = fork();
	need(in < 0, "process");
	if (!in) {
		syscall(SYS_close_range, 3u, ~0u, 0u);
		box_inside(b, argv);
	}
	close(1);                                       /* the reader sees the end when the program itself ends */
	int st;
	while (waitpid(in, &st, 0) < 0 && errno == EINTR) {}
	_exit(WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st));
}

static int box_wait(pid_t p)
{
	int st;
	while (waitpid(p, &st, 0) < 0) if (errno != EINTR) return -1;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

/* Its output as text (at most `cap` - 1 bytes of it). */
static int box_text(struct box *b, char *const argv[], char *out, size_t cap)
{
	int fd[2];
	if (pipe2(fd, O_CLOEXEC)) die("no pipe: %s", strerror(errno));
	b->out = fd[1];
	pid_t p = box_start(b, argv);
	close(fd[1]);
	size_t n = 0;
	ssize_t r;
	char spare[512];
	while ((r = read(fd[0], n + 1 < cap ? out + n : spare, n + 1 < cap ? cap - 1 - n : sizeof spare)) > 0) if (n + 1 < cap) n += (size_t)r;
	out[n] = 0;
	close(fd[0]);
	return box_wait(p);
}

/* ---- downloading ---------------------------------------------------------------------------------------------------------- */

static int plain_name(const char *s)
{
	size_t n = strlen(s);
	if (!n || n > 150 || s[0] == '.' || s[0] == '-') return 0;
	for (size_t i = 0; i < n; i++) if (!(isalnum((unsigned char)s[i]) || strchr("._+-", s[i]))) return 0;
	return 1;
}

/* curl writes to a pipe and this process into the file, so that nothing from outside gets a folder to write in while it has the
   internet. A file that is partly there is continued. Returns curl's exit code. */
static int fetch(const char *url, const char *file)
{
	struct stat st;
	int fd = open(file, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644), p[2];
	if (fd < 0 || fstat(fd, &st)) die("cannot write %s: %s", file, strerror(errno));
	if (pipe2(p, O_CLOEXEC)) die("no pipe: %s", strerror(errno));
	(void)fcntl(p[0], F_SETPIPE_SZ, 1 << 20);
	char at[32];
	snprintf(at, sizeof at, "%lld", (long long)st.st_size);
	const char *only = getenv("VSTORE_BASE") || getenv("VUPDATE_BASE") ? "=https,http,file" : "=https";      /* (the tests have a server of their own) */
	char *argv[] = { "/usr/bin/curl", "-fsSL", "--proto", (char *)only, "--proto-redir", (char *)only, "--retry", "3", "--connect-timeout", "30",
	                 "--speed-limit", "1000", "--speed-time", "60", "-C", at, "--", (char *)url, NULL };
	struct box b = { .net = 1, .out = p[1] };
	pid_t pid = box_start(&b, argv);
	close(p[1]);
	lseek(fd, 0, SEEK_END);
	now_done += st.st_size;
	static char buf[1 << 18];
	ssize_t r;
	long long got = 0;
	while ((r = read(p[0], buf, sizeof buf)) > 0) {
		if (now_most && st.st_size + (got += r) > now_most) { kill(pid, SIGKILL); break; }
		for (ssize_t w = 0, k; w < r; w += k) if ((k = write(fd, buf + w, (size_t)(r - w))) <= 0) die("the disk is full, or cannot be written: %s", strerror(errno));
		now_done += r;
		tell(0);
	}
	close(p[0]);
	close(fd);
	return box_wait(pid);
}

static void voidix_url(char *out, size_t cap, const char *path, int here)
{
	const char *base = getenv("VSTORE_BASE") ? getenv("VSTORE_BASE") : STORE_BASE, *file = strncmp(path, "apps/", 5) ? path : path + 5;
	const char *mine = sc_path("/usr/share/voidix/store/%s", file);       /* the versions that came with this system (package voidix-apps) */
	if (from_dir) snprintf(out, cap, "file://%s/%s", from_dir, file);
	else if (here && !access(mine, R_OK)) snprintf(out, cap, "file://%s", mine);
	else snprintf(out, cap, "%s%s", base, path);
}

static int copy_plain(const char *from, const char *to)
{
	int in = open(from, O_RDONLY | O_CLOEXEC), out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
	static char buf[1 << 16];
	ssize_t n = -1;
	while (in >= 0 && out >= 0 && (n = read(in, buf, sizeof buf)) > 0) if (write(out, buf, (size_t)n) != n) { n = -1; break; }
	if (in >= 0) close(in);
	if (out >= 0 && close(out)) n = -1;
	return n ? -1 : 0;
}

/* One source line: "URL CHECKSUM [NAME [BYTES]]". The file is in SRC afterwards, and it is the right one. */
static void source(const char *line, const char *src)
{
	char url[1200], full[1400], sum[150] = "-", name[160] = "", file[800], got[400] = "", in[200];
	long long size = 0;
	if (sscanf(line, "%1199s %149s %159s %lld", url, sum, name, &size) < 1) return;
	const char *last = strrchr(url, '/') ? strrchr(url, '/') + 1 : !strncmp(url, "voidix:", 7) ? url + 7 : url;
	if (!name[0]) snprintf(name, sizeof name, "%.150s", last);
	if (!plain_name(name)) die("a download has the name \"%.60s\", which is not allowed", name);
	int ours = !strncmp(url, "voidix:", 7);
	snprintf(full, sizeof full, "%s", url);
	snprintf(file, sizeof file, "%s/%s", src, name);
	int md5 = !strncmp(sum, "md5:", 4), big = !strncmp(sum, "sha512:", 7), check = strcmp(sum, "-") != 0;
	const char *want = md5 ? sum + 4 : big ? sum + 7 : sum;
	if (check && strlen(want) != (md5 ? 32u : big ? 128u : 64u)) die("the checksum of %s in the catalogue is damaged", name);
	if (!check) unlink(file);                       /* nothing to know an old piece by */
	long long before = now_done;
	for (int again = 0; ; again++) {
		int c = 0;
		now_done = before;
		if (ours) voidix_url(full, sizeof full, url + 7, !again);
		if (ours && !strncmp(full, "file:///", 8)) {
			if (copy_plain(full + 7, file)) die("%s is not there", full + 7);
		} else if (!(size && check && !access(file, F_OK) && ({ struct stat st; !stat(file, &st) && st.st_size == size; }))) c = fetch(full, file);
		if (c == 33 || c == 22 || c == 36) {     /* it cannot be continued there, or was complete already: check it, else from the start */
			if (!check || again) die("%s cannot be downloaded (the server refused it)", name);
		} else if (c) {
			die(c == 6 || c == 7 || c == 28 || c == 56 || c == 18 ? "No connection to the internet, or it was lost. Try again: it goes on where it stopped (%s, %d)"
			                                                      : "%s cannot be downloaded (curl: %d)", name, c);
		}
		if (!check) return;
		snprintf(in, sizeof in, "/src/%s", name);
		char *argv[] = { md5 ? "/usr/bin/md5sum" : big ? "/usr/bin/sha512sum" : "/usr/bin/sha256sum", in, NULL };
		struct box b = { .src = src };
		if (box_text(&b, argv, got, sizeof got)) die("%s cannot be checked", name);
		if (!strncasecmp(got, want, strlen(want)) && got[strlen(want)] == ' ') return;
		unlink(file);
		if (again || from_dir) die("%s is not the file it should be (its checksum is wrong). Nothing was installed", name);
	}
}

/* ---- the parts of installing -------------------------------------------------------------------------------------------- */

static void copy_tree(const char *from, const char *to)
{
	mkdirs(to, 0755);
	DIR *d = opendir(from);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char a[700], b[700];
		struct stat st;
		if (e->d_name[0] == '.') continue;
		if (snprintf(a, sizeof a, "%s/%s", from, e->d_name) >= (int)sizeof a || snprintf(b, sizeof b, "%s/%s", to, e->d_name) >= (int)sizeof b) continue;
		if (lstat(a, &st)) continue;
		if (S_ISDIR(st.st_mode)) copy_tree(a, b);
		else if (S_ISREG(st.st_mode)) { if (copy_plain(a, b)) die("cannot copy %s: %s", a, strerror(errno)); chmod(b, st.st_mode & 0111 ? 0755 : 0644); }
	}
	if (d) closedir(d);
}

static void end_app(const char *id, const struct sc_app *a)
{
	if (SC(a, PLACE)[0]) {                          /* it has its own way of ending everything (~/Unity/start stop) */
		char s[600];
		snprintf(s, sizeof s, "%s/%s/start", sc_path("%s", sc_home()), SC(a, PLACE));
		if (!access(s, X_OK)) {
			fflush(NULL);
			pid_t p = fork();
			if (!p) { execl(s, s, "stop", (char *)NULL); _exit(127); }
			if (p > 0) waitpid(p, NULL, 0);
		}
	}
	const char *g = sc_path("/sys/fs/cgroup/apps/%s/cgroup.kill", id);
	int fd = open(g, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return;
	(void)!write(fd, "1", 1);
	close(fd);
	for (int i = 0; i < 60; i++) {
		char *b = sc_read(sc_path("/sys/fs/cgroup/apps/%s/cgroup.procs", id), 64);
		int busy = b && b[0];
		free(b);
		if (!busy) return;
		usleep(50 * 1000);
	}
	die("%s cannot be closed. Close it and try again", SC(a, NAME));
}

/* Lines of a list in /etc/voidix ("ID allow"; or just ids): take out the ones of this app (add: one more line). */
static void etc_list(const char *file, const char *id, const char *line)
{
	const char *p = sc_path("/etc/voidix/%s", file);
	char *b = sc_read(p, 256 * 1024), *o = calloc(1, (b ? strlen(b) : 0) + 400);
	if (!o) die("no memory");
	size_t n = strlen(id);
	int had = 0;
	for (char *l = b; l && *l; ) {
		char *e = strchrnul(l, '\n');
		char *s = l + strspn(l, " \t");
		int mine = !strncmp(s, id, n) && (s[n] == ' ' || s[n] == '\t' || s[n] == '\n' || !s[n]);
		had |= mine;
		if (!mine || line) { strncat(o, l, (size_t)(e - l)); strcat(o, "\n"); }
		l = *e ? e + 1 : e;
	}
	if (line && !had) { strcat(o, line); strcat(o, "\n"); }
	if (line ? !had : had) { mkdirs(sc_path("/etc/voidix"), 0755); if (sc_write(p, o, 0644)) fprintf(stderr, "vstore: cannot write %s\n", p); }
	free(b);
	free(o);
}

/* An app on the user's trusted list has no sandbox and reads the system's /etc: /etc/ID is a link to its files there. */
static void etc_link(const char *id, int on)
{
	char want[200], have[300] = "", l[300];
	snprintf(l, sizeof l, "%s", sc_path("/etc/%s", id));
	snprintf(want, sizeof want, SC_APPS "/%s/etc/%s", id, id);
	ssize_t n = readlink(l, have, sizeof have - 1);
	have[n > 0 ? n : 0] = 0;
	int ours = strstr(have, "/app-etc/") || !strncmp(have, SC_APPS "/", strlen(SC_APPS) + 1);
	struct stat st;
	int is = !lstat(l, &st);
	if (on ? access(sc_path("%s", want), F_OK) || (is && !ours) : strcmp(have, want) != 0) return;
	if (is) unlink(l);
	if (on) (void)!symlink(want, l);
}

/* X11 windows have no name one can trust: the desktop finds their app by the user they run as (vapp's list STATE/uids). An app
   with a sandbox of its own (~/Unity) says its user here. */
static void own_user(const char *id, const char *user)
{
	int uid = atoi(user);
	if (uid < 29000 || uid > 29999) return;
	const char *p = sc_path("/var/lib/voidix/apps/uids");
	mkdirs(sc_path("/var/lib/voidix/apps"), 0755);
	int fd = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0) return;
	flock(fd, LOCK_EX);
	char *b = sc_read(p, 1 << 20), line[100], find[100];
	snprintf(find, sizeof find, "%s ", id);
	size_t n = strlen(find);
	int had = 0;
	for (char *l = b; l && *l && !had; l = strchrnul(l, '\n'), l += *l == '\n') had = !strncmp(l, find, n);
	snprintf(line, sizeof line, "%s %d\n", id, uid);
	if (!had) { lseek(fd, 0, SEEK_END); (void)!write(fd, line, strlen(line)); }
	free(b);
	close(fd);
}

static const char *stamp(void)
{
	static char b[32];
	time_t t = time(NULL);
	strftime(b, sizeof b, "%Y-%m-%d", localtime(&t));
	return b;
}

static void replace_all(char **s, const char *a, const char *b)
{
	size_t la = strlen(a), lb = strlen(b), off = 0;
	for (char *p; (p = strstr(*s + off, a)); ) {
		off = (size_t)(p - *s);
		char *n = malloc(strlen(*s) + lb + 1);
		if (!n) die("no memory");
		memcpy(n, *s, off);
		memcpy(n + off, b, lb);
		strcpy(n + off + lb, p + la);
		free(*s);
		*s = n;
		off += lb;
	}
}

/* What the user made in an app with a folder of its own (~/Unity: KEEP, its first path) must survive every step here, also one
   that is interrupted. It is moved to WORK/ID/keep before anything is replaced or deleted, and put_back brings it home. Nothing
   deletes WORK/ID while there is something in keep: work_begin, work_end and `cancel` all go through put_back first. The other
   paths of KEEP (sign-ins, settings) come along when the app is updated, but not when it is removed. */
static char *keep_path(const struct sc_app *a, int i, char *out, size_t cap)
{
	const char *p = SC(a, KEEP);
	for (int k = 0; *p; k++) {
		size_t n = strcspn(p, " ");
		if (k == i) { snprintf(out, cap, "%s/%s/%.*s", sc_path("%s", sc_home()), SC(a, PLACE), (int)n, p); return out; }
		p += n;
		p += strspn(p, " ");
	}
	return NULL;
}

static void put_back(const struct sc_app *a)
{
	char dir[600], from[640], to[900], up[900];
	struct stat st;
	snprintf(dir, sizeof dir, "%s", sc_path(WORK "/%s/keep", a->id));
	if (lstat(dir, &st)) return;
	for (int i = 0; keep_path(a, i, to, sizeof to); i++) {
		snprintf(from, sizeof from, "%s/%d", dir, i);
		if (lstat(from, &st)) continue;
		if (i) rm_tree(to);                     /* (the new version's own, or nothing) */
		else rmdir(to);                         /* the new version's empty folder; what is in use there stays */
		snprintf(up, sizeof up, "%s", to);
		*strrchr(up, '/') = 0;
		mkdirs(up, 0755);
		if (!lstat(to, &st) || rename(from, to)) die("Your files of %s are in %s: they could not be put back to %s", SC(a, NAME), from, to);
	}
	if (rmdir(dir)) die("Something of %s is still in %s", SC(a, NAME), dir);
}

static void put_aside(const struct sc_app *a, int all)
{
	char dir[600], from[900], to[640];
	struct stat st;
	snprintf(dir, sizeof dir, "%s", sc_path(WORK "/%s/keep", a->id));
	mkdirs(dir, 0700);
	for (int i = 0; (i == 0 || all) && keep_path(a, i, from, sizeof from); i++) {
		if (lstat(from, &st)) continue;
		snprintf(to, sizeof to, "%s/%d", dir, i);
		if (rename(from, to)) { int e = errno; put_back(a); die("cannot keep %s: %s", from, strerror(e)); }
	}
}

/* ~/PLACE is replaced by the new version's folder. */
static void place_home(const struct sc_app *a, const char *fresh, const char *old)
{
	char to[600], x[900], own[1200], *sv = NULL;
	snprintf(to, sizeof to, "%s/%s", sc_path("%s", sc_home()), SC(a, PLACE));
	snprintf(own, sizeof own, "%s", SC(a, OWN));
	char *u = strtok_r(own, " ", &sv);
	uid_t uid = u ? (uid_t)atoi(u) : 0;
	struct stat st;
	int was = !lstat(to, &st);
	if (was && !S_ISDIR(st.st_mode)) die("%s is there and is not a folder", to);
	if (was && mounted_in(to)) die("%s is still in use", to);
	for (char *p = u ? strtok_r(NULL, " ", &sv) : NULL; p; p = strtok_r(NULL, " ", &sv)) {
		snprintf(x, sizeof x, "%s/%s", fresh, p);
		if (uid >= 29000 && uid < 30000) (void)!lchown(x, uid, uid);
	}
	if (was) put_aside(a, 1);
	if (was && rename(to, old)) { int e = errno; put_back(a); die("cannot move the old %s away: %s", to, strerror(e)); }
	if (rename(fresh, to)) { int e = errno; if (was) (void)!rename(old, to); put_back(a); die("cannot put %s in its place: %s", to, strerror(e)); }
	put_back(a);
}

/* DEST is finished: into its place. */
static void put_in_place(const struct sc_app *a, const char *work, const char *version)
{
	const char *id = a->id;
	char dest[600], home[640], old[600], to[600], rec[400], p[700];
	snprintf(dest, sizeof dest, "%s/dest", work);
	snprintf(home, sizeof home, "%s/dest/home", work);
	snprintf(old, sizeof old, "%s/old", work);
	snprintf(to, sizeof to, "%s", sc_path(SC_APPS "/%s", id));
	doing("Installing", 0);
	long long size = clean_at(AT_FDCWD, dest, 0);
	/* its description file: from the recipe, or the one the script made */
	snprintf(p, sizeof p, "%s/%s.app", dest, id);
	char *app = sc_read(p, 16000);
	unlink(p);
	if (!app) app = sc_read(sc_path(WORK "/%s/recipe/app", id), 16000);
	if (!app || !strstr(app, "command")) die("the catalogue does not say how %s is started", SC(a, NAME));
	replace_all(&app, "@HOME@", sc_home());
	/* a version the maker's download says itself */
	char ver[64];
	snprintf(ver, sizeof ver, "%s", version);
	snprintf(p, sizeof p, "%s/.version", dest);
	char *v = sc_read(p, 60);
	if (v) { sscanf(v, "%63[A-Za-z0-9._+-]", ver); unlink(p); free(v); }
	rm_tree(old);
	if (SC(a, PLACE)[0]) {
		if (access(home, F_OK)) die("the download of %s is not complete", SC(a, NAME));
		place_home(a, home, old);
		rm_tree(old);
	}
	int rn = snprintf(rec, sizeof rec, "version = %s\ndate = %s\nsize = %lld\n", ver, stamp(), size);
	char gpus[40];
	if (SC(a, GPU)[0]) snprintf(rec + rn, sizeof rec - (size_t)rn, "gpu = %s\n", sc_gpus(a, gpus, sizeof gpus)[0] ? gpus : "-");
	snprintf(p, sizeof p, "%s/.store", dest);
	if (sc_write(p, rec, 0644)) die("cannot write in the new folder: %s", strerror(errno));
	sync();
	if (!access(to, F_OK) && rename(to, old)) die("cannot move the old version away: %s", strerror(errno));
	if (rename(dest, to)) { (void)!rename(old, to); die("cannot put it in its place: %s", strerror(errno)); }
	if (sc_write(sc_path(SC_APPS "/%s.app", id), app, 0644)) die("cannot write its description file: %s", strerror(errno));
	free(app);
	if (a->internet && !moving && !from_dir) { char line[90]; snprintf(line, sizeof line, "%s allow", id); etc_list("network", id, line); }
	if (a->background && a->where == SC_NONE && !moving) etc_list("background", id, id);      /* (later the user's choice in Settings stays) */
	etc_link(id, 1);
	if (SC(a, USER)[0]) own_user(id, SC(a, USER));
	rm_tree(old);
}

static void notify(const char *icon, const char *title, const char *detail)
{
	if (getenv("VSTORE_ROOT") || from_dir) return;
	char m[300];
	snprintf(m, sizeof m, "%s|%s|%s", icon, title, detail);
	fflush(NULL);
	pid_t p = fork();
	if (!p) { int n = open("/dev/null", O_RDWR); dup2(n, 1); dup2(n, 2); execl("/usr/bin/vshell", "vshell", "--notify", m, (char *)NULL); _exit(127); }
	if (p > 0) waitpid(p, NULL, 0);
}

static void work_begin(const char *id)
{
	snprintf(job, sizeof job, "%s", id);
	mkdirs(sc_path(SC_RUN), 0755);
	int fd = open(sc_path(SC_RUN "/.lock-%s", id), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB)) { job[0] = 0; die("%s is being installed or removed already", id); }
	unlink(sc_path(SC_RUN "/%s.log", id));
	mkdirs(sc_path(WORK), 0700);
	chmod(sc_path(WORK), 0711);                     /* (the sandbox's user has to get through it) */
}

static void work_end(void)
{
	if (access(sc_path(WORK "/%s/keep", job), F_OK)) rm_tree(sc_path(WORK "/%s", job));       /* (see put_back) */
	unlink(sc_path(SC_RUN "/%s", job));
	unlink(sc_path(SC_RUN "/%s.log", job));
}

static struct sc_app *load_one(const char *id, int must)
{
	static struct sc_app *list;
	static int cap, n;
	n = sc_load(&list, &cap, n);
	struct sc_app *a = sc_valid_id(id) ? sc_find(list, n, id) : NULL;
	if (!a && must) die("there is no app \"%s\"", id);
	return a;
}

static const char *new_dest(void)
{
	const char *d = sc_path(WORK "/%s/dest", job);
	rm_tree(d);
	mkdirs(d, 0755);
	if (chown(d, STORE_UID, STORE_UID)) die("cannot make a folder for the new version: %s", strerror(errno));
	return d;
}

/* ---- the commands ------------------------------------------------------------------------------------------------------------ */

static void each_line(const char *text, const char *src)
{
	char *t = strdup(text), *sv = NULL;
	for (char *l = t ? strtok_r(t, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) source(l, src);
	free(t);
}

/* The app that this one uses (Spotify: Chromium) is installed first when it is not there. */
static void need_first(const struct sc_app *a, const char *uses)
{
	if (!access(sc_path("/usr/share/apps/%s.app", uses), F_OK) || !access(sc_path(SC_APPS "/%s.app", uses), F_OK)) return;
	fflush(NULL);
	pid_t p = fork();
	int st = -1;
	if (!p) {
		if (from_dir) execl("/proc/self/exe", "vstore", "--from", from_dir, "install", uses, (char *)NULL);
		else execl("/proc/self/exe", "vstore", "install", uses, (char *)NULL);
		_exit(127);
	}
	if (p > 0) waitpid(p, &st, 0);
	if (st) die("%s needs %s, which could not be installed", SC(a, NAME), uses);
}

static int install(const char *id, int close_it)
{
	struct sc_app *a = load_one(id, 1);
	if (a->local || !SC(a, SOURCE)[0]) die("%s cannot be downloaded", SC(a, NAME));
	if (a->where == SC_SYSTEM && !a->gone && !from_dir) die("%s is part of the system already", SC(a, NAME));
	work_begin(id);
	put_back(a);
	doing("Waiting", 0);
	if (SC(a, USES)[0]) need_first(a, SC(a, USES));
	struct statvfs vf;
	long long room = statvfs(sc_path(SC_APPS), &vf) ? 0 : (long long)vf.f_bavail * (long long)vf.f_frsize;
	if (room < (a->download + a->size) / 10 * 11 + (200LL << 20))
		die("There is not enough room on the disk: it needs %lld GB, %lld GB are free", (a->download + a->size) / 900000000 + 1, room / 1000000000);
	char src[600], recipe[600], more[64 * 1024];
	snprintf(src, sizeof src, "%s", sc_path(WORK "/%s/src", id));
	snprintf(recipe, sizeof recipe, "%s", sc_path(WORK "/%s/recipe", id));
	mkdirs(src, 0755);
	rm_tree(recipe);
	copy_tree(sc_path(SC_STORE "/catalog/%s", id), recipe);
	char common[700];
	snprintf(common, sizeof common, "%s/common.sh", recipe);
	copy_plain(sc_path(SC_STORE "/catalog/common.sh"), common);
	/* Only the drivers for a graphics card are missing: `fit` adds them to a copy of the app that is there (/uses). */
	int only_fit = a->fit && !sc_vercmp(a->have, a->newest) && !SC(a, PLACE)[0] && !access(sc_path(WORK "/%s/recipe/fit", id), F_OK);
	doing("Downloading", only_fit ? 0 : a->download);
	if (!only_fit) each_line(SC(a, SOURCE), src);
	char gpus[40], *sv = NULL;
	snprintf(more, sizeof more, "%s", sc_gpus(a, gpus, sizeof gpus));
	for (char *w = strtok_r(more, " ", &sv); w; w = strtok_r(NULL, " ", &sv))
		each_line(!strcmp(w, "amd") ? SC(a, AMD) : !strcmp(w, "nvidia") ? SC(a, NVIDIA) : SC(a, INTEL), src);
	char *sh[] = { "/usr/bin/sh", "-e", "/recipe/list", NULL };
	if (!only_fit && !access(sc_path(WORK "/%s/recipe/list", id), F_OK)) {
		struct box b = { .src = src, .recipe = recipe };
		if (box_text(&b, sh, more, sizeof more)) die("the maker's list of downloads cannot be read");
		each_line(more, src);
	}
	doing("Unpacking", 0);
	const char *dest = new_dest();
	const char *uses = only_fit ? sc_path(SC_APPS "/%s", id) : SC(a, USES)[0] && sc_valid_id(SC(a, USES)) ? sc_path(SC_APPS "/%s", SC(a, USES)) : NULL;
	struct box b = { .src = src, .dest = dest, .recipe = recipe, .uses = uses, .gpu = gpus, .out = -1 };
	sh[2] = only_fit ? "/recipe/fit" : access(sc_path(WORK "/%s/recipe/build", id), F_OK) ? "/recipe/common.sh" : "/recipe/build";
	int c = box_wait(box_start(&b, sh));
	if (c == 9) die("%s needs a newer Voidix. Install the newest kit first", SC(a, NAME));
	if (c) die("%s could not be unpacked (%d). Nothing was changed", SC(a, NAME), c);
	char *busy = sc_read(sc_path("/sys/fs/cgroup/apps/%s/cgroup.procs", id), 64);
	if (busy && busy[0] && !close_it && (a->where == SC_ADDON || SC(a, PLACE)[0])) die("%s is open. Close it and try again", SC(a, NAME));
	free(busy);
	if (a->where == SC_ADDON || SC(a, PLACE)[0]) end_app(id, a);
	put_in_place(a, sc_path(WORK "/%s", id), SC(a, VERSION));
	work_end();
	printf("%s: installed\n", id);
	notify("download", SC(a, NAME), a->where == SC_ADDON ? "Updated" : "Installed. It is on Home");
	return 0;
}

/* The package that a system app came with: vx's own list of every package's files. */
static int package_of(const char *id, char *out, size_t cap)
{
	char want[120];
	snprintf(want, sizeof want, "\tusr/share/apps/%s.app\n", id);
	DIR *d = opendir(sc_path("/usr/lib/vx/db"));
	struct dirent *e;
	out[0] = 0;
	while (d && !out[0] && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char *b = sc_read(sc_path("/usr/lib/vx/db/%.200s/files", e->d_name), 16 << 20);
		if (b && strstr(b, want)) snprintf(out, cap, "%s", e->d_name);
		free(b);
	}
	if (d) closedir(d);
	return out[0] ? 0 : -1;
}

static int remove_app(const char *id, int data)
{
	struct sc_app *a = load_one(id, 1);
	if (a->where == SC_NONE) die("%s is not installed", SC(a, NAME));
	if (a->system) die("%s is a part of Voidix", SC(a, NAME));
	char name[200], pkg[256];
	snprintf(name, sizeof name, "%s", SC(a, NAME));
	work_begin(id);
	put_back(a);
	doing("Removing", 0);
	if (a->where == SC_SYSTEM) {
		if (package_of(id, pkg, sizeof pkg)) die("it is not known which package %s is in", name);
		if (!strcmp(pkg, "voidix-desktop")) die("%s is a part of Voidix", name);
		pid_t p = fork();
		int st = -1;
		if (!p) { int l = open(sc_path(SC_RUN "/%s.log", id), O_WRONLY | O_CREAT | O_APPEND, 0600); dup2(l, 1); dup2(l, 2); execl("/usr/bin/vx", "vx", "remove", pkg, (char *)NULL); _exit(127); }
		if (p > 0) waitpid(p, &st, 0);
		if (st) die("vx did not remove %s: another app may need it (see %s/%s.log)", name, SC_RUN, id);
	}
	end_app(id, a);
	mkdirs(sc_path(WORK "/%s", id), 0700);
	char gone[600];
	snprintf(gone, sizeof gone, "%s", sc_path(WORK "/%s/old", id));
	rm_tree(gone);
	if (a->where == SC_ADDON) {
		unlink(sc_path(SC_APPS "/%s.app", id));
		if (rename(sc_path(SC_APPS "/%s", id), gone) && errno != ENOENT) die("cannot remove its folder: %s", strerror(errno));
		etc_link(id, 0);
		rm_tree(gone);
	}
	if (SC(a, PLACE)[0]) {
		char home[600];
		snprintf(home, sizeof home, "%s/%s", sc_path("%s", sc_home()), SC(a, PLACE));
		if (mounted_in(home)) die("%s is still in use", home);
		if (!data) put_aside(a, 0);
		if (rename(home, gone) && errno != ENOENT) { int e = errno; put_back(a); die("cannot remove %s: %s", home, strerror(e)); }
		put_back(a);
		rm_tree(gone);
	} else if (data) rm_tree(sc_path("%s/.apps/%s", sc_home(), id));
	if (data) { etc_list("network", id, NULL); etc_list("trusted", id, NULL); etc_list("background", id, NULL); }
	int restart = a->where == SC_SYSTEM;
	work_end();
	printf("%s: removed%s\n", id, restart ? " (gone after the next restart)" : "");
	return 0;
}

/* A catalogue (tar.gz) replaces the one that is there, unless it is older. */
static int use_catalog(const char *file, int may_be_older)
{
	char work[600], src[700], dest[700], old[600];
	snprintf(work, sizeof work, "%s", sc_path(WORK "/.catalog"));
	snprintf(src, sizeof src, "%s/src", work);
	snprintf(dest, sizeof dest, "%s/dest", work);
	snprintf(old, sizeof old, "%s", sc_path(SC_STORE "/catalog.old"));
	mkdirs(sc_path(WORK), 0700);
	chmod(sc_path(WORK), 0711);
	char f[800];
	snprintf(f, sizeof f, "%s/catalog.tar.gz", src);
	if (strcmp(file, f)) { rm_tree(work); mkdirs(src, 0755); if (copy_plain(file, f)) die("cannot read %s: %s", file, strerror(errno)); }
	rm_tree(dest);
	mkdirs(dest, 0755);
	if (chown(dest, STORE_UID, STORE_UID)) die("%s: %s", dest, strerror(errno));
	char *argv[] = { "/usr/bin/tar", "-xzf", "/src/catalog.tar.gz", "--no-same-owner", "-C", "/dest", NULL };
	struct box b = { .src = src, .dest = dest, .out = -1 };
	if (box_wait(box_start(&b, argv))) die("the catalogue is damaged");
	clean_at(AT_FDCWD, dest, 0);
	snprintf(f, sizeof f, "%s/serial", dest);
	char *n = sc_read(f, 30), *o = sc_read(sc_path(SC_STORE "/catalog/serial"), 30);
	long long sn = n ? atoll(n) : 0, so = o ? atoll(o) : 0;
	free(n);
	free(o);
	if (sn <= 0) die("the catalogue is damaged");
	int newer = sn > so || may_be_older;
	if (newer) {
		mkdirs(sc_path(SC_STORE), 0755);
		rm_tree(old);
		if (rename(sc_path(SC_STORE "/catalog"), old) && errno != ENOENT) die("the old catalogue cannot be moved: %s", strerror(errno));
		if (rename(dest, sc_path(SC_STORE "/catalog"))) { (void)!rename(old, sc_path(SC_STORE "/catalog")); die("the catalogue cannot be put in its place: %s", strerror(errno)); }
		rm_tree(old);
	}
	rm_tree(work);
	return newer;
}

static int check(void)
{
	work_begin(".check");
	doing("Checking", 0);
	char src[600], f[700], url[600];
	snprintf(src, sizeof src, "%s", sc_path(WORK "/.catalog/src"));
	rm_tree(sc_path(WORK "/.catalog"));
	mkdirs(src, 0755);
	snprintf(f, sizeof f, "%s/catalog.tar.gz", src);
	voidix_url(url, sizeof url, "apps/catalog.tar.gz", 0);
	int c = fetch(url, f), new = 0;
	if (c == 22) fprintf(stderr, "vstore: there is no newer catalogue on Voidix's page yet\n");
	else if (c) die("No connection to the internet, or it was lost (%d)", c);
	else new = use_catalog(f, 0);
	/* the makers' own pages, for the installed apps that say where theirs is */
	struct sc_app *list = NULL;
	int cap = 0, n = sc_load(&list, &cap, 0);
	char out[4000] = "";
	for (int i = 0; i < n; i++) {
		struct sc_app *a = &list[i];
		if (a->where != SC_ADDON || !SC(a, CHECK)[0]) continue;
		char dir[600], v[200] = "";
		snprintf(dir, sizeof dir, "%s", sc_path(WORK "/.page"));
		rm_tree(dir);
		mkdirs(dir, 0755);
		snprintf(f, sizeof f, "%s/page", dir);
		if (fetch(SC(a, CHECK), f)) { fprintf(stderr, "vstore: %s: its page with the newest version cannot be read\n", a->id); continue; }
		char *sh[] = { "/usr/bin/sh", "-e", "/recipe/newest", NULL };
		struct box b = { .src = dir, .recipe = sc_path(SC_STORE "/catalog/%s", a->id) };
		if (box_text(&b, sh, v, sizeof v)) continue;
		v[strspn(v, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._+-")] = 0;
		size_t l = strlen(out);
		if (v[0] && strlen(v) < 60) snprintf(out + l, sizeof out - l, "%s %s\n", a->id, v);
	}
	rm_tree(sc_path(WORK "/.page"));
	mkdirs(sc_path(SC_STORE), 0755);
	sc_write(sc_path(SC_STORE "/newest"), out, 0644);
	n = sc_load(&list, &cap, n);
	int up = 0;
	for (int i = 0; i < n; i++) if (list[i].update) { up++; printf("%s: %s, newer: %s\n", list[i].id, list[i].have, list[i].newest); }
	printf("%s%d update%s\n", new ? "new catalogue, " : "", up, up == 1 ? "" : "s");
	work_end();
	return 0;
}

/* An app that is installed as a system package, as if Apps had installed it: a copy of the package's files, gone over by the
   recipe's script `adopt`. The package itself stays (its app is the one that counts until the package is removed). */
static int adopt(const char *id)
{
	struct sc_app *a = load_one(id, 1);
	char pkg[256], ver[64] = "", recipe[600], common[700];
	char start[600];
	moving = 1;
	snprintf(start, sizeof start, "%s/%s", sc_path("%s", sc_home()), SC(a, PLACE));
	int home = SC(a, PLACE)[0] && !access(start, F_OK);         /* ~/Unity: there without a package, too */
	if (a->where == SC_ADDON || (a->where == SC_NONE && !home)) { printf("%s: is not a system package\n", id); return 0; }
	if (home) snprintf(pkg, sizeof pkg, "-");
	else if (package_of(id, pkg, sizeof pkg)) die("it is not known which package %s is in", id);
	work_begin(id);
	snprintf(recipe, sizeof recipe, "%s", sc_path(WORK "/%s/recipe", id));
	rm_tree(recipe);
	copy_tree(sc_path(SC_STORE "/catalog/%s", id), recipe);
	snprintf(common, sizeof common, "%s/common.sh", recipe);
	copy_plain(sc_path(SC_STORE "/catalog/common.sh"), common);
	const char *script = sc_path(WORK "/%s/recipe/adopt", id);
	if (access(script, F_OK)) die("%s cannot be moved", SC(a, NAME));
	doing("Installing", 0);
	char *m = sc_read(sc_path("/usr/lib/vx/db/%s/meta", pkg), 4000), *v = m ? strstr(m, "version = ") : NULL;
	if (v) sscanf(v + 10, "%63[^\n]", ver);
	free(m);
	char *files = sc_read(sc_path("/usr/lib/vx/db/%s/files", pkg), 16 << 20), *sv = NULL;
	if (!home && (!files || !ver[0])) die("vx's list of %s cannot be read", pkg);
	const char *dest;
	char src[600];
	snprintf(src, sizeof src, "%s", sc_path(WORK "/%s/src", id));
	rm_tree(src);
	mkdirs(src, 0755);
	if (home) {                                     /* only what its icon on Home was made from: the folder itself stays as it is */
		char l[700], t[700];
		snprintf(l, sizeof l, "%s/Setup/launcher", start);
		snprintf(t, sizeof t, "%s/launcher", src);
		copy_tree(l, t);
	}
	for (char *l = home ? NULL : strtok_r(files, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		char *path = strrchr(l, '\t'), from[700], to[1000], link[600];
		if (!path || strncmp(path + 1, "usr", 3) || strstr(path, "..")) continue;
		path++;
		snprintf(from, sizeof from, "%s", sc_path("/%s", path));
		snprintf(to, sizeof to, "%s/%s", src, path);
		struct stat st;
		if (lstat(from, &st)) continue;
		if (S_ISDIR(st.st_mode) || !strcmp(path, "usr")) { mkdirs(to, 0755); continue; }       /* (never a link called usr: the copies would go through it) */
		char *cut = strrchr(to, '/');
		*cut = 0;
		mkdirs(to, 0755);
		*cut = '/';
		if (S_ISLNK(st.st_mode)) { ssize_t n = readlink(from, link, sizeof link - 1); link[n > 0 ? n : 0] = 0; (void)!symlink(link, to); }
		else if (S_ISREG(st.st_mode)) { if (copy_plain(from, to)) die("cannot copy %s: %s", from, strerror(errno)); chmod(to, st.st_mode & 0111 ? 0755 : 0644); }
	}
	free(files);
	dest = new_dest();
	struct box b = { .src = src, .dest = dest, .recipe = recipe, .out = -1 };
	char *sh[] = { "/usr/bin/sh", "-e", "/recipe/adopt", NULL };
	int c = box_wait(box_start(&b, sh));
	if (c) die("%s could not be moved (%d)", SC(a, NAME), c);
	if (home) { free(SC(a, PLACE)); SC(a, PLACE) = strdup(""); }      /* (put_in_place leaves the home folder alone) */
	put_in_place(a, sc_path(WORK "/%s", id), ver);
	work_end();
	printf("%s: is in " SC_APPS " now\n", id);
	return 0;
}

/* For vupdate: a graphics card was changed, so the apps with drivers of their own are made again for the one that is there now. */
static int fit_apps(int only_list)
{
	struct sc_app *list = NULL;
	int cap = 0, n = sc_load(&list, &cap, 0), bad = 0;
	for (int i = 0; i < n; i++) {
		if (!list[i].fit) continue;
		if (only_list) { printf("%s\n", list[i].id); continue; }
		fflush(NULL);
		pid_t p = fork();
		int st = -1;
		if (!p) { execl("/proc/self/exe", "vstore", "install", list[i].id, (char *)NULL); _exit(127); }
		if (p > 0) waitpid(p, &st, 0);
		if (st) bad = 1;
	}
	return bad;
}

static int list_apps(void)
{
	struct sc_app *list = NULL;
	int cap = 0, n = sc_load(&list, &cap, 0);
	static const char *const w[] = { "-", "installed", "system" };
	for (int i = 0; i < n; i++)
		printf("%-14s %-18s %-10s %-24s%s%s%s\n", list[i].id, SC(&list[i], NAME), list[i].system ? "Voidix" : w[list[i].where], list[i].where == SC_NONE ? "" : list[i].have,
		       list[i].update ? " newer: " : "", list[i].update ? list[i].newest : "", list[i].gone ? " removed, gone after the restart" : list[i].error[0] ? list[i].error : "");
	return 0;
}

/* Into a control group of its own: the window's group is ended with the window, and frozen while it is minimised. */
static void own_group(const char *id)
{
	const char *g = sc_path("/sys/fs/cgroup/store/%s", id[0] == '.' ? "check" : id);
	if (access(sc_path("/sys/fs/cgroup"), F_OK)) return;                  /* (a test's own root) */
	mkdirs(g, 0755);
	char p[720], n[20];
	snprintf(p, sizeof p, "%s/cgroup.procs", g);
	snprintf(n, sizeof n, "%d", (int)getpid());
	int fd = open(p, O_WRONLY | O_CLOEXEC);
	if (fd >= 0) { (void)!write(fd, n, strlen(n)); close(fd); }
}

static int cancel(const char *id)
{
	struct sc_app *a = load_one(id, 0);
	if (!a) return 1;
	if (!strcmp(a->doing, "Installing") || !strcmp(a->doing, "Removing")) { printf("%s: almost done\n", id); return 1; }     /* never in the middle of the swap */
	int fd = open(sc_path("/sys/fs/cgroup/store/%s/cgroup.kill", id), O_WRONLY | O_CLOEXEC);
	if (fd >= 0) { (void)!write(fd, "1", 1); close(fd); }
	for (int i = 0; i < 40; i++) {
		int l = open(sc_path(SC_RUN "/.lock-%s", id), O_RDWR | O_CLOEXEC);
		int is_free = l < 0 || !flock(l, LOCK_EX | LOCK_NB);
		if (l >= 0) close(l);
		if (is_free) break;
		usleep(50 * 1000);
	}
	rmdir(sc_path("/sys/fs/cgroup/store/%s", id));
	snprintf(job, sizeof job, "%s", id);
	put_back(a);
	/* Stopped in the middle of the swap: the old version goes back. */
	if (access(sc_path(SC_APPS "/%s", id), F_OK) && !access(sc_path(WORK "/%s/old", id), F_OK) && !access(sc_path(SC_APPS "/%s.app", id), F_OK))
		(void)!rename(sc_path(WORK "/%s/old", id), sc_path(SC_APPS "/%s", id));
	work_end();
	return 0;
}

static int usage(void)
{
	fprintf(stderr, "usage: vstore                      the window\n"
	                "       vstore list | check\n"
	                "       vstore install ID [--close]\n"
	                "       vstore remove ID [--data]   (--data: also what you made in it)\n"
	                "       vstore cancel ID\n"
	                "       vstore fit [--list]         (drivers for this computer's graphics card)\n"
	                "       vstore [--from DIR] adopt ID | catalog FILE.tar.gz\n"
	                "       vstore fetch URL FILE MOST-BYTES   (for vupdate: goes on where an earlier try stopped)\n");
	return 2;
}

/* For vupdate: only the download, by the user and in the namespaces of all downloads. What it is worth, vupdate finds out itself. */
static int fetch_only(const char *url, const char *file, long long most)
{
	struct stat st;
	const char *base = getenv("VUPDATE_BASE");
	if (strncmp(url, "https://", 8) && !(base && !strncmp(url, base, strlen(base)))) { fprintf(stderr, "vstore: only https\n"); return 2; }
	now_most = most;
	int c = fetch(url, file);
	if (c == 33 || c == 36) { unlink(file); c = fetch(url, file); }      /* it cannot be continued there */
	if (c == 22 && !stat(file, &st) && st.st_size == most) c = 0;        /* it was complete already */
	if (c) fprintf(stderr, "vstore: %s: curl %d\n", url, c);
	return c;
}

int store_command(int argc, char **argv)
{
	if (argc == 5 && !strcmp(argv[1], "fetch")) {
		if (geteuid()) { fprintf(stderr, "vstore: only root can do that\n"); return 1; }
		signal(SIGPIPE, SIG_IGN);
		mkdirs(sc_path(SC_RUN), 0755);
		return fetch_only(argv[2], argv[3], atoll(argv[4]));
	}
	int flag_close = 0, flag_data = 0, flag_list = 0, n = 0;
	const char *w[2] = { NULL, NULL };
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--from") && i + 1 < argc) from_dir = argv[++i];
		else if (!strcmp(argv[i], "--close")) flag_close = 1;
		else if (!strcmp(argv[i], "--data")) flag_data = 1;
		else if (!strcmp(argv[i], "--list")) flag_list = 1;
		else if (argv[i][0] == '-' || n == 2) return usage();
		else w[n++] = argv[i];
	}
	if (!n) return usage();
	if (!strcmp(w[0], "list")) return list_apps();
	if (!strcmp(w[0], "fit") && flag_list) return fit_apps(1);
	if (geteuid()) { fprintf(stderr, "vstore: only root can do that\n"); return 1; }
	signal(SIGPIPE, SIG_IGN);
	umask(022);
	if (!strcmp(w[0], "check")) { own_group(".check"); return check(); }
	if (!strcmp(w[0], "fit")) return fit_apps(0);
	if (!w[1]) return usage();
	if (!strcmp(w[0], "cancel")) return cancel(w[1]);
	if (!strcmp(w[0], "catalog")) return use_catalog(w[1], 1) < 0;
	if (!sc_valid_id(w[1])) { fprintf(stderr, "vstore: \"%s\" is not the name of an app\n", w[1]); return 1; }
	if (!strcmp(w[0], "install")) { own_group(w[1]); return install(w[1], flag_close); }
	if (!strcmp(w[0], "remove")) { own_group(w[1]); return remove_app(w[1], flag_data); }
	if (!strcmp(w[0], "adopt")) { own_group(w[1]); return adopt(w[1]); }
	return usage();
}
