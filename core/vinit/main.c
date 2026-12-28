/* vinit: the Voidix init. Process 1 after vunlock has unlocked the disk.
   Mounts the memory filesystems, sets the clock (the hardware clock holds
   UK local time, like Windows), starts the services from service files,
   restarts them when they stop, collects finished processes and shuts the
   system down. Also the commands:
     poweroff | reboot          ask process 1 to power off / restart
     vinit status               show the services
     vinit restart NAME         restart one service
     vinit stop NAME...         stop services until `vinit start` (vpower does this for the network while Wi-Fi is off)
     vinit start NAME...        start stopped services (one with a socket goes back to waiting for a connection)
     vinit launch APP           start an app from /usr/share/apps/APP.app, as the desktop shell does */
#define _GNU_SOURCE
#include "vinit.h"
#include "timezone.h"
#include "shutdown.h"
#include "../net/clock.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <libgen.h>
#include <linux/capability.h>
#include <linux/rtc.h>
#include <net/if.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/reboot.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STATUS "/run/vinit/status"
#define REQUEST "/run/vinit/request"
#define LAUNCH "/run/vinit/apps"
#define BOOT_STATE "/var/lib/vx/boot"

static int kmsg = -1;
static struct service sv[MAX_SERVICES];
static int nsv;
static int boot_confirmed;

void logmsg(const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = snprintf(buf, sizeof buf, "<6>vinit: ");
	vsnprintf(buf + n, sizeof buf - n, fmt, ap);
	va_end(ap);
	if (kmsg >= 0) write(kmsg, buf, strlen(buf));
	else fputs(buf + 3, stderr);
}

static long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* ---- commands (not process 1) ---------------------------------------- */

static int client(int argc, char **argv)
{
	const char *me = basename(argv[0]);
	if (!strcmp(me, "poweroff") || !strcmp(me, "reboot")) {
		if (kill(1, !strcmp(me, "poweroff") ? SIGUSR2 : SIGTERM)) { perror(me); return 1; }
		return 0;
	}
	if (argc >= 2 && !strcmp(argv[1], "status")) {
		FILE *f = fopen(STATUS, "r");
		if (!f) { fprintf(stderr, "vinit: no status (is vinit running?)\n"); return 1; }
		char line[256];
		while (fgets(line, sizeof line, f)) fputs(line, stdout);
		fclose(f);
		return 0;
	}
	if (argc >= 3 && (!strcmp(argv[1], "restart") || !strcmp(argv[1], "start") || !strcmp(argv[1], "stop"))) {
		char line[512];
		int n = snprintf(line, sizeof line, "%s", argv[1]);
		for (int i = 2; i < argc && n < (int)sizeof line - 70; i++) n += snprintf(line + n, sizeof line - (size_t)n, " %.63s", argv[i]);
		FILE *f = fopen(REQUEST, "w");
		if (!f || fprintf(f, "%s\n", line) < 0 || fclose(f) || kill(1, SIGHUP)) {
			perror("vinit");
			return 1;
		}
		return 0;
	}
	if (argc == 3 && !strcmp(argv[1], "launch")) {      /* ask process 1 to start an app, as the desktop shell does */
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		struct sockaddr_un a = { .sun_family = AF_UNIX };
		snprintf(a.sun_path, sizeof a.sun_path, "%s", LAUNCH);
		if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a)) { perror("vinit: launch socket"); return 1; }
		char req[100], ans[200];
		int n = snprintf(req, sizeof req, "launch %.80s\n", argv[2]);
		struct timeval tv = { 5, 0 };
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
		if (send(fd, req, (size_t)n, MSG_NOSIGNAL) < 0) { perror("vinit"); return 1; }
		ssize_t r = recv(fd, ans, sizeof ans - 1, 0);
		if (r <= 0) { fprintf(stderr, "vinit: no answer\n"); return 1; }
		ans[r] = 0;
		fputs(ans, stdout);
		return strncmp(ans, "ok", 2) ? 1 : 0;
	}
	fprintf(stderr, "usage: vinit status | vinit restart|start|stop NAME... | vinit launch APP | poweroff | reboot\n");
	return 2;
}

/* ---- early setup ------------------------------------------------------ */

static int write_text(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = write(fd, text, strlen(text));
	close(fd);
	return n == (ssize_t)strlen(text) ? 0 : -1;
}

/* Control groups for apps (milestone 9): /sys/fs/cgroup/apps holds one group per running app (made by vapp), with the
   CPU controller on so each app can be held to its CPU budget, and the compositor freezes and ends them there. */
static void cgroups(void)
{
	if (mount("cgroup2", "/sys/fs/cgroup", "cgroup2", MS_NOSUID | MS_NODEV | MS_NOEXEC, "nsdelegate") && errno != EBUSY) {
		logmsg("cgroup2: %s (apps run without budgets)\n", strerror(errno));
		return;
	}
	if (write_text("/sys/fs/cgroup/cgroup.subtree_control", "+cpu +pids")) logmsg("cgroup2: cannot turn on cpu and pids: %s\n", strerror(errno));
	mkdir("/sys/fs/cgroup/apps", 0755);
	if (write_text("/sys/fs/cgroup/apps/cgroup.subtree_control", "+cpu +pids")) logmsg("cgroup2 apps: %s\n", strerror(errno));
}

/* Devices apps may use (milestone 9): apps run as their own users. Without udev the kernel makes every device file root's
   only (0600), so the GPU's render nodes are given to the group "gpu".
   The screen (dri/card*) stays root's. The sound card is not given to apps: vaudio (the mixer) opens it, and apps reach it
   through vaudio's socket. */
static void app_devices(void)
{
	DIR *dir = opendir("/dev/dri");
	if (!dir) return;
	struct dirent *e;
	while ((e = readdir(dir))) {
		if (strncmp(e->d_name, "renderD", 7)) continue;
		char p[300];
		snprintf(p, sizeof p, "/dev/dri/%s", e->d_name);
		if (chown(p, 0, GPU_GID) || chmod(p, 0660)) logmsg("%s: %s\n", p, strerror(errno));
	}
	closedir(dir);
}

static void mounts(void)
{
	mkdir("/dev/pts", 0755);
	mkdir("/dev/shm", 01777);
	mount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "mode=0620,ptmxmode=0666");
	mount("shm", "/dev/shm", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
	if (access("/run/live", F_OK)) mount("run", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");   /* the installer stick brings its own */
	mount("tmp", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
	/* efivarfs is not mounted at startup: mounting it lists every UEFI
	   variable through the firmware, which is slow on some laptops. The
	   kernel trial-boot code mounts it when it needs it. */
	symlink("/proc/self/fd", "/dev/fd");
	symlink("/proc/self/fd/0", "/dev/stdin");
	symlink("/proc/self/fd/1", "/dev/stdout");
	symlink("/proc/self/fd/2", "/dev/stderr");
	mkdir("/run/vinit", 0755);
	cgroups();
	app_devices();
}

/* Kernel settings that the kernel leaves open by default. Voidix has no sysctl files; these few are set here, once.
   - dmesg_restrict: the kernel log holds every service's messages (names of Wi-Fi networks, addresses, what was started).
     Only root and vlog (which has the capability for it) may read it, not apps.
   - protected_*: the usual protections against a program being tricked through a link, a FIFO or a file that another user
     placed in a shared folder (/tmp, Downloads); every large distribution switches them on.
   - rcu_expedited: where the kernel must wait until every processor core has moved on, it asks them instead of waiting for the
     clock. Closing one input device took 13 to 60 ms that way, all 17 of the laptop 0.3 to 0.6 s; now 0.8 ms. Every program that
     looks at the keyboards does it (start-up, lock, unlock). At rest nothing changes: measured 2026-12-26. */
static void kernel_settings(void)
{
	static const char *const set[][2] = {
		{ "/proc/sys/kernel/dmesg_restrict", "1" },
		{ "/proc/sys/fs/protected_symlinks", "1" },
		{ "/proc/sys/fs/protected_hardlinks", "1" },
		{ "/proc/sys/fs/protected_fifos", "1" },
		{ "/proc/sys/fs/protected_regular", "1" },
		{ "/sys/kernel/rcu_expedited", "1" },
		{ "/proc/sys/vm/max_map_count", "1048576" },       /* large games and Proton need more than 65530 pieces of memory */
	};
	for (size_t i = 0; i < sizeof set / sizeof set[0]; i++)
		if (write_text(set[i][0], set[i][1])) logmsg("%s: %s\n", set[i][0], strerror(errno));
	/* The encrypted system partition: read 256 KB ahead instead of 128. Files are read a fifth faster from start to end and
	   programs start a little sooner; more than 512 made scattered reading slower (measured 2026-12-26). Not on the USB stick. */
	if (!access("/sys/block/dm-0/queue/read_ahead_kb", F_OK)) write_text("/sys/block/dm-0/queue/read_ahead_kb", "256");
}

/* The hardware clock holds UK local time (decided 2026-10-15, as Windows
   does). The kernel read it as UTC at boot; set the real time and tell the
   kernel the clock is local, so any later write keeps local time. */
static void set_clock(void)
{
	time_t t = (time_t)-1;
	int fd = open("/dev/rtc0", O_RDONLY | O_CLOEXEC);
	if (fd < 0) logmsg("no hardware clock\n");
	else {
		struct rtc_time rt;
		int r = ioctl(fd, RTC_RD_TIME, &rt);
		close(fd);
		if (r) logmsg("cannot read the hardware clock\n");
		else {
			struct tm tm = { .tm_sec = rt.tm_sec, .tm_min = rt.tm_min, .tm_hour = rt.tm_hour,
					 .tm_mday = rt.tm_mday, .tm_mon = rt.tm_mon, .tm_year = rt.tm_year, .tm_isdst = -1 };
			t = mktime(&tm);
			if (t != (time_t)-1) {
				struct timezone tz = { .tz_minuteswest = (int)(-tm.tm_gmtoff / 60), .tz_dsttime = 0 };
				settimeofday(NULL, &tz);   /* first call: marks the clock as local time */
			}
		}
	}
	/* Never earlier than the last time vtime checked, nor than this build (net/clock.h): a reset hardware
	   clock made every certificate look "not valid yet" and stopped DNS and vtime both (2026-12-15). */
	long long floor = clock_floor(), saved = clock_saved();
	if (saved > floor) floor = saved;
	const char *from = "hardware clock, UK local time";
	if (t == (time_t)-1 || (long long)t < floor) {
		if (t != (time_t)-1) {
			char was[64];
			struct tm w;
			localtime_r(&t, &w);
			strftime(was, sizeof was, "%d %B %Y %H:%M:%S", &w);
			logmsg("the hardware clock says %s, before the last known time: using that until vtime checks it\n", was);
		}
		t = (time_t)floor;
		from = saved == floor ? "last time vtime checked, not exact" : "build time, not exact";
		int g = open(CLOCK_GUESSED, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		if (g >= 0) close(g);
	}
	struct timeval tv = { .tv_sec = t };
	if (settimeofday(&tv, NULL)) logmsg("cannot set the time: %s\n", strerror(errno));
	struct tm tm;
	localtime_r(&t, &tm);
	char s[64];
	strftime(s, sizeof s, "%A %d %B %Y %H:%M:%S %Z", &tm);
	logmsg("time %s (%s)\n", s, from);
}

static void hostname(void)
{
	FILE *f = fopen("/etc/hostname", "r");      /* the user's own name, if any */
	char name[65];
	if (f && fgets(name, sizeof name, f)) {
		name[strcspn(name, " \t\n")] = 0;
		if (name[0]) sethostname(name, strlen(name));
	}
	if (f) fclose(f);
}

static void loopback_up(void)
{
	int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (s < 0) return;
	struct ifreq ifr = { 0 };
	snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "lo");
	if (ioctl(s, SIOCGIFFLAGS, &ifr) == 0) {
		ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
		ioctl(s, SIOCSIFFLAGS, &ifr);
	}
	close(s);
}

/* ---- services ---------------------------------------------------------- */

static const char *state_name(int s)
{
	static const char *n[] = { "waiting", "running", "restarting", "stopped", "disabled", "on demand" };
	return n[s];
}

static void write_status(void)
{
	FILE *f = fopen(STATUS ".new", "w");
	if (!f) return;
	fprintf(f, "%-16s %-10s %7s %8s  %s\n", "SERVICE", "STATE", "PID", "RESTARTS", "ABOUT");
	for (int i = 0; i < nsv; i++) {
		struct service *s = &sv[i];
		fprintf(f, "%-16s %-10s %7d %8u  %s\n", s->name, state_name(s->state),
			s->state == S_RUNNING ? s->pid : 0, s->restarts, s->about);
	}
	fclose(f);
	rename(STATUS ".new", STATUS);
}

static void keep_caps(uint64_t caps)
{
	struct __user_cap_header_struct h = { .version = _LINUX_CAPABILITY_VERSION_3 };
	struct __user_cap_data_struct d[2] = { 0 };
	d[0].effective = d[0].permitted = d[0].inheritable = (uint32_t)caps;
	d[1].effective = d[1].permitted = d[1].inheritable = (uint32_t)(caps >> 32);
	if (syscall(SYS_capset, &h, d)) { perror("capset"); _exit(126); }
	for (int b = 0; b < 64; b++)
		if (caps & (1ULL << b) && prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, b, 0, 0)) {
			perror("ambient capability");
			_exit(126);
		}
}

static void child(struct service *s, int out)
{
	sigset_t all;
	sigfillset(&all);
	sigprocmask(SIG_UNBLOCK, &all, NULL);
	setsid();
	int null = open("/dev/null", O_RDWR | O_CLOEXEC);
	dup2(null, 0);
	dup2(out, 1);
	dup2(out, 2);
	struct passwd *pw = getpwnam(s->user);
	if (!pw) { fprintf(stderr, "unknown user %s\n", s->user); _exit(127); }
	for (int i = 0; i < s->nstate_dirs; i++) {
		char tmp[sizeof s->state_dir[0]];
		snprintf(tmp, sizeof tmp, "%s", s->state_dir[i]);
		for (char *q = tmp + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(tmp, 0755); *q = '/'; }
		mkdir(tmp, 0750);
		if (lchown(tmp, pw->pw_uid, pw->pw_gid)) { perror("state-dir"); _exit(126); }
	}
	for (int i = 0; i < s->ndevices; i++)
		if (chown(s->devices[i], pw->pw_uid, pw->pw_gid) || chmod(s->devices[i], 0600))
			fprintf(stderr, "device %s: %s\n", s->devices[i], strerror(errno));
	if (chdir(pw->pw_dir)) chdir("/");
	if (s->sock_fd >= 0) {                      /* the socket vinit listens on goes to the service as descriptor 3 (LISTEN_FDS=1) */
		if (s->sock_fd == 3) fcntl(3, F_SETFD, 0);
		else if (dup2(s->sock_fd, 3) < 0) { perror("socket"); _exit(126); }
	}
	char home[300], user[64], shell[300], gen[64];
	snprintf(home, sizeof home, "HOME=%s", pw->pw_dir);
	snprintf(user, sizeof user, "USER=%s", pw->pw_name);
	snprintf(shell, sizeof shell, "SHELL=%s", pw->pw_shell);
	snprintf(gen, sizeof gen, "VOIDIX_GENERATION=%s", getenv("VOIDIX_GENERATION") ? getenv("VOIDIX_GENERATION") : "?");
	char *env[] = { "PATH=/usr/bin", "LANG=en_GB.UTF-8", (char *)timezone_env(), home, user, shell, gen, "LISTEN_FDS=1", NULL };
	if (s->sock_fd < 0) env[7] = NULL;
	if (pw->pw_uid != 0) {
		if (s->caps) prctl(PR_SET_KEEPCAPS, 1, 0, 0, 0);
		if (setgroups((size_t)s->ngroups, s->groups) || setgid(pw->pw_gid) || setuid(pw->pw_uid)) { perror("switch user"); _exit(126); }
		if (s->caps) keep_caps(s->caps);
		prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	}
	char cmd[sizeof s->run], *argv[32];
	memcpy(cmd, s->run, sizeof cmd);
	split_args(cmd, argv, 32);
	execve(argv[0], argv, env);
	fprintf(stderr, "cannot run %s: %s\n", argv[0], strerror(errno));
	_exit(127);
}

static int append_line(const char *path, const char *line)
{
	int fd = open(path, O_RDWR | O_APPEND | O_CLOEXEC);
	if (fd < 0) return -1;
	char last = '\n';
	off_t end = lseek(fd, 0, SEEK_END);
	if (end > 0) pread(fd, &last, 1, end - 1);
	int ok = (last == '\n' || write(fd, "\n", 1) == 1) && write(fd, line, strlen(line)) == (ssize_t)strlen(line);
	fsync(fd);
	close(fd);
	return ok ? 0 : -1;
}

/* A service user that doesn't exist yet (a service added by an update) is
   created: the next free number from 100 up, no password, no login. */
static void ensure_user(const char *name)
{
	if (!name[0] || getpwnam(name)) return;
	for (const char *c = name; *c; c++)
		if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-')) {
			logmsg("not creating user with odd name %s\n", name);
			return;
		}
	unsigned id = 100;
	struct passwd *p;
	setpwent();
	while ((p = getpwent())) if (p->pw_uid >= id && p->pw_uid < 1000) id = p->pw_uid + 1;
	endpwent();
	struct group *g;
	setgrent();
	while ((g = getgrent())) if (g->gr_gid >= id && g->gr_gid < 1000) id = g->gr_gid + 1;
	endgrent();
	if (id >= 1000) { logmsg("no free number for user %s\n", name); return; }
	char line[256];
	snprintf(line, sizeof line, "%s:x:%u:%u:Voidix service:/var/empty:/usr/bin/false\n", name, id, id);
	if (append_line("/etc/passwd", line)) { logmsg("cannot add user %s: %s\n", name, strerror(errno)); return; }
	snprintf(line, sizeof line, "%s:x:%u:\n", name, id);
	if (append_line("/etc/group", line)) logmsg("cannot add group %s: %s\n", name, strerror(errno));
	logmsg("created user %s (%u)\n", name, id);
}

/* `socket-link =`: a link to the socket (the X server's usual place, /tmp/.X11-unix/X0, for programs that only know that). The
   folder must be root's and closed to others: /tmp is open to everyone, and a folder someone else made there first could hold
   a socket of theirs under that name. (/tmp is new at every start, so vinit is there first.) */
static void socket_link(struct service *s)
{
	char dir[sizeof s->sock_link];
	snprintf(dir, sizeof dir, "%s", s->sock_link);
	*strrchr(dir, '/') = 0;
	for (char *q = dir + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(dir, 0755); *q = '/'; }
	mkdir(dir, 0755);
	struct stat st;
	if (lstat(dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid != 0 || (st.st_mode & 022)) {
		logmsg("%s: %s is not a folder of root's: no link to the socket\n", s->name, dir);
		return;
	}
	unlink(s->sock_link);
	if (symlink(s->socket, s->sock_link)) logmsg("%s: cannot make %s: %s\n", s->name, s->sock_link, strerror(errno));
}

/* A service with `socket =`: listen on its socket now; the service itself starts on the first connection. Its user is made
   now if it is new (other programs may look for it before the first connection: vcomp recognises Xwayland by its user). */
static int socket_listen(struct service *s)
{
	ensure_user(s->user);
	char dir[sizeof s->socket];
	snprintf(dir, sizeof dir, "%s", s->socket);
	char *slash = strrchr(dir, '/');
	if (slash) *slash = 0;
	for (char *q = dir + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(dir, 0755); *q = '/'; }
	mkdir(dir, 0755);
	unlink(s->socket);
	int fd = socket(AF_UNIX, s->sock_type | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", s->socket);
	mode_t old = umask(0);
	int r = fd >= 0 ? bind(fd, (struct sockaddr *)&a, sizeof a) : -1;
	umask(old);
	if (r || (s->sock_gid && chown(s->socket, 0, s->sock_gid)) || chmod(s->socket, s->sock_mode) || listen(fd, 16)) {
		logmsg("%s: cannot listen on %s: %s\n", s->name, s->socket, strerror(errno));
		if (fd >= 0) close(fd);
		return -1;
	}
	s->sock_fd = fd;
	if (s->sock_link[0]) socket_link(s);
	return 0;
}

static void start(struct service *s)
{
	int p[2];
	ensure_user(s->user);
	if (pipe2(p, O_CLOEXEC)) { logmsg("pipe: %s\n", strerror(errno)); return; }
	pid_t pid = fork();
	if (pid < 0) { close(p[0]); close(p[1]); logmsg("fork: %s\n", strerror(errno)); return; }
	if (pid == 0) child(s, p[1]);
	close(p[1]);
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	s->out = p[0];
	s->pid = pid;
	s->state = S_RUNNING;
	s->started_ms = now_ms();
	s->kill_at_ms = 0;
	s->buflen = 0;
	logmsg("started %s (process %d)\n", s->name, pid);
	write_status();
}

static int find(const char *name)
{
	for (int i = 0; i < nsv; i++) if (!strcmp(sv[i].name, name)) return i;
	return -1;
}

/* Start every waiting service whose needs have been started. */
static void start_ready(void)
{
	for (int round = 0; round < nsv; round++) {
		int any = 0;
		for (int i = 0; i < nsv; i++) {
			struct service *s = &sv[i];
			if (s->state != S_WAITING) continue;
			int ok = 1;
			for (int k = 0; k < s->nneeds; k++) {
				int j = find(s->needs[k]);
				if (j >= 0 && sv[j].state == S_WAITING) ok = 0;
			}
			if (!ok) continue;
			if (s->only_if[0] && access(s->only_if, F_OK)) {
				logmsg("%s: not started (no %s); `vinit restart %s` starts it\n", s->name, s->only_if, s->name);
				s->state = S_STOPPED;
				write_status();
				any = 1;
				continue;
			}
			if (s->socket[0]) {                 /* started later, by the first connection */
				if (socket_listen(s) == 0) {
					s->state = S_SOCKET;
					logmsg("%s: starts on the first connection to %s\n", s->name, s->socket);
				} else s->state = S_STOPPED;
				write_status();
				any = 1;
				continue;
			}
			start(s);
			any = 1;
		}
		if (!any) break;
	}
}

static void forward_output(struct service *s, int final)
{
	/* At most 128 KB at a time (a full pipe is 64, so nothing of a service that ended is missed): a service that never stops
	   printing must not keep process 1 from the other services, from starting apps or from shutting down. */
	for (size_t got = 0; got < 128 * 1024;) {
		ssize_t r = read(s->out, s->buf + s->buflen, sizeof s->buf - 1 - s->buflen);
		if (r > 0) { s->buflen += r; got += (size_t)r; }
		char *nl;
		while ((nl = memchr(s->buf, '\n', s->buflen)) || s->buflen == sizeof s->buf - 1 || (final && s->buflen && r <= 0)) {
			size_t len = nl ? (size_t)(nl - s->buf) : s->buflen;
			char line[sizeof s->buf + 96];
			/* the kernel log refuses a record over about 1000 bytes: a longer line is cut, not lost */
			int n = snprintf(line, sizeof line, "<6>%s[%d]: %.*s\n", s->name, s->pid, len > 900 ? 900 : (int)len, s->buf);
			if (kmsg >= 0) write(kmsg, line, n);
			size_t used = nl ? len + 1 : len;
			memmove(s->buf, s->buf + used, s->buflen - used);
			s->buflen -= used;
		}
		if (r <= 0) break;
	}
}

#define KERNEL_TRIAL "/var/lib/voidix/kernel-trial"
#ifndef AGAIN_S
#define AGAIN_S 15                     /* how long kernel_again waits at most, in seconds (tests: shorter) */
#endif

static pid_t run_vupdate(const char *what)
{
	pid_t pid = fork();
	if (pid) return pid;                             /* (its end is collected like that of every process without a parent) */
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	setsid();
	int nul = open("/dev/null", O_RDWR), log = open("/dev/kmsg", O_WRONLY);
	dup2(nul, 0);
	dup2(log >= 0 ? log : nul, 1);
	dup2(log >= 0 ? log : nul, 2);
	syscall(SYS_close_range, 3u, ~0u, 0u);
	execl("/usr/bin/vupdate", "vupdate", what, (char *)NULL);
	_exit(127);
}

/* This start had a new kernel on trial, or should have had: vupdate keeps it or drops it, once. And on a PC, whose kernel has only the
 * drivers of its own parts, it looks whether a part was changed while the PC was off (a few ms, then it ends). */
static void check_kernel(void)
{
	if (!access(KERNEL_TRIAL, F_OK) || !access("/var/lib/voidix/pc/modules", F_OK)) run_vupdate("started");
}

/* At the end of a start that worked: if vupdate was not done with a new kernel yet, the next start tries that kernel again. It only
 * writes to the firmware's boot menu. Called when no other process is left, so nothing else is at work on the kernel. */
static void kernel_again(void)
{
	if (access(KERNEL_TRIAL, F_OK)) return;
	pid_t pid = run_vupdate("again");
	if (pid <= 0) return;
	for (int i = 0; i < AGAIN_S * 100; i++) {        /* a second or two from a slow disk; the limit is for one that hangs */
		if (waitpid(pid, NULL, WNOHANG) == pid) return;
		usleep(10000);
	}
	logmsg("vupdate again did not end in %d s (ended now)\n", AGAIN_S);
	kill(-1, SIGKILL);
	stop_wait_gone(10);
}

/* This start worked: the next ones do not go back to the version before (core/vunlock counts the starts, pick_generation). */
static void record_boot(void)
{
	FILE *f = fopen(BOOT_STATE, "r");
	if (!f) { boot_confirmed = 1; return; }
	char lines[16][128];
	int n = 0;
	while (n < 16 && fgets(lines[n], sizeof lines[n], f)) n++;
	fclose(f);
	FILE *o = fopen(BOOT_STATE ".new", "w");
	if (!o) {                        /* cannot record it: say so once, and do not try again in a loop */
		logmsg("cannot record the successful boot in %s: %s\n", BOOT_STATE, strerror(errno));
		boot_confirmed = 1;
		return;
	}
	for (int i = 0; i < n; i++) {
		if (!strncmp(lines[i], "tries", 5)) fprintf(o, "tries = 0\n");
		else fputs(lines[i], o);
	}
	fflush(o);
	fsync(fileno(o));
	fclose(o);
	rename(BOOT_STATE ".new", BOOT_STATE);
	boot_confirmed = 1;
	logmsg("boot confirmed: generation %s works\n", getenv("VOIDIX_GENERATION") ? getenv("VOIDIX_GENERATION") : "?");
}

static void confirm_boot(void)
{
	check_kernel();
	record_boot();
}

static void exited(struct service *s, int status)
{
	if (s->out >= 0) { forward_output(s, 1); close(s->out); s->out = -1; }
	long long ran = now_ms() - s->started_ms;
	if (WIFEXITED(status)) logmsg("%s stopped (exit code %d) after %lld s\n", s->name, WEXITSTATUS(status), ran / 1000);
	else logmsg("%s stopped (signal %d) after %lld s\n", s->name, WTERMSIG(status), ran / 1000);
	s->pid = 0;
	if (s->restart_once && !s->held) {                 /* `vinit restart` of a service that is otherwise not restarted */
		s->restart_once = 0;
		start(s);
		return;
	}
	if (s->socket[0] && s->sock_fd >= 0) {              /* a socket service: wait for the next connection (not at once after a quick failure) */
		if (s->held) { s->state = S_STOPPED; write_status(); return; }
		long long delay = 0;
		if (ran > 10000) s->fails = 0;
		else { delay = 1000LL << (s->fails < 5 ? s->fails : 5); if (delay > 30000) delay = 30000; s->fails++; }
		s->sock_after_ms = now_ms() + delay;
		s->state = S_SOCKET;
		write_status();
		return;
	}
	if (!s->restart || s->held) { s->state = S_STOPPED; write_status(); return; }
	/* Restart: quickly if it ran a while, otherwise back off 1, 2, 4 ... 30 s. */
	if (ran > 10000) s->fails = 0;
	long long delay = ran > 10000 ? 200 : 1000LL << (s->fails < 5 ? s->fails : 5);
	if (delay > 30000) delay = 30000;
	s->fails++;
	s->restarts++;
	s->state = S_BACKOFF;
	s->retry_at_ms = now_ms() + delay;
	write_status();
}

/* Ask a running service to end (SIGTERM to its whole session); if it is still there 5 s later the main loop ends it
   (SIGKILL), so a stuck service cannot ignore `vinit stop` or `vinit restart`. */
#define END_GRACE_MS 5000
static void ask_to_end(struct service *s)
{
	kill(-s->pid, SIGTERM);
	s->kill_at_ms = now_ms() + END_GRACE_MS;
}

static void handle_request(void)
{
	FILE *f = fopen(REQUEST, "r");
	if (!f) return;
	char line[512], cmd[32] = "";
	if (fgets(line, sizeof line, f)) {
		char *save = NULL, *t = strtok_r(line, " \t\n", &save);
		if (t) snprintf(cmd, sizeof cmd, "%s", t);
		while ((t = strtok_r(NULL, " \t\n", &save))) {
			int i = find(t);
			if (i < 0) { logmsg("%s: no service %s\n", cmd, t); continue; }
			struct service *s = &sv[i];
			if (!strcmp(cmd, "restart")) {
				s->held = 0;
				if (s->state == S_RUNNING) { s->fails = 0; s->restart_once = 1; ask_to_end(s); }
				else if (s->state != S_DISABLED) { s->fails = 0; start(s); }
			} else if (!strcmp(cmd, "stop")) {
				s->held = 1;
				if (s->state == S_RUNNING) { logmsg("stopping %s (on request)\n", s->name); ask_to_end(s); }
				else if (s->state == S_BACKOFF || s->state == S_SOCKET) { s->state = S_STOPPED; write_status(); }
			} else if (!strcmp(cmd, "start")) {
				s->held = 0;
				if (s->state == S_RUNNING || s->state == S_DISABLED || s->state == S_SOCKET) continue;
				s->fails = 0;
				if (s->socket[0] && s->sock_fd >= 0) {      /* a socket service goes back to waiting for a connection */
					s->sock_after_ms = 0;
					s->state = S_SOCKET;
					write_status();
				} else start(s);
			} else logmsg("unknown request %s\n", cmd);
		}
	}
	fclose(f);
	unlink(REQUEST);
}

static void reap(void)
{
	int st;
	pid_t pid;
	while ((pid = waitpid(-1, &st, WNOHANG)) > 0)
		for (int i = 0; i < nsv; i++)
			if (sv[i].pid == pid && sv[i].state == S_RUNNING) exited(&sv[i], st);
}

/* Apps the compositor froze (not visible) cannot act on SIGTERM until they are thawed: without this every shutdown with
   a frozen app would wait the whole 5 s. */
static void thaw_apps(void)
{
	DIR *dir = opendir("/sys/fs/cgroup/apps");
	if (!dir) return;
	struct dirent *e;
	while ((e = readdir(dir))) {
		if (e->d_name[0] == '.' || e->d_type != DT_DIR) continue;
		char p[400];
		snprintf(p, sizeof p, "/sys/fs/cgroup/apps/%s/cgroup.freeze", e->d_name);
		write_text(p, "0");
	}
	closedir(dir);
}

/* by_click: asked for with a click in the desktop (lib/shutdown.h). Without that, a start that was ended before boot-ok-after counts
   as failed, and so does a new kernel that vupdate had not decided on yet. */
static void shutdown_all(int how, int by_click)
{
	logmsg("%s\n", how == RB_POWER_OFF ? "powering off" : "restarting");
	if (by_click && !boot_confirmed) record_boot();
	for (int i = nsv - 1; i >= 0; i--) {
		sv[i].restart = 0;
		if (sv[i].state == S_RUNNING) kill(-sv[i].pid, SIGTERM);
	}
	thaw_apps();
	kill(-1, SIGTERM);                     /* everything else too */
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	if (!stop_wait_gone(50)) {             /* up to 5 s (stop.c) */
		stop_log_left("5 s after being asked to end (ended now)");
		kill(-1, SIGKILL);
		if (!stop_wait_gone(10)) stop_log_left("after being ended");   /* they must be gone before the disk goes read-only */
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	logmsg("ending the processes took %ld ms\n", (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000));
	if (by_click) kernel_again();
	sync();
	if (mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL)) logmsg("read-only remount: %s\n", strerror(errno));
	sync();
	reboot(how);
}

static void handle_signals(int sfd)
{
	struct signalfd_siginfo si;
	while (read(sfd, &si, sizeof si) == sizeof si) {
		int by_click = si.ssi_code == SI_QUEUE && si.ssi_int == SHUTDOWN_BY_CLICK;
		switch (si.ssi_signo) {
		case SIGCHLD: reap(); break;
		case SIGUSR2: shutdown_all(RB_POWER_OFF, by_click); break;
		case SIGTERM: case SIGINT: shutdown_all(RB_AUTOBOOT, by_click); break;
		case SIGHUP: handle_request(); break;
		}
	}
}

int main(int argc, char **argv)
{
	if (getpid() != 1) return client(argc, argv);

	/* Without a kernel console, process 1 starts with no stdin/stdout/stderr:
	   fill 0-2 with /dev/null first so the log descriptor is not one of them. */
	int null = open("/dev/null", O_RDWR);
	if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); if (null > 2) close(null); }
	kmsg = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	logmsg("starting (generation %s)\n", getenv("VOIDIX_GENERATION") ? getenv("VOIDIX_GENERATION") : "?");
	umask(022);
	setenv("TZ", timezone_env() + 3, 1);
	tzset();
	long long t0 = now_ms();
	mounts();
	kernel_settings();
	long long t1 = now_ms();
	set_clock();
	logmsg("timing: mounts %lld ms, clock %lld ms\n", t1 - t0, now_ms() - t1);
	hostname();
	loopback_up();

	sigset_t mask;
	sigemptyset(&mask);
	int sigs[] = { SIGCHLD, SIGTERM, SIGINT, SIGUSR1, SIGUSR2, SIGHUP, SIGPIPE };
	for (size_t i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaddset(&mask, sigs[i]);
	sigprocmask(SIG_BLOCK, &mask, NULL);
	int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);

	int lfd = launch_listen(LAUNCH, NULL);
	if (lfd < 0) logmsg("launch socket: %s\n", strerror(errno));

	nsv = services_load(sv, MAX_SERVICES);
	logmsg("%d services\n", nsv);
	start_ready();

	for (;;) {
		struct pollfd p[2 * MAX_SERVICES + 2 + 8];
		struct service *who[2 * MAX_SERVICES + 2 + 8];
		char is_sock[2 * MAX_SERVICES + 2 + 8] = { 0 };
		int n = 0;
		p[n++] = (struct pollfd){ .fd = sfd, .events = POLLIN };
		int lslot = -1;
		if (lfd >= 0 && !launch_full()) { lslot = n; p[n++] = (struct pollfd){ .fd = lfd, .events = POLLIN }; }
		long long next = -1, now = now_ms();
		for (int i = 0; i < nsv; i++) {
			struct service *s = &sv[i];
			if (s->out >= 0) { who[n] = s; p[n++] = (struct pollfd){ .fd = s->out, .events = POLLIN }; }
			long long due = -1;
			if (s->state == S_SOCKET) {                  /* waiting for the first connection (after a quick failure: not before sock_after_ms) */
				if (now >= s->sock_after_ms) { who[n] = s; is_sock[n] = 1; p[n++] = (struct pollfd){ .fd = s->sock_fd, .events = POLLIN }; }
				else due = s->sock_after_ms;
			}
			if (s->state == S_BACKOFF) due = s->retry_at_ms;
			if (s->state == S_RUNNING && s->boot_ok_after && !boot_confirmed)
				due = s->started_ms + s->boot_ok_after * 1000LL;
			if (s->state == S_RUNNING && s->kill_at_ms && (due < 0 || s->kill_at_ms < due)) due = s->kill_at_ms;
			if (due >= 0 && (next < 0 || due < next)) next = due;
		}
		int nfirst_launch = n;
		n += launch_pollfds(p + n, 8);
		long long ld = launch_deadline();
		if (ld >= 0 && (next < 0 || ld < next)) next = ld;
		int timeout = next < 0 ? -1 : (next > now ? (int)(next - now) : 0);
		poll(p, n, timeout);
		launch_events();
		launch_timeouts(now_ms());
		n = nfirst_launch;

		for (int i = 1; i < n; i++) {
			if (i == lslot) { if (p[i].revents & POLLIN) launch_serve(lfd); continue; }
			if (is_sock[i]) {
				if ((p[i].revents & POLLIN) && who[i]->state == S_SOCKET) { start(who[i]); }
				continue;
			}
			if (p[i].revents & POLLIN) forward_output(who[i], 0);
			else if (p[i].revents & (POLLHUP | POLLERR)) {   /* it closed its output but runs on: stop watching it */
				forward_output(who[i], 1);
				close(who[i]->out);
				who[i]->out = -1;
			}
		}
		handle_signals(sfd);
		now = now_ms();
		for (int i = 0; i < nsv; i++) {
			struct service *s = &sv[i];
			if (s->state == S_BACKOFF && now >= s->retry_at_ms) start(s);
			if (s->state == S_RUNNING && s->kill_at_ms && now >= s->kill_at_ms) {
				logmsg("%s did not end when asked: ending it\n", s->name);
				kill(-s->pid, SIGKILL);
				s->kill_at_ms = 0;
			}
			if (s->state == S_RUNNING && s->boot_ok_after && !boot_confirmed &&
			    now >= s->started_ms + s->boot_ok_after * 1000LL) confirm_boot();
		}
	}
}
