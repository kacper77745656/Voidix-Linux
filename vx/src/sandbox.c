/* Build sandbox: Linux namespaces.
 *
 * The build runs as "root" inside a new user namespace that maps to an
 * unprivileged user outside, with its own mounts (a fresh tmpfs root with
 * only the folders we bind in), its own process list, and its own network
 * namespace that contains nothing but a loopback device: no network at all. */
#define _GNU_SOURCE
#include "vx.h"

#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define BUILD_UID 1000000   /* outside uid/gid the sandbox's root maps to (when vx runs as root) */

static void wr(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0 || write(fd, s, strlen(s)) != (ssize_t)strlen(s)) die("cannot write %s: %s", path, strerror(errno));
	close(fd);
}

static void xmount(const char *src, const char *dst, const char *type, unsigned long fl, const char *data)
{
	if (mount(src, dst, type, fl, data)) die("sandbox: mount %s on %s: %s", src ? src : type, dst, strerror(errno));
}

/* Bind src onto root/dst, read-only if asked (keeping locked flags). */
static void bind_into(const char *root, const char *src, const char *dst, int ro)
{
	char *t = xasprintf("%s%s", root, dst);
	struct stat st;
	if (stat(src, &st)) die("sandbox: %s: %s", src, strerror(errno));
	if (S_ISDIR(st.st_mode)) mkdir_p(t, 0755);
	else {
		char *d = xstrdup(t);
		*strrchr(d, '/') = 0;
		mkdir_p(d, 0755);
		free(d);
		int fd = open(t, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (fd >= 0) close(fd);
	}
	xmount(src, t, NULL, MS_BIND | MS_REC, NULL);
	if (ro) {
		struct statvfs sv;
		unsigned long fl = MS_BIND | MS_REMOUNT | MS_RDONLY;
		if (statvfs(t, &sv) == 0) {
			if (sv.f_flag & ST_NOSUID) fl |= MS_NOSUID;
			if (sv.f_flag & ST_NODEV) fl |= MS_NODEV;
			if (sv.f_flag & ST_NOEXEC) fl |= MS_NOEXEC;
		}
		xmount(NULL, t, NULL, fl, NULL);
	}
	free(t);
}

static void split_bind(const char *root, const char *spec, int ro)
{
	char *s = xstrdup(spec), *c = strchr(s, ':');
	if (!c) die("bad bind spec %s", spec);
	*c = 0;
	bind_into(root, s, c + 1, ro);
	free(s);
}

static void loopback_up(void)
{
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return;
	struct ifreq ifr = { 0 };
	strcpy(ifr.ifr_name, "lo");
	if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0) {
		ifr.ifr_flags |= IFF_UP;
		ioctl(fd, SIOCSIFFLAGS, &ifr);
	}
	close(fd);
}

/* Runs as PID 1 of the new PID namespace. */
static _Noreturn void inner(const struct sandbox *sb, const char *root)
{
	xmount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL);
	xmount("tmpfs", root, "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");

	/* Merged-/usr skeleton. */
	char *p;
	static const char *dirs[] = { "/usr", "/proc", "/dev", "/tmp", "/etc", "/.oldroot" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) { p = xasprintf("%s%s", root, dirs[i]); mkdir_p(p, 0755); free(p); }
	for (size_t i = 0; i < sb->ro_binds.n; i++) split_bind(root, sb->ro_binds.v[i], 1);
	for (size_t i = 0; i < sb->rw_binds.n; i++) split_bind(root, sb->rw_binds.v[i], 0);

	/* Top-level links into /usr. A build machine (bootstrap mode) may have
	 * its own usr/lib64 and usr/sbin; Voidix folds them into lib and bin. */
	static const char *links[][3] = {
		{ "/bin", "usr/bin", NULL }, { "/sbin", "usr/sbin", "usr/bin" },
		{ "/lib", "usr/lib", NULL }, { "/lib64", "usr/lib64", "usr/lib" },
	};
	for (size_t i = 0; i < 4; i++) {
		const char *target = links[i][1];
		if (links[i][2]) {
			char *t = xasprintf("%s/%s", root, links[i][1]);
			if (!exists(t)) target = links[i][2];
			free(t);
		}
		p = xasprintf("%s%s", root, links[i][0]);
		symlink(target, p);
		free(p);
	}

	p = xasprintf("%s/proc", root); xmount("proc", p, "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL); free(p);
	p = xasprintf("%s/tmp", root); xmount("tmpfs", p, "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777"); free(p);
	p = xasprintf("%s/dev", root); xmount("tmpfs", p, "tmpfs", MS_NOSUID | MS_NOEXEC, "mode=0755"); free(p);
	static const char *devs[] = { "null", "zero", "full", "random", "urandom", "tty" };
	for (size_t i = 0; i < sizeof devs / sizeof *devs; i++) {
		char *src = xasprintf("/dev/%s", devs[i]), *dst = xasprintf("/dev/%s", devs[i]);
		bind_into(root, src, dst, 0);
		free(src); free(dst);
	}
	p = xasprintf("%s/dev/shm", root); mkdir(p, 01777); xmount("tmpfs", p, "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777"); free(p);
	p = xasprintf("%s/dev/fd", root); symlink("/proc/self/fd", p); free(p);
	p = xasprintf("%s/dev/stdin", root); symlink("/proc/self/fd/0", p); free(p);
	p = xasprintf("%s/dev/stdout", root); symlink("/proc/self/fd/1", p); free(p);
	p = xasprintf("%s/dev/stderr", root); symlink("/proc/self/fd/2", p); free(p);

	sethostname("voidix-build", 12);
	loopback_up();

	p = xasprintf("%s/.oldroot", root);
	if (syscall(SYS_pivot_root, root, p)) die("sandbox: pivot_root: %s", strerror(errno));
	free(p);
	if (chdir("/") || umount2("/.oldroot", MNT_DETACH)) die("sandbox: cannot detach the old root");
	rmdir("/.oldroot");
	/* The tmpfs root itself becomes read-only; writable places are binds and /tmp. */
	mount(NULL, "/", NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOSUID | MS_NODEV, NULL);
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	if (chdir("/src")) chdir("/");
	execve(sb->argv[0], sb->argv, sb->envp);
	die("sandbox: cannot run %s: %s", sb->argv[0], strerror(errno));
}

int sandbox_run(const struct sandbox *sb)
{
	char root[] = "/tmp/vx-sandbox-XXXXXX";
	if (!mkdtemp(root)) die("cannot create sandbox root: %s", strerror(errno));
	int sync1[2], sync2[2];
	if (pipe2(sync1, O_CLOEXEC) || pipe2(sync2, O_CLOEXEC)) die("pipe: %s", strerror(errno));
	uid_t ouid = getuid(); gid_t ogid = getgid();
	pid_t pid = fork();
	if (pid < 0) die("fork: %s", strerror(errno));
	if (pid == 0) {
		close(sync1[0]); close(sync2[1]);
		if (unshare(CLONE_NEWUSER | CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWNET | CLONE_NEWIPC | CLONE_NEWUTS))
			die("sandbox: unshare: %s (are user namespaces enabled?)", strerror(errno));
		char c = 1;
		if (write(sync1[1], &c, 1) != 1 || read(sync2[0], &c, 1) != 1) _exit(126);
		if (setgid(0) || setuid(0)) die("sandbox: cannot become root inside the namespace");
		pid_t in = fork();
		if (in < 0) die("fork: %s", strerror(errno));
		if (in == 0) inner(sb, root);
		int st;
		while (waitpid(in, &st, 0) < 0 && errno == EINTR) ;
		_exit(WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st));
	}
	close(sync1[1]); close(sync2[0]);
	char c;
	if (read(sync1[0], &c, 1) != 1) die("sandbox setup failed");
	/* Map root inside to an unprivileged user outside. */
	char path[64], map[64];
	unsigned out_u = ouid == 0 ? BUILD_UID : ouid, out_g = ouid == 0 ? BUILD_UID : ogid;
	if (ouid != 0) { snprintf(path, sizeof path, "/proc/%d/setgroups", pid); wr(path, "deny"); }
	snprintf(path, sizeof path, "/proc/%d/uid_map", pid); snprintf(map, sizeof map, "0 %u 1\n", out_u); wr(path, map);
	snprintf(path, sizeof path, "/proc/%d/gid_map", pid); snprintf(map, sizeof map, "0 %u 1\n", out_g); wr(path, map);
	if (write(sync2[1], &c, 1) != 1) die("sandbox setup failed");
	close(sync1[0]); close(sync2[1]);
	int st;
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR) die("waitpid: %s", strerror(errno));
	rmdir(root);
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

unsigned sandbox_outside_uid(void)
{
	return getuid() == 0 ? BUILD_UID : getuid();
}
