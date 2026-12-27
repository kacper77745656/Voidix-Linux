/* vapp: starts one desktop app the way milestone 9 decided. Run by vinit (as root, for the desktop
   shell) instead of the app itself: `vapp ID`, with file descriptor 3 as the error pipe vinit waits on (silence = started).

   Every app:
     - runs as its own user (one user number per app, kept in /var/lib/voidix/apps/uids), never as root;
     - runs in its own control group /sys/fs/cgroup/apps/ID: at most half the processor (cpu.max 4 of 8 cores, lib/cpu_budget.h; none for one of
       Voidix's own root apps whose .app file says `cpu = all`: the Terminal app, 2026-11-14; none for a game, `cpu = game`, except in
       Power Saver, 2026-12-25); the
       compositor freezes the group while all its windows are minimised (or the screen is away) and ends the whole group 5 s after its last window closed;
     - keeps its settings in its own folder ~/.apps/ID; all apps share ~/Downloads.
   An app on the trusted list (Voidix's own apps: the files in /usr/share/voidix/trusted.d, plus /etc/voidix/trusted) runs like that
   but without the sandbox, and with the user's home folder as its own: its mount namespace shows the
   files that are root's as the app's (an idmapped mount, see home_view), except the private folders of other apps. Every other app runs in a sandbox: its own mount, process, IPC and host-name namespaces, a fresh
   root holding only /usr (read-only), a few /etc files written for it (plus the app's own from /usr/share/voidix/app-etc/ID), the devices it needs (the GPU's render node; no
   sound card at all: its sound goes through the one socket of the mixer vaudio, and microphone access is gated by vaudio), /sys read-only, its own /tmp, /run and /var, its folder as
   /home/app and ~/Downloads as /home/app/Downloads. If the internet was not allowed for it (/etc/voidix/network, asked by
   the shell at its first start) it also gets its own empty network: nothing to connect to.
   Voidix's own apps that must change the system's or the user's files (Settings, the files app) say `user = root` in their
   .app file and then run as root; only the apps named in /usr/share/voidix/trusted.d (the packages') may do that, never the user's own
   /etc/voidix/trusted list. They still have their own control group (CPU budget, freezing, ending) and no sandbox.
   X11 apps: an app whose .app file says `x11 = yes` is put in the group x11, which
   alone may use the X server's socket (/run/xwayland/X0; vinit starts Xwayland on the first connection), and gets DISPLAY=:0.
   In a sandbox the socket is passed in as /tmp/.X11-unix/X0 (the usual place); outside one, vinit's link of the same name is
   used. Every other app cannot reach the X server, trusted or not. (":0" makes X11 programs try an abstract socket of that
   name first, which any program on the host network could take; vcomp holds that name so that none can.)
   `vapp ID FILE` starts the app with one more argument, the path of a file for it to open (the files app's "open with"):
   for an app that is already running (and cannot take a second start: no `join = yes`) it refuses instead of ending it.

   Starting an app that is already running: an app whose description says `join = yes` gets the second command inside the
   running sandbox. For every other app (LibreWolf: a second copy cannot reach the first without D-Bus and only fights it over
   the profile) the old copy is ended and a fresh one started. The shell only asks to start an app that has no window, so the
   old copy is one that is closing (the 5 seconds after its last window) or a leftover.
   Two starts of the same app at the same moment are taken one after the other (a lock per app in /run/vapp).

   While Power Saver is on (the flag file /run/vpower/saver, made by vpower) an app's processor budget is 2 cores' worth, not 4, and a game's too.

   For tests: VAPP_CGROUP (default /sys/fs/cgroup/apps), VAPP_SAVER (the flag file), VAPP_STATE (default /var/lib/voidix/apps), VAPP_HOME (default:
   root's home from /etc/passwd), VAPP_APPS (default /usr/share/apps), VAPP_ADDONS (default /var/apps). */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/bpf.h>
#include <net/if.h>
#include <poll.h>
#include <pwd.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "cpu_budget.h"
#include "timezone.h"

#define APPS_GID 20000                  /* the group that owns ~/Downloads (shared by all apps) */
#define GPU_GID 19999                   /* the GPU's drawing devices (every app; Xwayland too). The same numbers as in vinit.h */
#define X11_GID 19998                   /* the X server's socket (apps with x11 = yes) */
#define X11_SOCKET "/run/xwayland/X0"
#define UID_FIRST 20001
#define UID_LAST 29999
#define CPU_ALL "max 100000"
#define PIDS_MAX "4096"                 /* processes and threads per app: far above what a browser uses, stops a fork bomb */
#define LOG_MAX (4 * 1024 * 1024)       /* an app's log in /run (memory) is started again when it reaches this */
#define LOG_PIPE_FD 100                 /* where a sandbox's first process keeps the writing end of its log pipe (for joiners) */

static const char *cg_root = "/sys/fs/cgroup/apps";
static const char *saver_flag = "/run/vpower/saver";   /* exists while Power Saver is on (vpower) */
static const char *state_dir = "/var/lib/voidix/apps";
static const char *apps_dir = "/usr/share/apps";
static const char *addons_dir = "/var/apps";   /* what the Apps app installed: ID.app and the folder ID (2026-12-24) */
static int errfd = 3;
static int logfd = -1;                  /* /run/vapp/ID.log, opened outside the sandbox */
static int outfd = -1;                  /* where the app's output goes: the log itself, or (in a sandbox) a pipe to the sandbox's
                                           first process, which copies it into the log and keeps the log small */
static int lockfd = -1;                 /* /run/vapp/ID.lock, held while this start is being made (one start at a time per app) */

/* ---- small helpers -------------------------------------------------------------------------------------------------- */

static void fail(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
static void fail(const char *fmt, ...)
{
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (errfd >= 0) (void)!write(errfd, b, strlen(b));
	fprintf(stderr, "vapp: %s\n", b);
	_exit(127);
}

static int valid_id(const char *s)
{
	size_t n = strlen(s);
	if (!n || n > 63 || s[0] == '.') return 0;
	for (size_t i = 0; i < n; i++)
		if (!(isalnum((unsigned char)s[i]) || s[i] == '-' || s[i] == '_' || s[i] == '.')) return 0;
	return 1;
}

static void trim(char *s)
{
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
	char *p = s;
	while (*p && isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

static int write_file(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = write(fd, text, strlen(text));
	close(fd);
	return n == (ssize_t)strlen(text) ? 0 : -1;
}

static int put_file(const char *path, const char *text, mode_t mode)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
	if (fd < 0) return -1;
	ssize_t n = write(fd, text, strlen(text));
	close(fd);
	return n == (ssize_t)strlen(text) ? 0 : -1;
}

static int copy_file(const char *from, const char *to)
{
	char buf[8192];
	int in = open(from, O_RDONLY | O_CLOEXEC);
	if (in < 0) return -1;
	int out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (out < 0) { close(in); return -1; }
	ssize_t n;
	int ok = 0;
	while ((n = read(in, buf, sizeof buf)) > 0)
		if (write(out, buf, (size_t)n) != n) { ok = -1; break; }
	close(in);
	close(out);
	return ok;
}

/* Does a list file name this app? One app id per line; '#' starts a comment. */
static int listed_in(const char *path, const char *id)
{
	FILE *f = fopen(path, "re");
	if (!f) return 0;
	char line[256];
	int yes = 0;
	while (!yes && fgets(line, sizeof line, f)) {
		char *h = strchr(line, '#');
		if (h) *h = 0;
		for (char *t = strtok(line, " \t\r\n"); t; t = strtok(NULL, " \t\r\n"))
			if (!strcmp(t, id)) { yes = 1; break; }
	}
	fclose(f);
	return yes;
}

/* Is the app named by one of the packages (the files in /usr/share/voidix/trusted.d)? */
static int package_trusted(const char *id)
{
	DIR *d = opendir("/usr/share/voidix/trusted.d");
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.') continue;
			char p[512];
			snprintf(p, sizeof p, "/usr/share/voidix/trusted.d/%s", e->d_name);
			if (listed_in(p, id)) { closedir(d); return 1; }
		}
		closedir(d);
	}
	return 0;
}

static const char *net_etc = "/etc/voidix";            /* VAPP_NET_ETC: for tests, where "trusted", "network" and "ID-host-network" are */
static const char *net_trusted_path(void)             /* /etc/voidix/trusted (net_etc/trusted in tests) */
{
	static char p[300];
	snprintf(p, sizeof p, "%s/trusted", net_etc);
	return p;
}

static int trusted(const char *id)
{
	return package_trusted(id) || listed_in(net_trusted_path(), id);
}

/* The internet decision for an app: /etc/voidix/network has lines "ID allow", "ID local" or "ID deny" (the last one counts).
   "local" is the home network only: see loopback_filter. */

/* What /etc/voidix/network says about the app: 1 allow, 2 local, 0 deny, -1 nothing (the last line for the app counts). */
static int net_state(const char *id)
{
	char np[300];
	snprintf(np, sizeof np, "%s/network", net_etc);
	FILE *f = fopen(np, "re");
	if (!f) return -1;
	char line[256], a[64], b[16];
	int st = -1;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%63s %15s", a, b) == 2 && !strcmp(a, id)) st = !strcmp(b, "allow") ? 1 : !strcmp(b, "local") ? 2 : !strcmp(b, "deny") ? 0 : st;
	fclose(f);
	return st;
}

static int net_allowed(const char *id)
{
	int st = net_state(id);
	return st == 1 || st == 2;
}

/* ---- an allowed app's own network (2026-11-25) -------------------------------------------------------------------------------
   Until then an app that was allowed the internet shared the system's network: it saw the Wi-Fi card's real hardware address
   and could reach everything on 127.0.0.1 (vdns and whatever else listens there). Now it gets a network namespace of its own,
   like a denied app, and pasta (passt's namespace mode: a small program that makes the real connections for it) gives it a
   tap card there: a made-up address (10.0.2.15), a made-up hardware address, the nameserver 10.0.2.3 (forwarded to vdns on the
   host's 127.0.0.1), and nothing else of the host: its own 127.0.0.1 is its own, the host's is not mapped, and no port is
   forwarded either way. Needs /dev/net/tun (kernel CONFIG_TUN) and /usr/bin/pasta: where either is missing (a system that
   was updated without the new boot file) the app shares the host's network as before. /etc/voidix/ID-host-network (a file,
   any content) keeps one app on the host's network on purpose. If pasta fails the app does not start (never silently with
   the host's network). For tests: VAPP_PASTA, VAPP_TUN, VAPP_NET_ETC. */
static const char *pasta_path = "/usr/bin/pasta", *tun_path = "/dev/net/tun";
static int private_net;                                /* this start: the app gets its own network through pasta */
static int local_only;                                 /* this start: "local": private addresses only, no name lookups */

static int private_net_possible(const char *id)
{
	char f[200];
	snprintf(f, sizeof f, "%s/%s-host-network", net_etc, id);
	return access(f, F_OK) && !access(pasta_path, X_OK) && !access(tun_path, R_OK | W_OK);
}

/* ---- the laptop's own addresses are out of reach for pasta (2026-11-27) -------------------------------------------------
   pasta makes an app's connections from the host's network, so a connection to one of the laptop's own addresses (its Wi-Fi
   address, say 10.127.120.237) reached any program listening on all addresses there (a dev server, for example), though the
   host's 127.0.0.1 itself is not mapped into the app. The build uses a kernel filter (BPF) over a patch to pasta: pasta runs in a
   group of its own below the app's (apps/ID/net), and that group gets a small cgroup program on its outgoing packets that
   drops every packet that would go through the host's loopback card (ifindex 1: that is where packets to the laptop's own
   addresses go, whichever address it is) except IPv4 to 127.0.0.1 port 53 (TCP or UDP), which is vdns, the nameserver pasta
   forwards the app's DNS to. Packets to the internet leave on wlan0 and pass. The app's own processes are not in that group,
   so their own loopback (inside their network) is untouched.
   "Local only" is a
   second program: nothing at all through the loopback card (so no vdns either), and on the other cards only IPv4 to
   10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16 and 169.254.0.0/16, and IPv6 to fc00::/7 and fe80::/10. Such an app never runs without the filter: on a kernel
   without BPF, or where it cannot have its own network, it gets no network at all. A kernel without BPF (a system updated without the new boot
   file) gives ENOSYS: the app starts without the filter and its log says so; any other failure stops the start. */
#define INS(c, d, s_, o, i) { .code = (c), .dst_reg = (d), .src_reg = (s_), .off = (o), .imm = (i) }
#define TO(t, at) ((t) - (at) - 1)                 /* a jump's offset: from the instruction after it */
static int loopback_filter(const char *grp, int local)
{
	enum { ALLOW = 21, DROP = 23 };             /* instruction numbers below */
	const struct bpf_insn normal[] = {
		/*  0 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 6, 1, 0, 0),                    /* r6 = the packet */
		/*  1 */ INS(BPF_LDX | BPF_MEM | BPF_W, 0, 6, offsetof(struct __sk_buff, ifindex), 0),
		/*  2 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(ALLOW, 2), 1),          /* not the loopback card: pass */
		/*  3 */ INS(BPF_LDX | BPF_MEM | BPF_W, 0, 6, offsetof(struct __sk_buff, protocol), 0),
		/*  4 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(DROP, 4), 0x0008),      /* not IPv4 (0x0800 big-endian): drop */
		/*  5 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 1, 6, 0, 0),
		/*  6 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 2, 0, 0, 0),                    /* from the IP header's first byte */
		/*  7 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 3, 10, 0, 0),
		/*  8 */ INS(BPF_ALU64 | BPF_ADD | BPF_K, 3, 0, 0, -24),                  /* into 24 bytes of the stack */
		/*  9 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 4, 0, 0, 24),                   /* IP header without options + both ports */
		/* 10 */ INS(BPF_JMP | BPF_CALL, 0, 0, 0, BPF_FUNC_skb_load_bytes),
		/* 11 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(DROP, 11), 0),          /* shorter packet: drop */
		/* 12 */ INS(BPF_LDX | BPF_MEM | BPF_B, 0, 10, -24, 0),                   /* version 4, header length 5 (20 bytes) */
		/* 13 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(DROP, 13), 0x45),
		/* 14 */ INS(BPF_LDX | BPF_MEM | BPF_W, 0, 10, -24 + 16, 0),              /* destination address */
		/* 15 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(DROP, 15), 0x0100007f), /* 127.0.0.1 as its bytes read on x86 */
		/* 16 */ INS(BPF_LDX | BPF_MEM | BPF_H, 0, 10, -24 + 22, 0),              /* destination port (same place in TCP and UDP) */
		/* 17 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(DROP, 17), 0x3500),     /* 53 big-endian */
		/* 18 */ INS(BPF_LDX | BPF_MEM | BPF_B, 0, 10, -24 + 9, 0),               /* protocol */
		/* 19 */ INS(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, TO(ALLOW, 19), 17),        /* UDP */
		/* 20 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(DROP, 20), 6),          /* not TCP: drop */
		/* 21 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 0, 0, 0, 1),                    /* ALLOW */
		/* 22 */ INS(BPF_JMP | BPF_EXIT, 0, 0, 0, 0),
		/* 23 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 0, 0, 0, 0),                    /* DROP */
		/* 24 */ INS(BPF_JMP | BPF_EXIT, 0, 0, 0, 0),
	};
	enum { V6 = 25, LALLOW = 41, LDROP = 43 };
	/* The IPv4 destination is read as a little-endian number: a.b.c.d is d << 24 | c << 16 | b << 8 | a. IPv6 (2026-11-27): the
	   private ranges are fc00::/7 (unique local) and fe80::/10 (link-local). */
	const struct bpf_insn localp[] = {
		/*  0 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 6, 1, 0, 0),
		/*  1 */ INS(BPF_LDX | BPF_MEM | BPF_W, 0, 6, offsetof(struct __sk_buff, ifindex), 0),
		/*  2 */ INS(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, TO(LDROP, 2), 1),          /* the loopback card: drop (no vdns) */
		/*  3 */ INS(BPF_LDX | BPF_MEM | BPF_W, 0, 6, offsetof(struct __sk_buff, protocol), 0),
		/*  4 */ INS(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, TO(V6, 4), 0xdd86),        /* IPv6 (0x86dd big-endian) */
		/*  5 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(LDROP, 5), 0x0008),     /* neither: drop */
		/*  6 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 1, 6, 0, 0),
		/*  7 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 2, 0, 0, 0),
		/*  8 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 3, 10, 0, 0),
		/*  9 */ INS(BPF_ALU64 | BPF_ADD | BPF_K, 3, 0, 0, -20),
		/* 10 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 4, 0, 0, 20),                   /* the IPv4 header without options */
		/* 11 */ INS(BPF_JMP | BPF_CALL, 0, 0, 0, BPF_FUNC_skb_load_bytes),
		/* 12 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(LDROP, 12), 0),
		/* 13 */ INS(BPF_LDX | BPF_MEM | BPF_W, 0, 10, -20 + 16, 0),              /* destination address */
		/* 14 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 1, 0, 0, 0),
		/* 15 */ INS(BPF_ALU64 | BPF_AND | BPF_K, 1, 0, 0, 0xff),
		/* 16 */ INS(BPF_JMP | BPF_JEQ | BPF_K, 1, 0, TO(LALLOW, 16), 10),       /* 10.0.0.0/8 */
		/* 17 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 1, 0, 0, 0),
		/* 18 */ INS(BPF_ALU64 | BPF_AND | BPF_K, 1, 0, 0, 0xffff),
		/* 19 */ INS(BPF_JMP | BPF_JEQ | BPF_K, 1, 0, TO(LALLOW, 19), 0xa8c0),   /* 192.168.0.0/16 */
		/* 20 */ INS(BPF_JMP | BPF_JEQ | BPF_K, 1, 0, TO(LALLOW, 20), 0xfea9),   /* 169.254.0.0/16 */
		/* 21 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 1, 0, 0, 0),
		/* 22 */ INS(BPF_ALU64 | BPF_AND | BPF_K, 1, 0, 0, 0xf0ff),
		/* 23 */ INS(BPF_JMP | BPF_JEQ | BPF_K, 1, 0, TO(LALLOW, 23), 0x10ac),   /* 172.16.0.0/12 */
		/* 24 */ INS(BPF_JMP | BPF_JA, 0, 0, TO(LDROP, 24), 0),
		/* 25 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 1, 6, 0, 0),                    /* V6: the destination's first two bytes */
		/* 26 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 2, 0, 0, 24),
		/* 27 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 3, 10, 0, 0),
		/* 28 */ INS(BPF_ALU64 | BPF_ADD | BPF_K, 3, 0, 0, -20),
		/* 29 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 4, 0, 0, 2),
		/* 30 */ INS(BPF_JMP | BPF_CALL, 0, 0, 0, BPF_FUNC_skb_load_bytes),
		/* 31 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(LDROP, 31), 0),
		/* 32 */ INS(BPF_LDX | BPF_MEM | BPF_B, 0, 10, -20, 0),
		/* 33 */ INS(BPF_ALU64 | BPF_MOV | BPF_X, 1, 0, 0, 0),
		/* 34 */ INS(BPF_ALU64 | BPF_AND | BPF_K, 1, 0, 0, 0xfe),
		/* 35 */ INS(BPF_JMP | BPF_JEQ | BPF_K, 1, 0, TO(LALLOW, 35), 0xfc),     /* fc00::/7 */
		/* 36 */ INS(BPF_JMP | BPF_JNE | BPF_K, 0, 0, TO(LDROP, 36), 0xfe),
		/* 37 */ INS(BPF_LDX | BPF_MEM | BPF_B, 0, 10, -19, 0),
		/* 38 */ INS(BPF_ALU64 | BPF_AND | BPF_K, 0, 0, 0, 0xc0),
		/* 39 */ INS(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, TO(LALLOW, 39), 0x80),     /* fe80::/10 */
		/* 40 */ INS(BPF_JMP | BPF_JA, 0, 0, TO(LDROP, 40), 0),
		/* 41 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 0, 0, 0, 1),                    /* LALLOW */
		/* 42 */ INS(BPF_JMP | BPF_EXIT, 0, 0, 0, 0),
		/* 43 */ INS(BPF_ALU64 | BPF_MOV | BPF_K, 0, 0, 0, 0),                    /* LDROP */
		/* 44 */ INS(BPF_JMP | BPF_EXIT, 0, 0, 0, 0),
	};
	const struct bpf_insn *prog = local ? localp : normal;
	unsigned cnt = local ? sizeof localp / sizeof localp[0] : sizeof normal / sizeof normal[0];
	char vlog[4096] = "";
	union bpf_attr la = { 0 };
	la.prog_type = BPF_PROG_TYPE_CGROUP_SKB;
	la.expected_attach_type = BPF_CGROUP_INET_EGRESS;
	la.insns = (unsigned long)prog;
	la.insn_cnt = cnt;
	la.license = (unsigned long)"GPL";
	la.log_buf = (unsigned long)vlog;
	la.log_size = sizeof vlog;
	la.log_level = 1;
	int pf = (int)syscall(SYS_bpf, BPF_PROG_LOAD, &la, sizeof la);
	if (pf < 0 && errno == ENOSYS) return 1;   /* a kernel without BPF */
	if (pf < 0) {
		int e = errno;
		fprintf(stderr, "vapp: the loopback filter was refused by the kernel (%s): %.300s\n", strerror(e), vlog);
		errno = e;
		return -1;
	}
	int gf = open(grp, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (gf < 0) { int e = errno; close(pf); errno = e; return -1; }
	union bpf_attr aa = { 0 };
	aa.target_fd = gf;
	aa.attach_bpf_fd = pf;
	aa.attach_type = BPF_CGROUP_INET_EGRESS;          /* no flags: a filter left from an earlier start is replaced */
	int r = (int)syscall(SYS_bpf, BPF_PROG_ATTACH, &aa, sizeof aa);
	int e = errno;
	close(gf);
	close(pf);                                       /* the group holds it from now on */
	errno = e;
	return r < 0 ? -1 : 0;
}
#undef TO
#undef INS

/* Starts pasta for the sandbox whose first process is `init` (seen from here); 0 when the tap card is there. pasta forks into
   the background once the card is made, and ends by itself when /proc/INIT/ns/net is gone (the sandbox's end). */
/* pasta is given the network as a file (a bind mount of /proc/INIT/ns/net), not as the /proc path: it drops its capabilities before it
   opens the path, and the kernel then refuses it ("Couldn't open network namespace: Permission denied": the first process of the
   sandbox has more capabilities than pasta). It stays uid 0 (--runas 0:0) because it has to enter the namespace after that, which
   "nobody" cannot; it still closes itself in (own mount namespace with an empty root, no capabilities, a seccomp filter). pasta
   is made after the unshare, so it lives in the sandbox's process namespace: when the sandbox's first process ends, the kernel
   ends pasta too. The mount is made in vapp's own mount namespace (made private first) and goes away with it. */
static int start_pasta(pid_t init, const char *id, const char *cg)
{
	char ns[320], src[64], grp[640], procs[700];
	snprintf(grp, sizeof grp, "%s/net", cg);
	snprintf(procs, sizeof procs, "%s/cgroup.procs", grp);
	if (mkdir(grp, 0755) && errno != EEXIST) return -1;
	int lf = loopback_filter(grp, local_only);
	if (lf < 0) { fprintf(stderr, "vapp: %s: cannot filter pasta's packets to the laptop's own addresses: %s\n", id, strerror(errno)); return -1; }
	if (lf > 0 && local_only) {                    /* never "local" without the filter: no network at all */
		fprintf(stderr, "vapp: %s: local only, but this kernel has no BPF (needs the new boot file): no network for it\n", id);
		return 1;
	}
	if (lf > 0) fprintf(stderr, "vapp: %s: this kernel has no BPF: pasta can reach the laptop's own addresses (needs the new boot file)\n", id);
	snprintf(ns, sizeof ns, "/run/vapp/%s.net", id);
	snprintf(src, sizeof src, "/proc/%d/ns/net", (int)init);
	int nf = open(ns, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (nf < 0) return -1;
	close(nf);
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) return -1;
	if (mount(src, ns, NULL, MS_BIND, NULL)) return -1;
	/* IPv6: no "-4" any more. The app gets the made-up fd00:5658:2::15/64 (a private ULA address, nothing of
	   the laptop's) with the made-up gateway fd00:5658:2::2; pasta answers neighbour discovery for it (no --no-ndp: without it
	   the app cannot find the gateway's card), but sends no router advertisements and has no DHCPv6 (--config-net sets it all).
	   The real connection leaves from the laptop's own (temporary) IPv6 address, as IPv4 leaves from its Wi-Fi address. Where the
	   laptop has no IPv6 route, pasta leaves IPv6 off by itself and the app has IPv4 only, as before. */
	const char *argv[] = { "pasta", "--netns", ns, "--config-net", "-a", "10.0.2.15/24", "-g", "10.0.2.2",
	                       "-a", "fd00:5658:2::15/64", "-g", "fd00:5658:2::2", "-m", "1500",
	                       "--ns-mac-addr", "02:00:00:56:58:01", "--dns-forward", "10.0.2.3", "--dns-host", "127.0.0.1",
	                       "--map-host-loopback", "none", "--map-guest-addr", "none",
	                       "-t", "none", "-u", "none", "-T", "none", "-U", "none",
	                       "--no-dhcp", "--no-dhcpv6", "--no-ra", "--runas", "0:0", NULL };
	pid_t p = fork();
	if (p < 0) return -1;
	if (p == 0) {
		int nul = open("/dev/null", O_RDONLY);
		if (nul >= 0) { dup2(nul, 0); close(nul); }
		if (write_file(procs, "0")) _exit(126);        /* into the filtered group (still counted in the app's budget) */
		execv(pasta_path, (char *const *)argv);
		_exit(127);
	}
	int st;
	while (waitpid(p, &st, 0) < 0) if (errno != EINTR) return -1;
	return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

static void mkdir_p(const char *path, mode_t m)
{
	char t[300];
	snprintf(t, sizeof t, "%s", path);
	for (char *p = t + 1; *p; p++)
		if (*p == '/') { *p = 0; mkdir(t, 0755); *p = '/'; }
	mkdir(t, m);
}

/* The app's user number: kept per app id in STATE/uids ("ID UID"), new ones get the next free number. */
static uid_t app_uid(const char *id)
{
	char path[300];
	mkdir_p(state_dir, 0755);
	snprintf(path, sizeof path, "%s/uids", state_dir);
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0) fail("cannot open %s: %s", path, strerror(errno));
	flock(fd, LOCK_EX);
	FILE *f = fdopen(fd, "r+");
	if (!f) fail("cannot read %s", path);
	char line[256], a[64];
	unsigned u, top = UID_FIRST - 1;
	uid_t found = 0;
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%63s %u", a, &u) == 2 && u >= UID_FIRST && u <= UID_LAST) {   /* (a damaged line can never name root or a service) */
			if (!strcmp(a, id)) found = u;
			if (u > top) top = u;
		}
	if (!found) {
		if (top >= UID_LAST) fail("no free user numbers for apps");
		found = top + 1;
		fseek(f, 0, SEEK_END);
		fprintf(f, "%s %u\n", id, (unsigned)found);
		fflush(f);
		fsync(fd);
	}
	fclose(f);                                    /* also unlocks */
	return found;
}

/* ---- the app's description file ------------------------------------------------------------------------------------- */

struct desc { char command[512]; char name[96]; char uses[64]; int join; int root; int x11; int cpu_all; int game; int addon; };

static void read_desc(const char *id, struct desc *d)
{
	char path[300];
	snprintf(path, sizeof path, "%s/%s.app", apps_dir, id);
	FILE *f = fopen(path, "re");
	d->addon = 0;
	if (!f) {                                          /* not one of the system's: one that the Apps app installed? */
		snprintf(path, sizeof path, "%s/%s.app", addons_dir, id);
		f = fopen(path, "re");
		d->addon = 1;
	}
	if (!f) fail("no app %s", id);
	char line[600];
	int lines = 0;
	d->command[0] = d->name[0] = d->uses[0] = 0;
	d->join = 0;
	d->root = 0;
	d->x11 = 0;
	d->cpu_all = 0;
	d->game = 0;
	while (fgets(line, sizeof line, f) && lines++ < 64) {
		char *hash = strchr(line, '#');
		if (hash && (hash == line || isspace((unsigned char)hash[-1]))) *hash = 0;
		char *eq = strchr(line, '=');
		if (!eq) continue;
		*eq = 0;
		char *key = line, *val = eq + 1;
		trim(key);
		trim(val);
		if (!strcmp(key, "command")) snprintf(d->command, sizeof d->command, "%s", val);
		else if (!strcmp(key, "name")) snprintf(d->name, sizeof d->name, "%s", val);
		else if (!strcmp(key, "join")) d->join = !strcmp(val, "yes");
		else if (!strcmp(key, "user")) d->root = !strcmp(val, "root");
		else if (!strcmp(key, "x11")) d->x11 = !strcmp(val, "yes");
		else if (!strcmp(key, "cpu")) { d->cpu_all = !strcmp(val, "all"); d->game = !strcmp(val, "game"); }
		else if (!strcmp(key, "uses") && valid_id(val)) snprintf(d->uses, sizeof d->uses, "%s", val);
	}
	fclose(f);
	if (!d->root) d->cpu_all = 0;                      /* only Voidix's own root apps (the Terminal) may have the whole processor */
	if (d->command[0] != '/') fail("the command of %s is missing or not a full path", id);
}

/* Split a command line into words (double quotes keep spaces in a word, as in vinit). Changes cmd; argv ends with NULL. */
static int split_args(char *cmd, char **argv, int max)
{
	int n = 0;
	char *p = cmd;
	while (*p && n < max - 1) {
		while (*p == ' ' || *p == '\t') p++;
		if (!*p) break;
		char *out = p, *start = p;
		int q = 0;
		while (*p && (q || (*p != ' ' && *p != '\t'))) {
			if (*p == '"') { q = !q; p++; continue; }
			*out++ = *p++;
		}
		if (*p) p++;
		*out = 0;
		argv[n++] = start;
	}
	argv[n] = NULL;
	return n;
}

/* The GPU's render nodes belong to the group gpu (vinit does it at boot; again here, because the GPU can appear after vinit
   looked). The screen itself (card*) stays root's. The sound card is not given to apps at all: their sound goes through
   vaudio (the mixer), which is the only program that opens it. */
static void app_devices(void)
{
	DIR *dir = opendir("/dev/dri");
	if (!dir) return;
	struct dirent *e;
	while ((e = readdir(dir))) {
		if (strncmp(e->d_name, "renderD", 7)) continue;
		char p[300];
		snprintf(p, sizeof p, "/dev/dri/%s", e->d_name);
		struct stat st;
		if (!stat(p, &st) && (st.st_gid != GPU_GID || (st.st_mode & 0777) != 0660)) {
			(void)!chown(p, 0, GPU_GID);
			chmod(p, 0660);
		}
	}
	closedir(dir);
}

/* ---- folders ------------------------------------------------------------------------------------------------------------ */

struct where { char home[256], priv[320], downloads[300]; };

/* Make sure path is a real folder with this owner, group and mode ((uid_t)-1 / (gid_t)-1: leave as it is). A link is never
   followed: these folders sit in the home folder, where an app the user trusts can write. */
static void own_dir(const char *path, uid_t uid, gid_t gid, mode_t mode)
{
	if (mkdir(path, mode & 0777) && errno != EEXIST) fail("cannot make %s: %s", path, strerror(errno));
	int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	struct stat st;
	if (fd < 0 || fstat(fd, &st)) fail("%s is not a folder: %s", path, strerror(errno));
	if ((uid != (uid_t)-1 && st.st_uid != uid) || (gid != (gid_t)-1 && st.st_gid != gid))
		if (fchown(fd, uid, gid)) fail("cannot give %s to the app: %s", path, strerror(errno));
	if ((st.st_mode & 07777) != mode && fchmod(fd, mode)) fail("cannot set the rights of %s: %s", path, strerror(errno));
	close(fd);
}

static void folders(const char *id, uid_t uid, struct where *w)
{
	const char *h = getenv("VAPP_HOME");
	if (!h || !h[0]) {
		struct passwd *pw = getpwuid(0);
		h = pw && pw->pw_dir && pw->pw_dir[0] ? pw->pw_dir : "/home/voidix";
	}
	snprintf(w->home, sizeof w->home, "%s", h);
	char apps[300];
	snprintf(apps, sizeof apps, "%s/.apps", w->home);
	own_dir(apps, (uid_t)-1, (gid_t)-1, 0711);
	snprintf(w->priv, sizeof w->priv, "%s/%s", apps, id);
	own_dir(w->priv, uid, uid, 0700);
	snprintf(w->downloads, sizeof w->downloads, "%s/Downloads", w->home);
	own_dir(w->downloads, (uid_t)-1, APPS_GID, 02775);
}

/* ---- the control group -------------------------------------------------------------------------------------------- */

/* The processor budget of an app's group: lower while Power Saver is on. An app whose .app file says `cpu = all` (and
   `user = root`: one of Voidix's own) has none: the Terminal app. vpower leaves such a group alone when Power Saver changes budgets.
   A game (`cpu = game`) has the whole processor too, but only while Power Saver is off. The screen, the sound and the shell do not
   suffer: they are not in the group `apps`, whose weight is that of one program however many threads its apps have. */
static int unlimited, game;
static const char *cpu_budget(void)
{
	int saver = access(saver_flag, F_OK) == 0;
	return unlimited || (game && !saver) ? CPU_ALL : cpu_budget_text(cpu_threads(), saver);
}

/* The limits of an app's group: its processor budget and how many processes and threads it may have. */
static int cg_limits(const char *cg)
{
	char p[600];
	snprintf(p, sizeof p, "%s/pids.max", cg);
	(void)write_file(p, PIDS_MAX);
	snprintf(p, sizeof p, "%s/cpu.max", cg);
	return write_file(p, cpu_budget());
}

/* The compositor removes the group of an app that has no connection and no process left. A start that comes just as the old
   copy ended can therefore find its group gone between making it and entering it: make it again and retry (once this process
   is inside, the group is not empty and cannot be removed). */
static void cg_join(const char *cg)
{
	char p[600], pid[24];
	snprintf(p, sizeof p, "%s/cgroup.procs", cg);
	snprintf(pid, sizeof pid, "%d", (int)getpid());
	for (int tries = 0; tries < 50; tries++) {
		if (!write_file(p, pid)) return;
		if (errno != ENOENT && errno != ENODEV) break;       /* gone, or being removed right now */
		if (mkdir(cg, 0755) && errno != EEXIST) break;
		(void)cg_limits(cg);
	}
	fail("cannot enter the app's control group %s: %s", cg, strerror(errno));
}

/* The process that holds the app's sandbox (written when it was made), if it is still in the group. */
static pid_t running_holder(const char *id, const char *cg)
{
	char p[600];
	snprintf(p, sizeof p, "/run/vapp/%s.pid", id);
	FILE *f = fopen(p, "re");
	if (!f) return 0;
	int pid = 0;
	if (fscanf(f, "%d", &pid) != 1) pid = 0;
	fclose(f);
	if (pid <= 0) return 0;
	snprintf(p, sizeof p, "%s/cgroup.procs", cg);
	f = fopen(p, "re");
	if (!f) return 0;
	int x, in = 0;
	while (fscanf(f, "%d", &x) == 1) if (x == pid) { in = 1; break; }
	fclose(f);
	return in ? pid : 0;
}

static int group_empty(const char *cg)
{
	char p[600];
	snprintf(p, sizeof p, "%s/cgroup.procs", cg);
	FILE *f = fopen(p, "re");
	if (!f) return 1;
	int x, empty = fscanf(f, "%d", &x) != 1;
	fclose(f);
	return empty;
}

static int group_count(const char *cg)
{
	char p[600];
	snprintf(p, sizeof p, "%s/cgroup.procs", cg);
	FILE *f = fopen(p, "re");
	if (!f) return 0;
	int x, n = 0;
	while (fscanf(f, "%d", &x) == 1) n++;
	fclose(f);
	return n;
}

/* End everything in the app's group (an old copy that is closing, or a leftover) and wait until it is empty (at most 5 s). */
static void end_old_copy(const char *id, const char *cg)
{
	int n = group_count(cg);
	char p[600];
	snprintf(p, sizeof p, "%s/cgroup.kill", cg);
	if (write_file(p, "1")) fail("cannot end the old copy of %s: %s", id, strerror(errno));
	for (int i = 0; i < 100 && !group_empty(cg); i++) {
		struct timespec t = { 0, 50 * 1000 * 1000 };
		nanosleep(&t, NULL);
	}
	if (!group_empty(cg)) fail("the old copy of %s did not end", id);
	fprintf(stderr, "vapp: %s: was still running without a window (closing, or left over): ended it (%d processes) to start a fresh one\n", id, n);
}

/* ---- the sandbox's file system ------------------------------------------------------------------------------------- */

static void must_mount(const char *src, const char *dst, const char *type, unsigned long flags, const char *data)
{
	if (mount(src, dst, type, flags, data)) fail("cannot mount %s on %s: %s", src ? src : type, dst, strerror(errno));
}

static void bind_ro(const char *src, const char *dst, unsigned long extra)
{
	must_mount(src, dst, NULL, MS_BIND | MS_REC, NULL);
	must_mount(NULL, dst, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY | extra, NULL);
}

/* Bind one device node (or socket) onto an empty file at dst. Missing sources are skipped. */
static void bind_node(const char *src, const char *dst)
{
	struct stat st;
	if (stat(src, &st)) return;
	int fd = open(dst, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (fd >= 0) close(fd);
	if (mount(src, dst, NULL, MS_BIND, NULL)) fprintf(stderr, "vapp: cannot pass %s: %s\n", src, strerror(errno));
}

static void mkd(const char *p, mode_t m, uid_t u)
{
	if (mkdir(p, m) && errno != EEXIST) fail("cannot make %s: %s", p, strerror(errno));
	chmod(p, m);
	if (u) (void)!chown(p, u, u);
}

static void make_dev(const char *R, int is_game)
{
	char d[600], s[400];
	snprintf(d, sizeof d, "%s/dev", R);
	must_mount("tmpfs", d, "tmpfs", MS_NOSUID | MS_NOEXEC, "mode=0755,size=64k");
	/* tty too (2026-11-20): bubblewrap, which WebKit runs around every web page (Mistral), passes these six into its own
	   sandbox and stops when one is missing. An app has no terminal of its own, so opening it only fails (ENXIO). */
	static const char *plain[] = { "null", "zero", "full", "random", "urandom", "tty" };
	for (size_t i = 0; i < sizeof plain / sizeof *plain; i++) {
		snprintf(s, sizeof s, "/dev/%s", plain[i]);
		snprintf(d, sizeof d, "%s/dev/%s", R, plain[i]);
		bind_node(s, d);
	}
	/* Windows games wait with it (Proton); it is there from the kernel with CONFIG_NTSYNC on. Nothing but a game has a use for it. */
	snprintf(d, sizeof d, "%s/dev/ntsync", R);
	if (is_game) bind_node("/dev/ntsync", d);
	snprintf(d, sizeof d, "%s/dev/dri", R);
	mkd(d, 0755, 0);
	DIR *dir = opendir("/dev/dri");
	struct dirent *e;
	if (dir) {
		while ((e = readdir(dir)))
			if (!strncmp(e->d_name, "renderD", 7)) {         /* drawing only, never the screen itself (card*) */
				snprintf(s, sizeof s, "/dev/dri/%s", e->d_name);
				snprintf(d, sizeof d, "%s/dev/dri/%s", R, e->d_name);
				bind_node(s, d);
			}
		closedir(dir);
	}
	snprintf(d, sizeof d, "%s/dev/shm", R);
	mkd(d, 01777, 0);
	must_mount("shm", d, "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777,size=25%");
	static const char *links[][2] = { { "/proc/self/fd", "fd" }, { "/proc/self/fd/0", "stdin" }, { "/proc/self/fd/1", "stdout" },
	                                   { "/proc/self/fd/2", "stderr" } };
	for (size_t i = 0; i < 4; i++) {
		snprintf(d, sizeof d, "%s/dev/%s", R, links[i][1]);
		(void)!symlink(links[i][0], d);
	}
}

/* Copy a folder's sub-folders and plain files into dst (which exists); links and anything else are skipped, and at most
   8 levels deep. A missing source is no error (most apps have no files of their own for /etc). */
static void copy_tree(const char *src, const char *dst, int depth)
{
	if (depth > 8) return;
	DIR *dir = opendir(src);
	if (!dir) return;
	struct dirent *e;
	while ((e = readdir(dir))) {
		if (e->d_name[0] == '.') continue;
		char s[600], d[600];
		if (snprintf(s, sizeof s, "%s/%s", src, e->d_name) >= (int)sizeof s) continue;
		if (snprintf(d, sizeof d, "%s/%s", dst, e->d_name) >= (int)sizeof d) continue;
		struct stat st;
		if (lstat(s, &st)) continue;
		if (S_ISDIR(st.st_mode)) {
			if (mkdir(d, 0755) && errno != EEXIST) continue;
			copy_tree(s, d, depth + 1);
		} else if (S_ISREG(st.st_mode) && copy_file(s, d))
			fprintf(stderr, "vapp: cannot copy %s into the sandbox's /etc: %s\n", s, strerror(errno));
	}
	closedir(dir);
}

static void make_etc(const char *R, const char *id, uid_t uid, int x11, int addon)
{
	char d[600], t[600];
	snprintf(d, sizeof d, "%s/etc", R);
	must_mount("tmpfs", d, "tmpfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, "mode=0755,size=1m");
	snprintf(d, sizeof d, "%s/etc/passwd", R);
	snprintf(t, sizeof t, "root:x:0:0:root:/:/usr/bin/false\n%s:x:%u:%u:%s:/home/app:/usr/bin/false\n", id, (unsigned)uid, (unsigned)uid, id);
	put_file(d, t, 0644);
	snprintf(d, sizeof d, "%s/etc/group", R);
	int n = snprintf(t, sizeof t, "root:x:0:\napps:x:%u:%s\ngpu:x:%u:%s\n%s:x:%u:\n", APPS_GID, id, GPU_GID, id, id, (unsigned)uid);
	if (x11 && n > 0 && (size_t)n < sizeof t) snprintf(t + n, sizeof t - (size_t)n, "x11:x:%u:%s\n", X11_GID, id);
	put_file(d, t, 0644);
	snprintf(d, sizeof d, "%s/etc/hostname", R);
	put_file(d, "voidix\n", 0644);
	static const char *copy[] = { "hosts", "resolv.conf", "nsswitch.conf", "ld.so.cache", "protocols", "services" };
	for (size_t i = 0; i < sizeof copy / sizeof *copy; i++) {
		char s[200];
		snprintf(s, sizeof s, "/etc/%s", copy[i]);
		snprintf(d, sizeof d, "%s/etc/%s", R, copy[i]);
		copy_file(s, d);                               /* follows links (resolv.conf may point into /run) */
	}
	if (private_net) {
		snprintf(d, sizeof d, "%s/etc/resolv.conf", R);
		put_file(d, local_only ? "# Local only: no name lookups (Settings > Apps)\n"
		                       : "nameserver 10.0.2.3\n", 0644);   /* pasta hands these queries to vdns on the host */
	}
	snprintf(d, sizeof d, "%s/etc/hosts", R);
	if (access(d, F_OK)) put_file(d, "127.0.0.1 localhost voidix\n::1 localhost voidix\n", 0644);
	snprintf(d, sizeof d, "%s/etc/voidix", R);         /* switches apps may look at (e.g. librewolf-no-sandbox) */
	mkd(d, 0755, 0);
	DIR *dir = opendir("/etc/voidix");
	if (dir) {
		struct dirent *e;
		while ((e = readdir(dir)))
			if (!strcmp(e->d_name, "keyboard") ||                                        /* the layout, UK or US */
			    (!strncmp(e->d_name, id, strlen(id)) && e->d_name[strlen(id)] == '-')) {   /* and only this app's own switches */
				char s[600];
				snprintf(s, sizeof s, "/etc/voidix/%s", e->d_name);
				snprintf(d, sizeof d, "%s/etc/voidix/%s", R, e->d_name);
				copy_file(s, d);
			}
		closedir(dir);
	}
	/* An app's own files for /etc (2026-11-21, Chromium: it reads its locked settings only from
	   /etc/chromium/policies/managed, and packages never write /etc): the package puts them in
	   /usr/share/voidix/app-etc/ID, and they are copied into this /etc (folders and plain files only). */
	char s[600];
	if (addon) snprintf(s, sizeof s, "%s/%s/etc", addons_dir, id);      /* an installed app brings them in its own folder */
	else snprintf(s, sizeof s, "/usr/share/voidix/app-etc/%s", id);
	snprintf(d, sizeof d, "%s/etc", R);
	copy_tree(s, d, 0);
	if (addon) {                                       /* programs made for other systems look for the certificates here (Steam) */
		static const char *const dirs[] = { "ssl", "ssl/certs" };
		for (int i = 0; i < 2; i++) { snprintf(t, sizeof t, "%s/etc/%s", R, dirs[i]); mkd(t, 0755, 0); }
		snprintf(t, sizeof t, "%s/etc/ssl/certs/ca-certificates.crt", R);
		if (access(t, F_OK)) copy_file("/usr/lib/ssl/cert.pem", t);
	}
	must_mount(NULL, d, NULL, MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
}

/* The folder of an app that the Apps app installed, read-only, at the same place inside the sandbox (2026-12-24). The app sees
   its own and the one it says it uses (Spotify: Chromium, for signing in), none of the others. */
static void addon_folder(const char *R, const char *id, int must)
{
	char from[400], to[700];
	struct stat st;
	snprintf(from, sizeof from, "%s/%s", addons_dir, id);
	if (lstat(from, &st) || !S_ISDIR(st.st_mode)) {
		if (must) fail("the folder of %s is missing (%s): install it again in Apps", id, from);
		return;
	}
	snprintf(to, sizeof to, "%s/var/apps", R);
	mkd(to, 0755, 0);
	snprintf(to, sizeof to, "%s/var/apps/%s", R, id);
	mkd(to, 0755, 0);
	bind_ro(from, to, MS_NOSUID | MS_NODEV);
}

static void host_link(const char *R, const char *name)
{
	char host[64], l[256], d[600];
	snprintf(host, sizeof host, "/%s", name);
	ssize_t n = readlink(host, l, sizeof l - 1);
	if (n <= 0) return;                                /* not a link on this system: nothing to copy */
	l[n] = 0;
	snprintf(d, sizeof d, "%s/%s", R, name);
	(void)!symlink(l, d);
}

/* 32-bit programs (Steam's own starter of games is one, and many older games): Voidix itself has none, so /usr/lib32 is an empty folder
   and /usr/lib/ld-linux.so.2, which every 32-bit program names, leads into it. An app that brings lib32/ has it there, in its own
   sandbox only: nowhere else can a 32-bit program start. */
static void lib32_folder(const char *R, const char *id)
{
	char from[400], to[700];
	struct stat st;
	snprintf(from, sizeof from, "%s/%s/lib32", addons_dir, id);
	if (lstat(from, &st) || !S_ISDIR(st.st_mode)) return;
	snprintf(to, sizeof to, "%s/usr/lib32", R);
	if (lstat(to, &st) || !S_ISDIR(st.st_mode)) {
		fprintf(stderr, "vapp: %s: this Voidix has no place for its 32-bit libraries: 32-bit programs do not start\n", id);
		return;
	}
	bind_ro(from, to, MS_NOSUID | MS_NODEV);
}

/* Build the new root at R (a fresh tmpfs) and switch into it. Runs as process 1 of the new process namespace. */
static void make_root(const char *R, const char *id, uid_t uid, const struct where *w, const struct desc *a, int own_net)
{
	char d[600];
	int x11 = a->x11;
	if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) fail("cannot make mounts private: %s", strerror(errno));
	mkd("/run/vapp", 0700, 0);
	mkd(R, 0700, 0);
	must_mount("vapp", R, "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755,size=1m");
	static const char *dirs[] = { "usr", "etc", "dev", "proc", "sys", "tmp", "var", "run", "home", ".oldroot" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
		snprintf(d, sizeof d, "%s/%s", R, dirs[i]);
		mkd(d, 0755, 0);
	}
	snprintf(d, sizeof d, "%s/usr", R);
	bind_ro("/usr", d, MS_NOSUID | MS_NODEV);
	static const char *links[] = { "bin", "sbin", "lib", "lib64" };
	for (size_t i = 0; i < 4; i++) host_link(R, links[i]);
	make_etc(R, id, uid, x11, a->addon);
	make_dev(R, a->game);
	snprintf(d, sizeof d, "%s/sys", R);
	if (own_net) {
		/* The app has a network of its own (empty, or the one pasta fills): a fresh sysfs shows only ITS cards. The bind mount of the
		   host's /sys below would list the host's wlan0 with its real hardware address in /sys/class/net (2026-11-25). */
		must_mount("sysfs", d, "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_RDONLY, NULL);
	} else {
		must_mount("/sys", d, NULL, MS_BIND, NULL);    /* not recursive: no cgroups, no debug or security file systems */
		must_mount(NULL, d, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	}
	snprintf(d, sizeof d, "%s/tmp", R);
	/* The app's memory file systems have sizes (of the machine's memory), so that one app cannot fill the memory with files:
	   without a size each of them could take half of it. */
	must_mount("tmp", d, "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777,size=25%");
	if (x11) {                                         /* the X server, where X11 programs look for display :0 */
		snprintf(d, sizeof d, "%s/tmp/.X11-unix", R);
		mkd(d, 0755, 0);
		snprintf(d, sizeof d, "%s/tmp/.X11-unix/X0", R);
		bind_node(X11_SOCKET, d);
	}
	snprintf(d, sizeof d, "%s/var", R);
	must_mount("var", d, "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755,size=10%");
	snprintf(d, sizeof d, "%s/var/tmp", R);
	mkd(d, 01777, 0);
	snprintf(d, sizeof d, "%s/var/cache", R);
	mkd(d, 0755, uid);
	if (a->addon) addon_folder(R, id, 1);
	if (a->uses[0] && strcmp(a->uses, id)) addon_folder(R, a->uses, 0);
	if (a->addon) lib32_folder(R, id);
	snprintf(d, sizeof d, "%s/run", R);
	must_mount("run", d, "tmpfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, "mode=0755,size=16m");
	snprintf(d, sizeof d, "%s/run/vcomp", R);
	mkd(d, 0700, uid);
	snprintf(d, sizeof d, "%s/run/vcomp/wayland-0", R);
	bind_node("/run/vcomp/wayland-0", d);              /* the compositor: the only way out besides the internet */
	snprintf(d, sizeof d, "%s/run/vaudio", R);
	mkd(d, 0755, 0);
	snprintf(d, sizeof d, "%s/run/vaudio/sock", R);
	bind_node("/run/vaudio/sock", d);                  /* the sound mixer (only its socket: not the list of who plays) */
	snprintf(d, sizeof d, "%s/home/app", R);
	mkd(d, 0700, uid);
	must_mount(w->priv, d, NULL, MS_BIND, NULL);
	must_mount(NULL, d, NULL, MS_BIND | MS_REMOUNT | MS_NOSUID | MS_NODEV, NULL);
	char inner[600];
	snprintf(inner, sizeof inner, "%s/Downloads", w->priv);     /* the mount point inside the app's folder */
	struct stat ist;                                           /* the folder is the app's: whatever it left under that name (a link
	                                                              to somewhere else, a file) is removed, never followed */
	if (!lstat(inner, &ist) && !S_ISDIR(ist.st_mode)) unlink(inner);
	if (mkdir(inner, 0755) == 0) (void)!lchown(inner, uid, uid);
	if (lstat(inner, &ist) || !S_ISDIR(ist.st_mode)) fail("cannot make the Downloads folder inside the app's own folder");
	snprintf(d, sizeof d, "%s/home/app/Downloads", R);
	must_mount(w->downloads, d, NULL, MS_BIND, NULL);
	must_mount(NULL, d, NULL, MS_BIND | MS_REMOUNT | MS_NOSUID | MS_NODEV, NULL);

	if (chdir(R)) fail("cannot enter the new root: %s", strerror(errno));
	if (syscall(SYS_pivot_root, ".", ".oldroot")) fail("cannot switch to the new root: %s", strerror(errno));
	if (chroot(".") || chdir("/")) fail("cannot enter the new root: %s", strerror(errno));
	if (umount2("/.oldroot", MNT_DETACH)) fail("cannot leave the old root: %s", strerror(errno));
	rmdir("/.oldroot");
	must_mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	must_mount(NULL, "/", NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOSUID | MS_NODEV, NULL);   /* the root itself: read-only */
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

/* ---- becoming the app ------------------------------------------------------------------------------------------------ */

static const char *open_file;                          /* `vapp ID FILE`: one more argument for the command */

/* ---- trusted apps: the user's files --------------------------------------------------------------------------------- */

/* an app the user marks trusted (not one of the packages' root apps) can use all the user's files in the
   home folder. They are root's, and the app is its own user, so it would be shut out. It is not made root. Instead its own mount
   namespace gets the home folder mounted again with an id mapping (an "idmapped mount"): what is root's in the home folder is
   the app's there, and what the app makes is stored as root's, so the files app and the word processor open it as usual. Files
   of other users (the private folders of other apps) are not mapped and stay closed to it. The app's own private folder is
   mounted back as it is, so its files keep belonging to the app (the same folder serves it when it is sandboxed again). The
   group apps (Downloads) keeps working. Nothing else on the system changes for the app. */

#define VX_OPEN_TREE_CLONE   1u
#define VX_AT_RECURSIVE      0x8000u
#define VX_MOUNT_ATTR_IDMAP  0x00100000u
#define VX_MOVE_MOUNT_EMPTY  0x4u
#ifndef SYS_open_tree
#define SYS_open_tree 428
#endif
#ifndef SYS_move_mount
#define SYS_move_mount 429
#endif
#ifndef SYS_mount_setattr
#define SYS_mount_setattr 442
#endif
struct vx_mount_attr { unsigned long long attr_set, attr_clr, propagation, userns_fd; };

/* A user namespace that maps root's ids to the app's: file id 0 is the app's own id (and the group apps stays itself). Made by a
   helper process that waits until the maps are written. Returns a file descriptor for it, or -1 (errno set). */
static int make_userns(uid_t uid)
{
	int up[2], down[2];
	if (pipe2(up, O_CLOEXEC)) return -1;
	if (pipe2(down, O_CLOEXEC)) { close(up[0]); close(up[1]); return -1; }
	pid_t c = fork();
	if (c < 0) { int e = errno; close(up[0]); close(up[1]); close(down[0]); close(down[1]); errno = e; return -1; }
	if (c == 0) {
		close(up[0]);
		close(down[1]);                                /* so that the read below ends when the parent closes its end */
		int e = unshare(CLONE_NEWUSER) ? errno : 0;
		(void)!write(up[1], &e, sizeof e);
		char b;
		if (!e) (void)!read(down[0], &b, 1);
		_exit(e ? 1 : 0);
	}
	close(up[1]);
	close(down[0]);
	int e = -1, fd = -1;
	if (read(up[0], &e, sizeof e) != (ssize_t)sizeof e) e = ECHILD;
	if (!e) {
		char p[64], m[96];
		snprintf(p, sizeof p, "/proc/%d/uid_map", (int)c);
		snprintf(m, sizeof m, "0 %u 1\n", (unsigned)uid);
		if (write_file(p, m)) e = errno ? errno : EIO;
		snprintf(p, sizeof p, "/proc/%d/gid_map", (int)c);
		snprintf(m, sizeof m, "0 %u 1\n%u %u 1\n", (unsigned)uid, (unsigned)APPS_GID, (unsigned)APPS_GID);
		if (!e && write_file(p, m)) e = errno ? errno : EIO;
		snprintf(p, sizeof p, "/proc/%d/ns/user", (int)c);
		if (!e && (fd = open(p, O_RDONLY | O_CLOEXEC)) < 0) e = errno;
	}
	close(down[1]);                                    /* lets the helper end */
	close(up[0]);
	int st;
	waitpid(c, &st, 0);
	if (e && fd >= 0) { close(fd); fd = -1; }
	if (e) { errno = e; return -1; }
	return fd;
}

/* Gives the calling process (a trusted app, still root) its own mount namespace with the view described above. On failure it
   says in `why` which step failed; the app then simply runs without the user's files. */
static int home_view(const char *home, const char *priv, uid_t uid, char *why, size_t whylen)
{
#define STEP(call, name) do { if (call) { snprintf(why, whylen, "%s: %s", name, strerror(errno)); return -1; } } while (0)
	int userns = make_userns(uid);
	if (userns < 0) { snprintf(why, whylen, "user namespace: %s", strerror(errno)); return -1; }
	STEP(unshare(CLONE_NEWNS), "mount namespace");
	STEP(mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL), "private mounts");
	STEP(mount(priv, priv, NULL, MS_BIND, NULL), "own folder");           /* a mount of its own: the copy of home keeps it as it is */
	int tree = (int)syscall(SYS_open_tree, AT_FDCWD, home, VX_OPEN_TREE_CLONE | O_CLOEXEC | VX_AT_RECURSIVE);
	if (tree < 0) { snprintf(why, whylen, "copy of the home folder: %s", strerror(errno)); return -1; }
	struct vx_mount_attr a = { .attr_set = VX_MOUNT_ATTR_IDMAP, .userns_fd = (unsigned long long)userns };
	STEP(syscall(SYS_mount_setattr, tree, "", AT_EMPTY_PATH, &a, sizeof a), "id mapping");   /* the top mount only, not the own folder */
	STEP(syscall(SYS_move_mount, tree, "", AT_FDCWD, home, VX_MOVE_MOUNT_EMPTY), "putting it in place");
	close(tree);
	close(userns);
#undef STEP
	return 0;
}

static void become_app(uid_t uid, const char *home, const char *id, const struct desc *d) __attribute__((noreturn));
static void become_app(uid_t uid, const char *home, const char *id, const struct desc *d)
{
	/* The kernel's own ceiling is 4096 open files. Games and Proton raise their limit themselves and need far more; a program that does
	   not ask keeps the usual 1024. */
	struct rlimit nf = { 1024, 524288 };
	if (setrlimit(RLIMIT_NOFILE, &nf)) fprintf(stderr, "vapp: %s: cannot raise its limit of open files: %s\n", id, strerror(errno));
	if (uid) {
		gid_t groups[3] = { APPS_GID, GPU_GID, X11_GID };
		if (setgroups(d->x11 ? 3 : 2, groups) || setgid(uid) || setuid(uid)) fail("cannot switch to the app's user: %s", strerror(errno));
		if (setuid(0) == 0) fail("the app could become root again");
	}
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	umask(uid ? 007 : 022);                            /* shared with the apps group: files in Downloads stay usable by other apps */
	char env_home[300], env_user[80], cmd[512], *argv[32];
	snprintf(env_home, sizeof env_home, "HOME=%s", home);
	snprintf(env_user, sizeof env_user, "USER=%s", uid ? id : "root");
	char *env[] = { "PATH=/usr/bin", "LANG=en_GB.UTF-8", (char *)timezone_env(), env_home, env_user, "XDG_RUNTIME_DIR=/run/vcomp",
	                "WAYLAND_DISPLAY=wayland-0", d->x11 ? "DISPLAY=:0" : NULL, NULL };
	snprintf(cmd, sizeof cmd, "%s", d->command);
	int n = split_args(cmd, argv, 30);
	if (open_file) { argv[n++] = (char *)open_file; argv[n] = NULL; }
	if (chdir(home)) { if (chdir("/")) {} }
	int null = open("/dev/null", O_RDWR | O_CLOEXEC);
	if (null >= 0) dup2(null, 0);
	int out = outfd >= 0 ? outfd : logfd >= 0 ? logfd : null;   /* what the app prints goes to /run/vapp/ID.log (outside the sandbox) */
	if (out >= 0) { dup2(out, 1); dup2(out, 2); }
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	execve(argv[0], argv, env);
	fail("cannot run %s: %s", argv[0], strerror(errno));
}

/* Copy what the app printed into its log. The log lives in /run (memory), so it is started again from empty when it reaches
   LOG_MAX: an app that prints for days cannot use up the memory. Returns what read() returned. */
static ssize_t log_copy(int from)
{
	char b[4096];
	ssize_t n = read(from, b, sizeof b);
	if (n > 0) {
		struct stat st;
		if (!fstat(logfd, &st) && st.st_size + n > LOG_MAX) (void)!ftruncate(logfd, 0);
		(void)!write(logfd, b, (size_t)n);
	}
	return n;
}

/* Process 1 of the sandbox: start the app, wait for everything, copy the app's output into its log, end when the app's own
   process ends. */
static void sandbox_init(uid_t uid, const char *id, const struct desc *d) __attribute__((noreturn));
static void sandbox_init(uid_t uid, const char *id, const struct desc *d)
{
	if (lockfd >= 0) { close(lockfd); lockfd = -1; }   /* the start is done for the next vapp once the parent has written the pid */
	sigset_t all, chld;
	sigfillset(&all);
	sigemptyset(&chld);
	sigaddset(&chld, SIGCHLD);
	sigprocmask(SIG_BLOCK, &all, NULL);                /* (the app gets an empty mask back in become_app) */
	int sfd = signalfd(-1, &chld, SFD_CLOEXEC | SFD_NONBLOCK);
	int lp[2] = { -1, -1 };
	if (logfd >= 0 && sfd >= 0 && pipe2(lp, O_CLOEXEC | O_NONBLOCK) == 0) {
		fcntl(lp[1], F_SETFL, 0);                      /* the app's end is an ordinary blocking pipe */
		if (dup3(lp[1], LOG_PIPE_FD, O_CLOEXEC) >= 0) { close(lp[1]); lp[1] = LOG_PIPE_FD; }   /* kept open: later joiners write there too */
	} else lp[0] = lp[1] = -1;
	pid_t app = fork();
	if (app < 0) fail("cannot start the app: %s", strerror(errno));
	if (app == 0) {
		outfd = lp[1];                                 /* -1: straight into the log */
		become_app(uid, "/home/app", id, d);
	}
	close(errfd);
	errfd = -1;
	prctl(PR_SET_NAME, "vapp-init", 0, 0, 0);
	/* It only waits and copies from here on: no root inside the sandbox at all. */
	gid_t groups[1] = { APPS_GID };
	if (setgroups(1, groups) || setgid(uid) || setuid(uid)) { kill(app, SIGKILL); _exit(126); }
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	for (;;) {
		struct pollfd pf[2] = { { .fd = sfd, .events = POLLIN }, { .fd = lp[0], .events = POLLIN } };
		if (sfd >= 0 && poll(pf, 2, -1) < 0 && errno != EINTR) sfd = -1;
		if (lp[0] >= 0 && (pf[1].revents & (POLLIN | POLLHUP | POLLERR)) && log_copy(lp[0]) == 0) { close(lp[0]); lp[0] = -1; }
		if (sfd >= 0) {
			struct signalfd_siginfo si;
			while (read(sfd, &si, sizeof si) > 0) {}
		}
		for (;;) {
			int st;
			pid_t p = waitpid(-1, &st, sfd >= 0 ? WNOHANG : 0);
			if (p == app) {
				while (lp[0] >= 0 && log_copy(lp[0]) > 0) {}      /* its last words */
				_exit(WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st));
			}
			if (p < 0 && errno == ECHILD) _exit(0);
			if (p <= 0) break;
		}
	}
}

/* An app that is already running: join its sandbox (its namespaces and group) and start the command there. */
static void join(pid_t holder, uid_t uid, const char *id, const char *cg, const struct desc *d) __attribute__((noreturn));
static void join(pid_t holder, uid_t uid, const char *id, const char *cg, const struct desc *d)
{
	static const char *ns[] = { "ipc", "uts", "net", "pid", "mnt" };
	int fds[5];
	for (int i = 0; i < 5; i++) {
		char p[64];
		snprintf(p, sizeof p, "/proc/%d/ns/%s", (int)holder, ns[i]);
		fds[i] = open(p, O_RDONLY | O_CLOEXEC);
		if (fds[i] < 0) fail("cannot reach the running %s: %s", id, strerror(errno));
	}
	char rp[64];
	snprintf(rp, sizeof rp, "/proc/%d/root", (int)holder);
	int rootfd = open(rp, O_RDONLY | O_DIRECTORY | O_CLOEXEC);      /* the sandbox's own root (it was pivoted into) */
	if (rootfd < 0) fail("cannot reach the running %s: %s", id, strerror(errno));
	snprintf(rp, sizeof rp, "/proc/%d/fd/%d", (int)holder, LOG_PIPE_FD);
	outfd = open(rp, O_WRONLY | O_CLOEXEC);            /* its output goes through the sandbox's first process too (which keeps the log small) */
	cg_join(cg);
	for (int i = 0; i < 5; i++) {
		if (setns(fds[i], 0)) fail("cannot join the running %s (%s): %s", id, ns[i], strerror(errno));
		close(fds[i]);
	}
	if (fchdir(rootfd) || chroot(".") || chdir("/")) fail("cannot enter the running %s: %s", id, strerror(errno));
	close(rootfd);
	pid_t p = fork();                                  /* the pid namespace applies to children */
	if (p < 0) fail("cannot start: %s", strerror(errno));
	if (p == 0) become_app(uid, "/home/app", id, d);
	_exit(0);
}

int main(int argc, char **argv)
{
	if (fcntl(errfd, F_GETFD) < 0) errfd = -1;
	else fcntl(errfd, F_SETFD, FD_CLOEXEC);
	if ((argc != 2 && argc != 3) || !valid_id(argv[1])) fail("usage: vapp ID [FILE]");
	if (argc == 3) {
		size_t fl = strlen(argv[2]);
		int bad = argv[2][0] != '/' || fl > 400;
		for (size_t i = 0; i < fl && !bad; i++) if ((unsigned char)argv[2][i] < 32) bad = 1;
		if (bad) fail("the file to open must be a full path");
		open_file = argv[2];
	}
	if (getenv("VAPP_CGROUP")) cg_root = getenv("VAPP_CGROUP");
	if (getenv("VAPP_SAVER")) saver_flag = getenv("VAPP_SAVER");
	if (getenv("VAPP_STATE")) state_dir = getenv("VAPP_STATE");
	if (getenv("VAPP_APPS")) apps_dir = getenv("VAPP_APPS");
	if (getenv("VAPP_ADDONS")) addons_dir = getenv("VAPP_ADDONS");
	if (getenv("VAPP_NET_ETC")) net_etc = getenv("VAPP_NET_ETC");
	if (getenv("VAPP_PASTA")) pasta_path = getenv("VAPP_PASTA");
	if (getenv("VAPP_TUN")) tun_path = getenv("VAPP_TUN");
	const char *id = argv[1];
	struct desc d;
	read_desc(id, &d);
	int trust = trusted(id);
	/* an app the USER marked trusted has the internet unless disabled (a "deny" line; no line = on, as
	   before); the packages' own apps always have it. A trusted app without the internet still has no sandbox, only an empty network. */
	int net = trust ? (package_trusted(id) || net_state(id) != 0) : net_allowed(id);
	int rootapp = d.root && package_trusted(id);
	if (d.root && !rootapp) fprintf(stderr, "vapp: %s: asks for root but is not one of the packages' own apps: runs as its own user\n", id);
	unlimited = rootapp && d.cpu_all;
	game = d.game;
	uid_t uid = rootapp ? 0 : app_uid(id);
	struct where w;
	folders(id, uid, &w);
	app_devices();

	mkdir("/run/vapp", 0700);
	char lp[300];
	snprintf(lp, sizeof lp, "/run/vapp/%s.log", id);
	logfd = open(lp, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	if (logfd >= 0 && lseek(logfd, 0, SEEK_END) > 4 * 1024 * 1024) (void)!ftruncate(logfd, 0);   /* keep it small (/run is memory) */
	if (logfd >= 0) dup2(logfd, 2);                    /* vapp's own messages go there too */

	char cg[400];
	mkdir(cg_root, 0755);
	snprintf(cg, sizeof cg, "%s/%s", cg_root, id);
	if (mkdir(cg, 0755) && errno != EEXIST) fail("cannot make the control group %s: %s", cg, strerror(errno));
	if (cg_limits(cg)) fprintf(stderr, "vapp: %s: no CPU budget (%s)\n", id, strerror(errno));

	if (trust) {                                       /* our own apps: own user and group, no sandbox */
		fprintf(stderr, "vapp: %s: started (trusted: no sandbox)\n", id);
		cg_join(cg);
		if (!net) {
			if (unshare(CLONE_NEWNET)) fail("cannot cut %s off from the internet: %s", id, strerror(errno));
			loopback_up();
			fprintf(stderr, "vapp: %s: internet switched off (empty network)\n", id);
		}
		if (!rootapp) {                                    /* its own user, but the user's files are its too */
			char why[160];
			if (home_view(w.home, w.priv, uid, why, sizeof why))
				fprintf(stderr, "vapp: %s: no view of the home folder (%s): it runs without the user's files\n", id, why);
		}
		become_app(uid, rootapp ? w.home : w.priv, id, &d);
	}
	char lp2[300];
	snprintf(lp2, sizeof lp2, "/run/vapp/%s.lock", id);
	lockfd = open(lp2, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lockfd >= 0) flock(lockfd, LOCK_EX);          /* a second start of this app waits here until this one is made */
	pid_t holder = running_holder(id, cg);
	if (open_file && !d.join && !group_empty(cg))
		fail("%s is already open (or still closing): open the file from inside it, or try again in a few seconds", d.name[0] ? d.name : id);
	if (holder && d.join) {
		fprintf(stderr, "vapp: %s: started inside its running sandbox (process %d)\n", id, (int)holder);
		join(holder, uid, id, cg, &d);
	}
	if (!group_empty(cg)) end_old_copy(id, cg);

	cg_join(cg);
	private_net = net && private_net_possible(id);
	local_only = !trust && net && net_state(id) == 2;
	if (local_only && !private_net) {                  /* "local" needs its own network and the filter: otherwise none */
		fprintf(stderr, "vapp: %s: local only, but it cannot have a network of its own here (no /dev/net/tun or pasta, or %s-host-network): no network for it\n", id, id);
		net = 0;
	}
	/* An app on its own network (private_net) gets that network from its first process, below, not from vapp: pasta is started by vapp
	   and has to stay in the host's network (where the real connections are made) while it fills the app's. */
	int flags = CLONE_NEWNS | CLONE_NEWPID | CLONE_NEWIPC | CLONE_NEWUTS | (net ? 0 : CLONE_NEWNET);
	if (unshare(flags)) fail("cannot make the sandbox: %s", strerror(errno));
	if (!net) loopback_up();
	(void)!sethostname("voidix", 6);
	/* up: the first process says its network exists. go: vapp says it is done with the outside (the network card is there and the first
	   process is noted), so the new root may be made. */
	int go[2] = { -1, -1 }, up[2] = { -1, -1 };
	if (pipe2(go, O_CLOEXEC) || (private_net && pipe2(up, O_CLOEXEC))) fail("cannot make the sandbox: %s", strerror(errno));
	pid_t init = fork();
	if (init < 0) fail("cannot make the sandbox: %s", strerror(errno));
	if (init == 0) {
		char R[300];
		snprintf(R, sizeof R, "/run/vapp/%s.root", id);
		close(go[1]);
		if (up[0] >= 0) close(up[0]);
		if (up[1] >= 0) {                              /* its own network: empty but for lo; vapp (still on the host's network) fills it */
			if (unshare(CLONE_NEWNET)) _exit(125);
			loopback_up();
			if (write(up[1], "U", 1) != 1) _exit(125);
			close(up[1]);
		}
		/* Before the new root: pivot_root moves the root of every process in this mount namespace, the parent's too, and it still has
		   to start pasta and to note this process in /run/vapp. (Until 2026-12-24 the note came after the go-ahead, and none waited
		   without a private network: now and then it landed inside the sandbox, and the next start ended the app instead of joining it.) */
		char b = 0;
		if (read(go[0], &b, 1) != 1 || b != 'Y') _exit(125);
		close(go[0]);
		make_root(R, id, uid, &w, &d, !net || private_net);
		sandbox_init(uid, id, &d);
	}
	close(go[0]);
	if (private_net) {
		close(up[1]);
		char b = 0;
		int bad = read(up[0], &b, 1) != 1 || b != 'U';
		close(up[0]);
		int sp = bad ? -1 : start_pasta(init, id, cg);
		if (sp > 0) net = 0;                           /* "local" without the filter: it was given no network after all */
		if (sp < 0) {
			kill(init, SIGKILL);
			waitpid(init, NULL, 0);
			fail("cannot make %s's own network (pasta did not start: see /run/vapp/%s.log)", id, id);
		}
	}
	/* Outside: remember who holds the sandbox (for joining later, and for the compositor). */
	mkdir("/run/vapp", 0700);
	char pf[300], num[24];
	snprintf(pf, sizeof pf, "/run/vapp/%s.pid", id);
	snprintf(num, sizeof num, "%d\n", (int)init);
	if (put_file(pf, num, 0600)) fprintf(stderr, "vapp: %s: cannot note its first process in %s: %s\n", id, pf, strerror(errno));
	(void)!write(go[1], "Y", 1);                       /* from here on this process's root may be the sandbox's: no more paths */
	close(go[1]);
	fprintf(stderr, "vapp: %s: started in a new sandbox (internet %s)\n", id, net ? (local_only ? "local only, on its own network" : private_net ? "allowed, on its own network" : "allowed, on the host's network") : "not allowed");
	_exit(0);
}
