/* vactivity: Activity, Voidix's task manager. Ctrl+Shift+Esc (vcomp) or the home menu. Runs as root and is
 * one of our own (trusted) apps, so it can read every process's numbers.
 *
 *   At the top, numbers only: CPU (whole laptop), memory used of total, disk read / write, network down / up, how busy the
 *   GPU is, the CPU temperature.
 *   Below: one line per app (its control group /sys/fs/cgroup/apps/ID) and one per running Voidix service (vinit's status),
 *   with CPU % (the whole laptop is 100 %), memory and disk read / write. Clicking a column header sorts by it (it starts by
 *   CPU, busiest first). Apps have an End button (after a confirmation: the whole app, all its windows, through cgroup.kill);
 *   services have none. Everything is read again every 2 seconds.
 *
 * Where the numbers come from:
 *   CPU per app      cpu.stat usage_usec of its control group (includes processes that ended in between)
 *   CPU per service  utime + stime of the service's processes (its main process and the ones it started, apps excepted)
 *   memory           the sum of the processes' Pss (smaps_rollup): shared libraries are split between their users, so the lines
 *                    add up (the kernel's memory controller is off, 2026-11-12, so there is no per-group count)
 *   disk             /proc/PID/io read_bytes and write_bytes (CONFIG_TASK_IO_ACCOUNTING, turned on for this, 2026-11-14)
 *   network per app  the byte counters of the cards in the app's own
 *                    network namespaces (/proc/PID/net/dev, every card but lo, each namespace counted once): an app on its
 *                    own network (pasta's tap card) is counted exactly; an app with a process in the laptop's network
 *                    (/proc/1/ns/net: a trusted app, or pasta itself) and no card of its own shows "not counted"; an app
 *                    whose namespaces have nothing but lo (internet not allowed) shows "off"
 *   totals           /proc/stat, /proc/meminfo (MemTotal - MemAvailable), /proc/diskstats (whole disks), /proc/net/dev (not lo)
 *   GPU              the graphics driver's numbers per open device file (/proc/PID/fdinfo: xe "drm-cycles-*" over
 *                    "drm-total-cycles-*", i915 "drm-engine-*" in ns); the busiest kind of engine is shown
 *   temperature      the thermal zone "x86_pkg_temp" (the processor package)
 *
 *   vactivity --print   two samples 2 s apart, printed as text (for the terminal and the tests); no window.
 *   vactivity --details the same with each line's memory split and its processes.
 *
 * Clicking a line opens it: what its memory is made of (own memory = Pss_Anon, program files = Pss_File,
 * shared memory = Pss_Shmem, graphics = the GPU buffers its processes' graphics clients hold, fdinfo drm-resident-*, which are
 * not in the line's Memory but in System's Graphics memory), then each process with its CPU, memory and the same split.
 * The CPU tile also shows the fastest core's clock (cpufreq cpuinfo_avg_freq).
 * For tests: VACTIVITY_APPS_CGROUP (default /sys/fs/cgroup/apps), VACTIVITY_STATUS (/run/vinit/status), VACTIVITY_APPDIR
 * (/usr/share/apps), VACTIVITY_MEMINFO (/proc/meminfo).
 */
#define _GNU_SOURCE
#include "vui.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#define INTERVAL_MS 2000
#define BACKGROUND_INTERVAL_MS 6000
/* PF_KTHREAD in the Linux /proc/PID/stat flags field. */
#define PROC_KTHREAD 0x00200000u

static const char *apps_cg = "/sys/fs/cgroup/apps", *status_file = "/run/vinit/status", *app_dir = "/usr/share/apps";
static const char *meminfo_file = "/proc/meminfo";

/* ---- small readers ------------------------------------------------------------------------------------------------------ */

static int read_file(const char *p, char *buf, size_t cap)
{
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	size_t n = 0;
	for (;;) {
		ssize_t r = read(fd, buf + n, cap - 1 - n);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		n += (size_t)r;
		if (n >= cap - 1) break;
	}
	close(fd);
	buf[n] = 0;
	return (int)n;
}

static unsigned long long field_ull(const char *text, const char *key)    /* "key value" or "key: value" lines */
{
	size_t kl = strlen(key);
	for (const char *l = text; l && *l; l = strchr(l, '\n'), l = l ? l + 1 : NULL) {
		if (!strncmp(l, key, kl) && (l[kl] == ' ' || l[kl] == ':' || l[kl] == '\t')) {
			const char *v = l + kl;
			while (*v == ' ' || *v == ':' || *v == '\t') v++;
			return strtoull(v, NULL, 10);
		}
	}
	return 0;
}

static double now_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* ---- what one sample holds ------------------------------------------------------------------------------------------------ */

struct proc {
	int pid, ppid;
	unsigned long long start;             /* start time (ticks since boot): pid + start names a process for good */
	unsigned long long ticks;             /* utime + stime */
	unsigned long long rd, wr;            /* bytes read from / written to the disk */
	int app;                              /* index into apps[] (-1: not an app's) */
	int row;                              /* the line it counts for (-1: none) */
	char comm[16];                        /* its name (/proc/PID/comm) */
	long long pss, anon, file, shm;       /* kB: Pss and its parts Pss_Anon (own), Pss_File (program files), Pss_Shmem (shared) */
	long long gpu;                        /* kB: the GPU buffers of the graphics clients it opened (fdinfo drm-resident-*) */
	double cpu;                           /* % of the whole laptop since the last sample */
};

struct row {
	char key[64];                         /* the app id, or the service name */
	char name[64];
	int icon;
	int service;
	int alive;                            /* seen in this sample */
	int pids;
	double cpu;                           /* % of the whole laptop */
	long long mem_kb;
	double rd, wr;                        /* bytes per second */
	unsigned long long usage_usec;        /* an app's cpu.stat usage_usec at the last sample (0: not read yet) */
	int svc_pid;                          /* a service's main process */
	long long anon_kb, file_kb, shm_kb;   /* mem_kb split: own memory, program files, shared memory */
	long long gpu_kb;                     /* the GPU buffers its processes opened (not in mem_kb: they are graphics memory) */
	int open;                             /* clicked open: its processes are listed under it */
	int net;                              /* NET_*: how its network is counted */
	double down, up;                      /* bytes per second through its own cards (net == NET_OWN) */
	unsigned long long net_rx, net_tx;    /* those cards' byte counters at the last sample */
	int net_known;                        /* net_rx / net_tx hold a sample */
};
enum { NET_NONE, NET_OWN, NET_HOST, NET_OFF };   /* a service; own cards; the laptop's network (not counted); only lo */

/* The tables grow as they fill (vk_grow), so they hold only what this laptop has (desktop review, 2026-12-06). */
static struct proc *procs[2];             /* the last two samples, each sorted by pid */
static int nprocs[2], procs_cap[2], cur_set;
static struct row *rows;                  /* never shrinks: a row keeps its open state and counters while it is gone */
static int nrows, rows_cap;
static int samples;                       /* how many samples were taken */
static double last_t;
static long ncpu = 1, hz = 100;

struct totals {
	double cpu;                           /* % */
	long long mem_used_kb, mem_total_kb;
	double disk_rd, disk_wr;              /* bytes / s */
	double net_down, net_up;              /* bytes / s */
	double gpu;                           /* %, < 0: unknown */
	double temp;                          /* degrees C, < -200: unknown */
	double fmax_ghz;                      /* the fastest core's clock now (cpufreq cpuinfo_avg_freq), 0: unknown */
};
static struct totals tot = { .gpu = -1, .temp = -300 };
static unsigned long long prev_cpu_all, prev_cpu_idle, prev_disk_rd, prev_disk_wr, prev_net_rx, prev_net_tx;

/* GPU: per engine class, the cycles all clients used and the clock (xe), or the ns they used (i915). */
#define MAX_CLASSES 8
#define MAX_CLIENTS 256
struct gpu_class { char name[16]; unsigned long long used, total, cap; int ns; };
static struct gpu_class gcls[2][MAX_CLASSES];
static int ngcls[2];

/* ---- the app names --------------------------------------------------------------------------------------------------------- */

struct appinfo { char id[64], name[64]; int icon; };
static struct appinfo *infos;
static int ninfos, infos_cap;

static void trim(char *s)
{
	char *a = s;
	while (isspace((unsigned char)*a)) a++;
	memmove(s, a, strlen(a) + 1);
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
}

static void load_names_in(const char *dir)
{
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t n = strlen(e->d_name);
		if (n < 5 || n > 60 || strcmp(e->d_name + n - 4, ".app")) continue;
		char p[600], text[4096];
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		if (read_file(p, text, sizeof text) < 0) continue;
		struct appinfo *g = vk_grow(infos, &infos_cap, ninfos + 1, sizeof *infos);
		if (!g) break;
		infos = g;
		struct appinfo *a = &infos[ninfos];
		snprintf(a->id, sizeof a->id, "%.*s", (int)n - 4, e->d_name);
		memcpy(a->name, a->id, sizeof a->name);
		a->icon = VK_ICON_NONE;
		char *sv = NULL;
		for (char *l = strtok_r(text, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
			char *hash = strchr(l, '#');
			if (hash && (hash == l || isspace((unsigned char)hash[-1]))) *hash = 0;
			char *eq = strchr(l, '=');
			if (!eq) continue;
			*eq = 0;
			trim(l);
			trim(eq + 1);
			if (!strcmp(l, "name") && eq[1]) snprintf(a->name, sizeof a->name, "%s", eq + 1);
			else if (!strcmp(l, "icon") && !strncmp(eq + 1, "vk:", 3)) a->icon = vk_icon_by_name(eq + 4);
		}
		ninfos++;
	}
	closedir(d);
}

static void load_names(void)
{
	ninfos = 0;
	load_names_in(app_dir);
	if (!getenv("VACTIVITY_APPDIR")) load_names_in("/var/apps");      /* what the Apps app installed; info_of finds the packages' first */
}

static const struct appinfo *info_of(const char *id)
{
	for (int i = 0; i < ninfos; i++) if (!strcmp(infos[i].id, id)) return &infos[i];
	return NULL;
}

/* ---- the rows ---------------------------------------------------------------------------------------------------------------- */

static int row_of(const char *key, int service)
{
	for (int i = 0; i < nrows; i++) if (rows[i].service == service && !strcmp(rows[i].key, key)) return i;
	struct row *g = vk_grow(rows, &rows_cap, nrows + 1, sizeof *rows);
	if (!g) return -1;
	rows = g;
	struct row *r = &rows[nrows];
	memset(r, 0, sizeof *r);
	snprintf(r->key, sizeof r->key, "%s", key);
	r->service = service;
	r->icon = VK_ICON_NONE;
	if (!service) {
		const struct appinfo *a = info_of(key);
		if (!a) { load_names(); a = info_of(key); }
		snprintf(r->name, sizeof r->name, "%s", a ? a->name : key);
		if (a) r->icon = a->icon;
	} else {
		snprintf(r->name, sizeof r->name, "%s", key);
	}
	return nrows++;
}

/* ---- one sample -------------------------------------------------------------------------------------------------------------- */

static int by_pid(const void *a, const void *b) { return ((const struct proc *)a)->pid - ((const struct proc *)b)->pid; }

static struct proc *find_proc(struct proc *set, int n, int pid)
{
	struct proc key = { .pid = pid };
	return n > 0 ? bsearch(&key, set, (size_t)n, sizeof *set, by_pid) : NULL;
}

/* The app a process belongs to: its control group is .../apps/ID[/...]. */
static int proc_app(int pid)
{
	char p[64], text[512];
	snprintf(p, sizeof p, "/proc/%d/cgroup", pid);
	if (read_file(p, text, sizeof text) <= 0) return -1;
	char *a = strstr(text, "/apps/");
	if (!a) return -1;
	a += 6;
	char id[64];
	size_t n = strcspn(a, "/\n");
	if (!n || n >= sizeof id) return -1;
	memcpy(id, a, n);
	id[n] = 0;
	return row_of(id, 0);
}

static int read_proc(int pid, struct proc *p)
{
	char path[64], text[1024];
	snprintf(path, sizeof path, "/proc/%d/stat", pid);
	if (read_file(path, text, sizeof text) <= 0) return -1;
	char *e = strrchr(text, ')');
	if (!e) return -1;
	/* after ") ": state ppid pgrp session tty tpgid flags minflt cminflt majflt cmajflt utime stime cutime cstime priority nice
	   threads itrealvalue starttime */
	char st;
	unsigned flags;
	unsigned long long utime, stime, start;
	int ppid;
	if (sscanf(e + 2, "%c %d %*d %*d %*d %*d %u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %llu",
	           &st, &ppid, &flags, &utime, &stime, &start) != 6) return -1;
	/* Kernel threads have no app, userspace memory or DRM clients. System totals account for their CPU time. */
	if (st == 'Z' || st == 'X' || (flags & PROC_KTHREAD)) return -1;
	memset(p, 0, sizeof *p);
	p->pid = pid;
	p->ppid = ppid;
	p->ticks = utime + stime;
	p->start = start;
	p->app = -1;
	p->row = -1;
	const char *comm = strchr(text, '(');
	if (comm && comm < e) {
		size_t len = (size_t)(e - comm - 1);
		if (len >= sizeof p->comm) len = sizeof p->comm - 1;
		memcpy(p->comm, comm + 1, len);
	}
	snprintf(path, sizeof path, "/proc/%d/io", pid);
	if (read_file(path, text, sizeof text) > 0) {
		p->rd = field_ull(text, "read_bytes");
		p->wr = field_ull(text, "write_bytes");
	}
	return 0;
}

/* Pss of a process (kB) and its parts: own memory (Pss_Anon), program files (Pss_File), shared memory (Pss_Shmem: memfd, tmpfs
   files mapped in). */
static void proc_pss(struct proc *p)
{
	char path[64], text[2048];
	p->pss = p->anon = p->file = p->shm = 0;
	snprintf(path, sizeof path, "/proc/%d/smaps_rollup", p->pid);
	if (read_file(path, text, sizeof text) <= 0) return;
	p->pss = (long long)field_ull(text, "Pss");
	p->anon = (long long)field_ull(text, "Pss_Anon");
	p->file = (long long)field_ull(text, "Pss_File");
	p->shm = (long long)field_ull(text, "Pss_Shmem");
}

static double gpu_res_kb, gpu_shr_kb;       /* the GPU buffers of all clients: resident, and the part shared with another client */

static void sample_gpu(struct proc *set, int n)
{
	int g = cur_set;
	ngcls[g] = 0;
	gpu_res_kb = gpu_shr_kb = 0;
	static long long seen[MAX_CLIENTS];
	int nseen = 0;
	for (int i = 0; i < n; i++) {
		char dpath[64];
		snprintf(dpath, sizeof dpath, "/proc/%d/fd", set[i].pid);
		DIR *d = opendir(dpath);
		if (!d) continue;
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.') continue;
			char lp[320], target[128];
			snprintf(lp, sizeof lp, "/proc/%d/fd/%s", set[i].pid, e->d_name);
			ssize_t tl = readlink(lp, target, sizeof target - 1);
			if (tl <= 0) continue;
			target[tl] = 0;
			if (strncmp(target, "/dev/dri/", 9)) continue;
			char ip[320], text[4096];
			snprintf(ip, sizeof ip, "/proc/%d/fdinfo/%s", set[i].pid, e->d_name);
			if (read_file(ip, text, sizeof text) <= 0 || !strstr(text, "drm-client-id")) continue;
			long long id = (long long)field_ull(text, "drm-client-id");
			/* i915 keeps its buffers in shared memory (counted from /proc/meminfo, system_lines): not again from here */
			int is_i915 = strstr(text, "drm-driver:\ti915") != NULL || strstr(text, "drm-driver: i915") != NULL;
			int dup = 0;
			for (int k = 0; k < nseen; k++) if (seen[k] == id) dup = 1;
			if (dup) continue;
			if (nseen < MAX_CLIENTS) seen[nseen++] = id;
			for (char *l = text; l && *l; l = strchr(l, '\n'), l = l ? l + 1 : NULL) {
				const char *pre[3] = { "drm-cycles-", "drm-total-cycles-", "drm-engine-" };
				for (int k = 0; k < 3; k++) {
					size_t pl = strlen(pre[k]);
					if (strncmp(l, pre[k], pl)) continue;
					if (k == 2 && !strncmp(l, "drm-engine-capacity-", 20)) continue;
					char cls[16];
					size_t cl = strcspn(l + pl, ":");
					if (!cl || cl >= sizeof cls) continue;
					memcpy(cls, l + pl, cl);
					cls[cl] = 0;
					unsigned long long v = strtoull(l + pl + cl + 1, NULL, 10);
					int c = -1;
					for (int m = 0; m < ngcls[g]; m++) if (!strcmp(gcls[g][m].name, cls)) c = m;
					if (c < 0 && ngcls[g] < MAX_CLASSES) {
						c = ngcls[g]++;
						memset(&gcls[g][c], 0, sizeof gcls[g][c]);
						snprintf(gcls[g][c].name, sizeof gcls[g][c].name, "%s", cls);
						gcls[g][c].cap = 1;
					}
					if (c < 0) continue;
					if (k == 0) gcls[g][c].used += v;
					else if (k == 1) { if (v > gcls[g][c].total) gcls[g][c].total = v; }
					else { gcls[g][c].used += v; gcls[g][c].ns = 1; }
				}
				/* memory the client's GPU buffers take (xe: drm-resident-REGION / drm-shared-REGION with a unit) */
				int isres = !strncmp(l, "drm-resident-", 13), isshr = !strncmp(l, "drm-shared-", 11);
				if ((isres || isshr) && !is_i915) {
					const char *c = strchr(l, ':');
					if (c) {
						char *end;
						double v = strtod(c + 1, &end);
						while (*end == ' ' || *end == '\t') end++;
						if (!strncmp(end, "MiB", 3)) v *= 1024; else if (!strncmp(end, "GiB", 3)) v *= 1048576; else if (!strncmp(end, "KiB", 3)) ; else v /= 1024;
						if (isres) { gpu_res_kb += v; set[i].gpu += (long long)v; } else gpu_shr_kb += v;
					}
				}
				if (!strncmp(l, "drm-engine-capacity-", 20)) {
					char cls[16];
					size_t cl = strcspn(l + 20, ":");
					if (cl && cl < sizeof cls) {
						memcpy(cls, l + 20, cl);
						cls[cl] = 0;
						for (int m = 0; m < ngcls[g]; m++) if (!strcmp(gcls[g][m].name, cls)) gcls[g][m].cap = strtoull(l + 21 + cl, NULL, 10);
					}
				}
			}
		}
		closedir(d);
	}
}

static double gpu_busy(double dt)
{
	int g = cur_set, o = !cur_set;
	if (!ngcls[g]) return -1;
	double best = 0;
	for (int c = 0; c < ngcls[g]; c++) {
		struct gpu_class *a = &gcls[g][c], *b = NULL;
		for (int m = 0; m < ngcls[o]; m++) if (!strcmp(gcls[o][m].name, a->name)) b = &gcls[o][m];
		if (!b || a->used < b->used) continue;
		double used = (double)(a->used - b->used), cap = a->cap ? (double)a->cap : 1, pct;
		if (a->ns) pct = used / (dt * 1e9 * cap) * 100;
		else {
			if (a->total <= b->total) continue;
			pct = used / ((double)(a->total - b->total) * cap) * 100;
		}
		if (pct > best) best = pct;
	}
	return best > 100 ? 100 : best;
}

/* The memory no app or service owns:
     Graphics memory  on this laptop the GPU uses normal RAM; the pictures of the windows, the screen's buffers and the apps' GPU
                      data are the graphics driver's, not any process's. = the kernel's own count of the memory the GPU
                      drivers hold (/proc/meminfo GPUActive, kernel 7.x; exact, since 2026-11-14: the estimate
                      below said 128 MB where the kernel counted 196 MB) or, on a kernel without it, what the driver's
                      clients report (xe fdinfo drm-resident-*, a buffer shared by two clients counted once); + shared memory
                      that no process has mapped (Shmem - files in memory folders - the Pss_Shmem of all processes; i915's
                      buffers are there)
     Kernel           SUnreclaim + KernelStack + PageTables + SecPageTables (the kernel's own memory that cannot be given back)
     Other            what is left of "used" (MemTotal - MemAvailable): memory folders (/run, /tmp), processes on no line
                      (process 1, ...), caches that cannot be given back at once
   The three are estimates from /proc/meminfo; together with the lines above them they add up to the total. */
static long long mi_shmem, mi_kernel, mi_gpu = -1;    /* mi_gpu: GPUActive, -1 when the kernel has no such line */
static long long mi_gpu_cache;                        /* GPUReclaim: graphics memory the driver keeps to reuse and gives back when RAM runs low */
static long long sys_graphics_kb, sys_kernel_kb, sys_other_kb, sys_gcache_kb;

static long long tmpfs_used_kb(void)
{
	char text[16384];
	if (read_file("/proc/mounts", text, sizeof text) <= 0) return 0;
	long long kb = 0;
	char *sv = NULL;
	for (char *l = strtok_r(text, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		char dev[64], dir[256], type[32];
		if (sscanf(l, "%63s %255s %31s", dev, dir, type) != 3 || strcmp(type, "tmpfs")) continue;
		struct statvfs v;
		if (statvfs(dir, &v) == 0) kb += (long long)((v.f_blocks - v.f_bfree) * (unsigned long long)v.f_frsize / 1024);
	}
	return kb;
}

static void system_lines(long long rows_kb, long long pss_shmem_kb)
{
	long long g = mi_shmem - tmpfs_used_kb() - pss_shmem_kb;
	if (g < 0) g = 0;
	/* xe (this laptop) keeps GPU buffers outside shared memory: the kernel's count, or else what its clients report (a buffer
	   shared between two clients, an app's picture that the compositor shows, is in both: counted once). */
	if (mi_gpu >= 0) g += mi_gpu;
	else {
		double x = gpu_res_kb - gpu_shr_kb / 2;
		if (x > 0) g += (long long)x;
	}
	sys_graphics_kb = g;
	sys_gcache_kb = mi_gpu >= 0 ? mi_gpu_cache : 0;
	sys_kernel_kb = mi_kernel;
	long long o = tot.mem_used_kb - rows_kb - sys_graphics_kb - sys_kernel_kb;
	sys_other_kb = o > 0 ? o : 0;
}

static void sample_totals(double dt, int first)
{
	char text[16384];
	if (read_file("/proc/stat", text, sizeof text) > 0) {
		unsigned long long v[10] = { 0 };
		sscanf(text, "cpu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9]);
		unsigned long long all = v[0] + v[1] + v[2] + v[3] + v[4] + v[5] + v[6] + v[7], idle = v[3] + v[4];
		if (!first && all > prev_cpu_all) tot.cpu = 100.0 * (double)((all - prev_cpu_all) - (idle - prev_cpu_idle)) / (double)(all - prev_cpu_all);
		prev_cpu_all = all; prev_cpu_idle = idle;
	}
	if (read_file(meminfo_file, text, sizeof text) > 0) {
		tot.mem_total_kb = (long long)field_ull(text, "MemTotal");
		tot.mem_used_kb = tot.mem_total_kb - (long long)field_ull(text, "MemAvailable");
		mi_shmem = (long long)field_ull(text, "Shmem");
		/* GPUReclaim is a cache (the kernel's TTM page pool) the kernel empties when RAM runs low, but MemAvailable does not
		   count it as available: left out of "used" and shown on a line of its own. */
		if (strstr(text, "\nGPUActive:")) {
			mi_gpu = (long long)field_ull(text, "GPUActive");
			mi_gpu_cache = (long long)field_ull(text, "GPUReclaim");
			tot.mem_used_kb -= mi_gpu_cache;
			if (tot.mem_used_kb < 0) tot.mem_used_kb = 0;
		} else mi_gpu = -1, mi_gpu_cache = 0;
		mi_kernel = (long long)(field_ull(text, "SUnreclaim") + field_ull(text, "KernelStack") + field_ull(text, "PageTables") +
		                        field_ull(text, "SecPageTables"));
	}
	if (read_file("/proc/diskstats", text, sizeof text) > 0) {
		unsigned long long rd = 0, wr = 0;
		char *sv = NULL;
		for (char *l = strtok_r(text, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
			unsigned maj, mnr;
			char name[64];
			unsigned long long f[8];
			if (sscanf(l, "%u %u %63s %llu %llu %llu %llu %llu %llu %llu %llu", &maj, &mnr, name, &f[0], &f[1], &f[2], &f[3], &f[4], &f[5], &f[6], &f[7]) != 11) continue;
			/* whole disks only (their partitions and the encrypted layer on top would count the same bytes again) */
			char sys[128];
			snprintf(sys, sizeof sys, "/sys/block/%s/device", name);
			if (access(sys, F_OK)) continue;
			rd += f[2] * 512; wr += f[6] * 512;
		}
		if (!first) { tot.disk_rd = (double)(rd - prev_disk_rd) / dt; tot.disk_wr = (double)(wr - prev_disk_wr) / dt; }
		prev_disk_rd = rd; prev_disk_wr = wr;
	}
	if (read_file("/proc/net/dev", text, sizeof text) > 0) {
		unsigned long long rx = 0, tx = 0;
		char *sv = NULL;
		for (char *l = strtok_r(text, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
			char *c = strchr(l, ':');
			if (!c) continue;
			*c = 0;
			char *nm = l;
			while (*nm == ' ') nm++;
			if (!strcmp(nm, "lo")) continue;
			unsigned long long f[9];
			if (sscanf(c + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu", &f[0], &f[1], &f[2], &f[3], &f[4], &f[5], &f[6], &f[7], &f[8]) != 9) continue;
			rx += f[0]; tx += f[8];
		}
		if (!first && rx >= prev_net_rx && tx >= prev_net_tx) { tot.net_down = (double)(rx - prev_net_rx) / dt; tot.net_up = (double)(tx - prev_net_tx) / dt; }
		prev_net_rx = rx; prev_net_tx = tx;
	}
	/* the fastest core's clock now: a high number while the processor is barely busy is it boosting. cpuinfo_avg_freq is what the
	   core really ran at, counted by the processor. scaling_cur_freq was that too until Linux 6.14; since then it is the lowest
	   clock there is (0.4 GHz, always), and only good for a kernel that has no cpuinfo_avg_freq. */
	static const char *clock_file;
	if (!clock_file) clock_file = !access("/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_avg_freq", R_OK) ? "cpuinfo_avg_freq" : "scaling_cur_freq";
	tot.fmax_ghz = 0;
	for (int c = 0; c < 256; c++) {
		char p[96], t[32];
		snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/%s", c, clock_file);
		if (read_file(p, t, sizeof t) <= 0) { if (c >= ncpu) break; continue; }
		double g = atof(t) / 1e6;
		if (g > tot.fmax_ghz) tot.fmax_ghz = g;
	}
	static char tzone[320];
	static int tz_looked;
	if (!tz_looked) {
		tz_looked = 1;
		DIR *d = opendir("/sys/class/thermal");
		struct dirent *e;
		while (d && (e = readdir(d))) {
			if (strncmp(e->d_name, "thermal_zone", 12)) continue;
			char p[320], t[64];
			snprintf(p, sizeof p, "/sys/class/thermal/%s/type", e->d_name);
			if (read_file(p, t, sizeof t) > 0 && !strncmp(t, "x86_pkg_temp", 12)) snprintf(tzone, sizeof tzone, "/sys/class/thermal/%s/temp", e->d_name);
		}
		if (d) closedir(d);
	}
	if (tzone[0] && read_file(tzone, text, 64) > 0) tot.temp = atoi(text) / 1000.0;
}

/* The cards of the network namespace process `pid` is in: the bytes in and out of all of them but lo; 0 when there is none. */
static int ns_bytes(int pid, unsigned long long *rx, unsigned long long *tx)
{
	char p[64], text[4096];
	snprintf(p, sizeof p, "/proc/%d/net/dev", pid);
	if (read_file(p, text, sizeof text) <= 0) return 0;
	int cards = 0;
	char *sv = NULL;
	for (char *l = strtok_r(text, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
		char *c = strchr(l, ':');
		if (!c) continue;                                          /* the two heading lines */
		*c = 0;
		while (*l == ' ') l++;
		if (!strcmp(l, "lo")) continue;
		unsigned long long v[9];
		if (sscanf(c + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8]) != 9) continue;
		*rx += v[0]; *tx += v[8];
		cards++;
	}
	return cards;
}

/* Each app's network: see "network per app" at the top. */
static void sample_net(const struct proc *cur, int n, double dt, int first)
{
	struct stat st;
	ino_t host = stat("/proc/1/ns/net", &st) == 0 ? st.st_ino : 0;
	enum { MAXNS = 16 };
	for (int r = 0; r < nrows; r++) {
		struct row *w = &rows[r];
		if (w->service || !w->alive) continue;
		ino_t seen[MAXNS];
		int nseen = 0, on_host = 0, cards = 0;
		unsigned long long rx = 0, tx = 0;
		for (int i = 0; i < n; i++) {
			if (cur[i].row != r) continue;
			char p[64];
			snprintf(p, sizeof p, "/proc/%d/ns/net", cur[i].pid);
			if (stat(p, &st)) continue;
			if (st.st_ino == host) { on_host = 1; continue; }
			int dup = 0;
			for (int k = 0; k < nseen; k++) if (seen[k] == st.st_ino) dup = 1;
			if (dup || nseen == MAXNS) continue;
			seen[nseen++] = st.st_ino;
			cards += ns_bytes(cur[i].pid, &rx, &tx);
		}
		int state = cards ? NET_OWN : on_host ? NET_HOST : NET_OFF;
		w->down = w->up = 0;
		if (state == NET_OWN && w->net == NET_OWN && w->net_known && !first && dt > 0) {
			/* a counter that went back belongs to a namespace that is new since the last sample: all of it is new */
			w->down = (double)(rx >= w->net_rx ? rx - w->net_rx : rx) / dt;
			w->up = (double)(tx >= w->net_tx ? tx - w->net_tx : tx) / dt;
		}
		w->net = state;
		w->net_rx = rx; w->net_tx = tx; w->net_known = state == NET_OWN;
	}
}

static void sample(void)
{
	double t = now_s(), dt = samples ? t - last_t : 0;
	int first = samples == 0;
	cur_set = !cur_set;
	struct proc *cur = procs[cur_set], *old = procs[!cur_set];
	int nold = nprocs[!cur_set], n = 0;
	for (int i = 0; i < nrows; i++) {
		struct row *w = &rows[i];
		w->alive = 0; w->pids = 0; w->mem_kb = 0; w->rd = w->wr = 0; w->cpu = 0; w->svc_pid = 0;
		w->anon_kb = w->file_kb = w->shm_kb = w->gpu_kb = 0;
	}

	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0])) continue;
		struct proc *g = vk_grow(cur, &procs_cap[cur_set], n + 1, sizeof *cur);
		if (!g) break;
		procs[cur_set] = cur = g;
		int pid = atoi(e->d_name);
		if (read_proc(pid, &cur[n])) continue;
		cur[n].app = proc_app(pid);
		n++;
	}
	if (d) closedir(d);
	if (n > 1) qsort(cur, (size_t)n, sizeof *cur, by_pid);
	nprocs[cur_set] = n;

	/* the services: vinit's status (name state pid ...); each counts its main process and those it started (not apps) */
	char text[16384];
	if (read_file(status_file, text, sizeof text) > 0) {
		int line = 0;
		char *sv = NULL;
		for (char *l = strtok_r(text, "\n", &sv); l; l = strtok_r(NULL, "\n", &sv)) {
			if (line++ == 0) continue;
			char name[64], state[32];
			int pid;
			if (sscanf(l, "%63s %31s %d", name, state, &pid) != 3 || pid <= 0) continue;
			int r = row_of(name, 1);
			if (r >= 0) { rows[r].svc_pid = pid; rows[r].alive = 1; }
		}
	}
	for (int i = 0; i < n; i++) {
		if (cur[i].app >= 0) { cur[i].row = cur[i].app; continue; }
		int p = cur[i].pid;
		for (int depth = 0; p > 1 && depth < 64 && cur[i].row < 0; depth++) {
			for (int r = 0; r < nrows; r++) if (rows[r].service && rows[r].svc_pid == p) { cur[i].row = r; break; }
			if (cur[i].row >= 0) break;
			struct proc *pp = find_proc(cur, n, p);
			if (!pp) break;
			if (pp->app >= 0) break;
			p = pp->ppid;
		}
	}
	long long rows_kb = 0, pss_shmem_kb = 0;
	for (int i = 0; i < n; i++) {
		proc_pss(&cur[i]);
		long long pss = cur[i].pss;
		pss_shmem_kb += cur[i].shm;
		struct proc *o = find_proc(old, nold, cur[i].pid);
		if (o && o->start != cur[i].start) o = NULL;
		if (!first && dt > 0) {
			unsigned long long dtk = o ? (cur[i].ticks >= o->ticks ? cur[i].ticks - o->ticks : 0) : cur[i].ticks;
			cur[i].cpu = (double)dtk / (double)hz / dt / (double)ncpu * 100;
		}
		int r = cur[i].row;
		if (r < 0) continue;
		struct row *w = &rows[r];
		w->alive = 1;
		w->pids++;
		w->mem_kb += pss;
		w->anon_kb += cur[i].anon; w->file_kb += cur[i].file; w->shm_kb += cur[i].shm;
		rows_kb += pss;
		if (first) continue;
		if (o) {
			if (cur[i].rd >= o->rd) w->rd += (double)(cur[i].rd - o->rd);
			if (cur[i].wr >= o->wr) w->wr += (double)(cur[i].wr - o->wr);
			if (w->service && cur[i].ticks >= o->ticks) w->cpu += (double)(cur[i].ticks - o->ticks);
		} else {                                                       /* started since the last sample: all of it is new */
			w->rd += (double)cur[i].rd; w->wr += (double)cur[i].wr;
			if (w->service) w->cpu += (double)cur[i].ticks;
		}
	}
	for (int r = 0; r < nrows; r++) {
		struct row *w = &rows[r];
		if (!w->alive) continue;
		if (dt > 0) { w->rd /= dt; w->wr /= dt; }
		if (w->service) { if (dt > 0) w->cpu = w->cpu / (double)hz / dt / (double)ncpu * 100; continue; }
		char p[400];
		snprintf(p, sizeof p, "%.300s/%.63s/cpu.stat", apps_cg, w->key);
		unsigned long long u = 0;
		if (read_file(p, text, sizeof text) > 0) u = field_ull(text, "usage_usec");
		if (!first && w->usage_usec && u >= w->usage_usec && dt > 0) w->cpu = (double)(u - w->usage_usec) / 1e6 / dt / (double)ncpu * 100;
		w->usage_usec = u;
	}
	sample_net(cur, n, dt, first);
	sample_totals(dt, first);
	sample_gpu(cur, n);
	for (int i = 0; i < n; i++) if (cur[i].row >= 0) rows[cur[i].row].gpu_kb += cur[i].gpu;
	system_lines(rows_kb, pss_shmem_kb);
	tot.gpu = first ? -1 : gpu_busy(dt);
	last_t = t;
	samples++;
}

/* ---- text for numbers ------------------------------------------------------------------------------------------------------ */

static void fmt_bytes(char *o, size_t n, double b)              /* memory */
{
	if (b >= 1e9) snprintf(o, n, "%.1f GB", b / 1e9);
	else if (b >= 1e6) snprintf(o, n, "%.0f MB", b / 1e6);
	else snprintf(o, n, "%.0f KB", b / 1e3);
}

static void fmt_rate(char *o, size_t n, double b)               /* per second */
{
	if (b >= 1e9) snprintf(o, n, "%.1f GB/s", b / 1e9);
	else if (b >= 1e6) snprintf(o, n, "%.1f MB/s", b / 1e6);
	else if (b >= 1e3) snprintf(o, n, "%.0f KB/s", b / 1e3);
	else snprintf(o, n, "0 KB/s");
}

/* ---- sorting --------------------------------------------------------------------------------------------------------------- */

enum { COL_NAME, COL_CPU, COL_MEM, COL_DISK, COL_NET };
static int sort_col = COL_CPU, reversed;

static int cmp_rows(const void *pa, const void *pb)
{
	const struct row *a = &rows[*(const int *)pa], *b = &rows[*(const int *)pb];
	if (reversed) { const struct row *tmp = a; a = b; b = tmp; }
	double x = 0, y = 0;
	switch (sort_col) {
	case COL_NAME: return strcasecmp(a->name, b->name);
	case COL_CPU: x = a->cpu; y = b->cpu; break;
	case COL_MEM: x = (double)a->mem_kb; y = (double)b->mem_kb; break;
	case COL_DISK: x = a->rd + a->wr; y = b->rd + b->wr; break;
	case COL_NET: x = a->down + a->up; y = b->down + b->up; break;
	}
	if (x != y) return x < y ? 1 : -1;                              /* biggest first */
	return strcasecmp(a->name, b->name);
}

/* The rows of apps (service 0) or services that are running, in the sort order: *out points to them until the next call. */
static int list_rows(int service, const int **out)
{
	static int *order, order_cap;
	int k = 0;
	int *g = vk_grow(order, &order_cap, nrows, sizeof *order);
	if (!g) { *out = order; return 0; }
	order = g;
	for (int i = 0; i < nrows; i++) if (rows[i].alive && rows[i].service == service && rows[i].pids) order[k++] = i;
	if (k > 1) qsort(order, (size_t)k, sizeof *order, cmp_rows);
	*out = order;
	return k;
}

/* ---- ending an app ------------------------------------------------------------------------------------------------------------ */

static char confirm_key[64], note[200];
static struct vwin *win;
static long long next_at, quit_at;                            /* the next sample; the end of a timed test run (--secs) */
static long long note_until;              /* a note that is not a question goes away by itself */

static void schedule_timer(struct vwin *w)
{
	long long due = next_at;
	if (quit_at && quit_at < due) due = quit_at;
	if (!confirm_key[0] && note[0] && note_until && note_until < due) due = note_until;
	vwin_wake_at(w, due);
}

static void end_app(const char *id)
{
	char p[400];
	snprintf(p, sizeof p, "%.300s/%.63s/cgroup.kill", apps_cg, id);
	int fd = open(p, O_WRONLY | O_CLOEXEC);
	int ok = fd >= 0 && write(fd, "1", 1) == 1;
	if (fd >= 0) close(fd);
	const struct appinfo *a = info_of(id);
	snprintf(note, sizeof note, ok ? "%s was ended." : "%s could not be ended.", a ? a->name : id);
	note_until = vwin_now_ms() + 6000;
	next_at = vwin_now_ms() + 300;                                 /* look again at once: the ended app leaves the list */
	schedule_timer(win);
}

/* ---- the window ----------------------------------------------------------------------------------------------------------------- */

static struct vui ui;
static int list_off, list_h;

static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

static void tile(int x, int y, int w, int h, const char *label, const char *value, const char *sub)
{
	vui_card(&ui, R(x, y, w, h));
	int px = x + S(&ui, LOOK_INSET), pw = w - S(&ui, 2 * LOOK_INSET);
	vui_text(&ui, px, y + S(&ui, 10), S(&ui, 18), label, S(&ui, 12), C_TEXT2, VK_SEMIBOLD, pw);
	vui_text(&ui, px, y + S(&ui, 30), S(&ui, 30), value, S(&ui, LOOK_GROUP), C_TEXT, VK_SEMIBOLD, pw);
	if (sub && sub[0]) vui_text(&ui, px, y + S(&ui, 62), S(&ui, 18), sub, S(&ui, 12), C_TEXT2, VK_REGULAR, pw);
}

static void draw_tiles(int x, int y, int w, int *bottom)
{
	char v[6][64], s[6][64];
	const char *lab[6] = { "CPU", "Memory", "Disk read", "Network down", "GPU", "Temperature" };
	if (samples > 1) snprintf(v[0], sizeof v[0], "%.0f%%", tot.cpu); else snprintf(v[0], sizeof v[0], "...");
	if (tot.fmax_ghz > 0) snprintf(s[0], sizeof s[0], "fastest core %.1f GHz \xc2\xb7 %ld cores", tot.fmax_ghz, ncpu);
	else snprintf(s[0], sizeof s[0], "%ld cores", ncpu);
	fmt_bytes(v[1], sizeof v[1], (double)tot.mem_used_kb * 1024);
	char t[48];
	fmt_bytes(t, sizeof t, (double)tot.mem_total_kb * 1024);
	snprintf(s[1], sizeof s[1], "of %s", t);
	fmt_rate(v[2], sizeof v[2], tot.disk_rd);
	fmt_rate(t, sizeof t, tot.disk_wr); snprintf(s[2], sizeof s[2], "Write %s", t);
	fmt_rate(v[3], sizeof v[3], tot.net_down);
	fmt_rate(t, sizeof t, tot.net_up); snprintf(s[3], sizeof s[3], "Up %s", t);
	if (tot.gpu >= 0) snprintf(v[4], sizeof v[4], "%.0f%%", tot.gpu); else snprintf(v[4], sizeof v[4], samples > 1 ? "-" : "...");
	snprintf(s[4], sizeof s[4], "%s", tot.gpu >= 0 ? "busiest engine" : samples > 1 ? "no app uses it" : "");
	if (tot.temp > -200) snprintf(v[5], sizeof v[5], "%.0f °C", tot.temp); else snprintf(v[5], sizeof v[5], "-");
	snprintf(s[5], sizeof s[5], "processor");
	int gap = S(&ui, LOOK_GAP), per = 6;
	if ((w - 5 * gap) / 6 < S(&ui, 190)) per = 3;                 /* the lines under the numbers need room: two rows of three */
	int tw = (w - (per - 1) * gap) / per, th = S(&ui, 88);
	for (int i = 0; i < 6; i++) {
		int cx = x + (i % per) * (tw + gap), cy = y + (i / per) * (th + gap);
		tile(cx, cy, tw, th, lab[i], v[i], s[i]);
	}
	*bottom = y + (6 / per) * (th + gap);
}

struct cols { int name, cpu, mem, disk, net, end, right; };

/* The Network column's text for a line: "1.2 MB/s / 40 KB/s", "not counted", "off", or "-" for a service. */
static void fmt_net(char *o, size_t n, const struct row *w)
{
	char a[48], b[48];
	switch (w->service ? NET_NONE : w->net) {
	case NET_OWN: fmt_rate(a, sizeof a, w->down); fmt_rate(b, sizeof b, w->up); snprintf(o, n, "%s / %s", a, b); break;
	case NET_HOST: snprintf(o, n, "not counted"); break;
	case NET_OFF: snprintf(o, n, "off"); break;
	default: snprintf(o, n, "-");
	}
}

static void header(struct cols c, int y)
{
	const char *t[5] = { "Name", "CPU", "Memory", "Disk (read / write)", "Network (down / up)" };
	int xs[5] = { c.name, c.cpu, c.mem, c.disk, c.net };
	int ws[5] = { c.cpu - c.name, c.mem - c.cpu, c.disk - c.mem, c.net - c.disk, c.end - c.net };
	for (int k = 0; k < 5; k++) {
		if (ws[k] <= 0) continue;                     /* left out (draw_whole) */
		struct vui_rect r = R(xs[k] - S(&ui, 6), y, ws[k], S(&ui, 30));
		if (vui_row(&ui, r, 0, (float)S(&ui, 6))) { reversed = sort_col == k && !reversed; sort_col = k; list_off = 0; vwin_redraw(win); }
		char lab[64];
		snprintf(lab, sizeof lab, "%s%s", t[k], sort_col == k ? ((k == COL_NAME) != reversed ? "  \xe2\x86\x91" : "  \xe2\x86\x93") : "");
		vui_text(&ui, xs[k], y, S(&ui, 30), lab, S(&ui, 12), sort_col == k ? C_LIGHT : C_TEXT2, VK_SEMIBOLD, ws[k] - S(&ui, 8));
	}
}

/* "own 120 MB · files 40 MB · shared 5 MB · graphics 300 MB" (short) or the long words (the app's own line). */
static void fmt_split(char *o, size_t n, long long anon, long long file, long long shm, long long gpu, int lng)
{
	char a[24], f[24], h[24], g[24];
	fmt_bytes(a, sizeof a, (double)anon * 1024);
	fmt_bytes(f, sizeof f, (double)file * 1024);
	fmt_bytes(h, sizeof h, (double)shm * 1024);
	fmt_bytes(g, sizeof g, (double)gpu * 1024);
	const char *dot = " \xc2\xb7 ";
	if (lng) snprintf(o, n, "Own memory %s%sprogram files %s%sshared %s%sgraphics %s", a, dot, f, dot, h, dot, g);
	else snprintf(o, n, "own %s%sfiles %s%sshared %s%sgfx %s", a, dot, f, dot, h, dot, g);
}

static int by_pss(const void *pa, const void *pb)
{
	const struct proc *a = *(const struct proc *const *)pa, *b = *(const struct proc *const *)pb;
	if (a->pss != b->pss) return a->pss < b->pss ? 1 : -1;
	return a->pid - b->pid;
}

/* The lines under an opened row: what its memory is made of, then each of its processes (biggest first). */
static int draw_details(struct cols c, int y, int r)
{
	struct row *w = &rows[r];
	int lh = S(&ui, 28), ind = c.name + S(&ui, 32);
	char b[200];
	fmt_split(b, sizeof b, w->anon_kb, w->file_kb, w->shm_kb, w->gpu_kb, 1);
	vui_text(&ui, ind, y, lh, b, S(&ui, 12), C_TEXT2, VK_REGULAR, c.right - ind);
	y += lh;
	static struct proc **list;
	static int list_cap;
	int n = 0, np = nprocs[cur_set];
	for (int i = 0; i < np; i++) n += procs[cur_set][i].row == r;
	struct proc **g = vk_grow(list, &list_cap, n, sizeof *list);
	if (!g) return y + S(&ui, 6);
	list = g;
	n = 0;
	for (int i = 0; i < np; i++) if (procs[cur_set][i].row == r) list[n++] = &procs[cur_set][i];
	if (n > 1) qsort(list, (size_t)n, sizeof *list, by_pss);
	for (int i = 0; i < n; i++) {
		struct proc *p = list[i];
		char nm[48];
		snprintf(nm, sizeof nm, "%s  %d", p->comm[0] ? p->comm : "?", p->pid);
		vui_text(&ui, ind, y, lh, nm, S(&ui, 12), C_TEXT, VK_REGULAR, c.cpu - ind - S(&ui, 8));
		if (samples > 1) snprintf(b, sizeof b, "%.1f%%", p->cpu); else snprintf(b, sizeof b, "...");
		vui_text(&ui, c.cpu, y, lh, b, S(&ui, 12), C_TEXT, VK_REGULAR, c.mem - c.cpu);
		fmt_bytes(b, sizeof b, (double)p->pss * 1024);
		vui_text(&ui, c.mem, y, lh, b, S(&ui, 12), C_TEXT, VK_REGULAR, c.disk - c.mem);
		fmt_split(b, sizeof b, p->anon, p->file, p->shm, p->gpu, 0);
		vui_text(&ui, c.disk, y, lh, b, S(&ui, 11), C_TEXT2, VK_REGULAR, c.right - c.disk);
		y += lh;
	}
	return y + S(&ui, 6);
}

static int draw_rows(struct cols c, int y, const int *idx, int k, int service)
{
	int rh = S(&ui, 40);
	for (int i = 0; i < k; i++) {
		struct row *w = &rows[idx[i]];
		int ry = y;
		y += rh;
		if (i) vui_divider(&ui, c.name, ry, c.right - c.name);
		/* a click on the row (not on its End button) opens or closes the list of its processes */
		if (vui_row(&ui, R(c.name - S(&ui, 18), ry + S(&ui, 2), c.right - c.name + S(&ui, 24), rh - S(&ui, 4)), w->open, (float)S(&ui, 10))) w->open = !w->open;
		vk_icon(ui.cv, w->open ? VK_ICON_DOWN : VK_ICON_RIGHT, VX(&ui, c.name - S(&ui, 17)), VY(&ui, ry + (rh - S(&ui, 14)) / 2), S(&ui, 14), C_TEXT2);
		int isz = S(&ui, 22), tx = c.name;
		if (!service) {
			int ic = w->icon != VK_ICON_NONE ? w->icon : VK_ICON_APP;
			vk_icon(ui.cv, ic, VX(&ui, c.name), VY(&ui, ry + (rh - isz) / 2), isz, C_LIGHT);
			tx += isz + S(&ui, 10);
		}
		vui_text(&ui, tx, ry, rh, w->name, S(&ui, 14), C_TEXT, service ? VK_REGULAR : VK_SEMIBOLD, c.cpu - tx - S(&ui, 8));
		char b[64], b2[48];
		if (samples > 1) snprintf(b, sizeof b, "%.1f%%", w->cpu); else snprintf(b, sizeof b, "...");
		vui_text(&ui, c.cpu, ry, rh, b, S(&ui, 14), w->cpu >= 25 ? C_LIGHT : C_TEXT, VK_REGULAR, c.mem - c.cpu);
		fmt_bytes(b, sizeof b, (double)w->mem_kb * 1024);
		vui_text(&ui, c.mem, ry, rh, b, S(&ui, 14), C_TEXT, VK_REGULAR, c.disk - c.mem);
		fmt_rate(b, sizeof b, w->rd);
		fmt_rate(b2, sizeof b2, w->wr);
		char d2[120];
		snprintf(d2, sizeof d2, "%s / %s", b, b2);
		if (c.net > c.disk) vui_text(&ui, c.disk, ry, rh, d2, S(&ui, 13), (w->rd + w->wr) >= 1e6 ? C_LIGHT : C_TEXT2, VK_REGULAR, c.net - c.disk);
		fmt_net(d2, sizeof d2, w);
		if (c.end > c.net) vui_text(&ui, c.net, ry, rh, d2, S(&ui, 13), (w->down + w->up) >= 1e6 ? C_LIGHT : C_TEXT2, VK_REGULAR, c.end - c.net);
		if (w->open) y = draw_details(c, y, idx[i]);
		if (service || !strcmp(w->key, "activity")) continue;
		int bh = S(&ui, 28), by = ry + (rh - bh) / 2;
		if (!strcmp(confirm_key, w->key)) {
			int bw = S(&ui, 66);
			if (vui_button(&ui, R(c.right - 2 * bw - S(&ui, 6), by, bw, bh), "Cancel", 0, 1)) { confirm_key[0] = 0; note[0] = 0; }
			if (vui_button(&ui, R(c.right - bw, by, bw, bh), "End", 2, 1)) { end_app(w->key); confirm_key[0] = 0; }
		} else if (vui_button(&ui, R(c.right - S(&ui, 66), by, S(&ui, 66), bh), "End", 0, 1)) {
			snprintf(confirm_key, sizeof confirm_key, "%s", w->key);
			snprintf(note, sizeof note, "End %s? Anything not saved in it is lost.", w->name);
			note_until = 0;
		}
	}
	return y;
}

/* The list (apps, services, system lines) from content row `ly` on; returns the height it needs (for the scroll area). */
static int draw_list(struct cols c, struct vui_rect area, int w)
{
	const int *idx;
	int ly = area.y + S(&ui, 6);
	vui_text(&ui, c.name, ly, S(&ui, 24), "Apps", S(&ui, 13), C_TEXT2, VK_SEMIBOLD, w);
	ly += S(&ui, 24);
	int k = list_rows(0, &idx);
	if (!k) { vui_text(&ui, c.name, ly, S(&ui, 36), "No apps running.", S(&ui, 13), C_TEXT2, VK_REGULAR, w); ly += S(&ui, 36); }
	else ly = draw_rows(c, ly, idx, k, 0);
	ly += S(&ui, 14);
	vui_text(&ui, c.name, ly, S(&ui, 24), "Voidix services", S(&ui, 13), C_TEXT2, VK_SEMIBOLD, w);
	ly += S(&ui, 24);
	k = list_rows(1, &idx);
	ly = draw_rows(c, ly, idx, k, 1);
	ly += S(&ui, 14);
	vui_text(&ui, c.name, ly, S(&ui, 24), "System (memory no app or service owns)", S(&ui, 13), C_TEXT2, VK_SEMIBOLD, w);
	ly += S(&ui, 24);
	const char *sn[4] = { "Graphics memory", "Kernel", "Other (caches, small programs)", "Graphics cache (given back when needed)" };
	long long sv[4] = { sys_graphics_kb, sys_kernel_kb, sys_other_kb, sys_gcache_kb };
	int rh = S(&ui, 40), nsys = sys_gcache_kb > 0 ? 4 : 3;
	for (int i = 0; i < nsys; i++) {
		int ry = ly + i * rh, dim = i == 3;   /* the cache is not part of the total above: shown in the quiet colour */
		if (i) vui_divider(&ui, c.name, ry, c.right - c.name);
		vui_text(&ui, c.name, ry, rh, sn[i], S(&ui, 14), dim ? C_TEXT2 : C_TEXT, VK_REGULAR, c.cpu - c.name - S(&ui, 8));
		vui_text(&ui, c.cpu, ry, rh, "-", S(&ui, 14), C_TEXT2, VK_REGULAR, c.mem - c.cpu);
		char b[48];
		fmt_bytes(b, sizeof b, (double)sv[i] * 1024);
		vui_text(&ui, c.mem, ry, rh, b, S(&ui, 14), dim ? C_TEXT2 : C_TEXT, VK_REGULAR, c.disk - c.mem);
		if (c.net > c.disk) vui_text(&ui, c.disk, ry, rh, dim ? "not counted" : "-", S(&ui, 13), C_TEXT2, VK_REGULAR, c.net - c.disk);
		if (c.end > c.net) vui_text(&ui, c.net, ry, rh, "-", S(&ui, 13), C_TEXT2, VK_REGULAR, c.end - c.net);
	}
	ly += nsys * rh;
	return ly - area.y + S(&ui, 12);
}

/* The scroll bar's thumb (window rows ty .. ty + th - 1), 0 high when the list fits. */
static void thumb_of(struct vui_rect area, int lh, int off, int *ty, int *th)
{
	*ty = *th = 0;
	if (lh <= area.h) return;
	*th = (int)((long long)area.h * area.h / lh);
	*ty = area.y + (int)((long long)off * area.h / lh);
}

static void draw_thumb(struct vk_canvas *cv, struct vui_rect area, int ty, int th)
{
	if (th > 0) vk_rrect(cv, (float)(area.x + area.w - S(&ui, 6)), (float)(ty + S(&ui, 2)), (float)S(&ui, 4), (float)(th - S(&ui, 4)), (float)S(&ui, 2), C_OFF);
}

/* Scrolling the list alone. The list's rows already in the picture are
   moved (memmove here, and the compositor moves its own copy: vwin_moved, scrolling on the GPU), and only these are drawn
   again: the rows that came in, the rows around the pointer (the row under it lights up, the one it leaves goes dark) and the
   scroll bar. Everything else draws the whole window: a new sample (every 2 s), a click, a key, a held button, the focus, a
   note, another size, the pointer outside the list, a jump of a whole page. */
static struct { int valid, w, h, off, mx, my, list_h, ty, th, lw; struct vui_rect area; struct cols c; } last;
static int full_due = 1;
/* For the tests (tests/vcomp-headless/activity-scroll.sh): VACTIVITY_FULL draws every picture whole (as before);
   VACTIVITY_CHECK draws the whole window again after every scroll-only picture, into a picture of its own, and says on
   stderr how many rows differ ("activity check: ..."); VACTIVITY_INTERVAL_MS changes the 2 s between samples. */
static int force_full, check_scroll, interval_ms = INTERVAL_MS;
static long fast_pictures, sent_rows, moved_rows;

static int in_rect(struct vui_rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

static int scroll_only(struct vwin *wv, struct vk_canvas *cv)
{
	struct vui_rect a = last.area;
	if (force_full || full_due || !last.valid || wv->fresh || cv->w != last.w || cv->h != last.h || a.y + a.h > cv->h) return 0;
	if (ui.click || ui.rclick || ui.press || ui.nkeys || ui.down || ui.active >= 0) return 0;
	if ((last.mx >= 0 && !in_rect(a, last.mx, last.my)) || (ui.mx >= 0 && !in_rect(a, ui.mx, ui.my))) return 0;
	int max = last.list_h > a.h ? last.list_h - a.h : 0, off = last.off;
	if (ui.recoil.peak) return 0;
	if (ui.scroll && ui.mx >= 0) {
		off += ui.scroll;
		if (max && !wv->scroll_wheel && (off < 0 || off > max)) return 0;
	}
	off = off > max ? max : off < 0 ? 0 : off;
	int d = off - last.off;
	if (d >= a.h || -d >= a.h) return 0;
	ui.scroll = 0;
	size_t stride = (size_t)(cv->stride ? cv->stride : cv->w);
	if (d > 0) memmove(vk_row(cv, a.y), vk_row(cv, a.y + d), (size_t)(a.h - d) * stride * 4);
	else if (d < 0) memmove(vk_row(cv, a.y - d), vk_row(cv, a.y), (size_t)(a.h + d) * stride * 4);
	/* the parts to draw again (window rows), merged and kept inside the list */
	int band[3][2], nb = 0, R = S(&ui, 44);
	if (d > 0) { band[nb][0] = a.y + a.h - d; band[nb][1] = a.y + a.h; nb++; }
	if (d < 0) { band[nb][0] = a.y; band[nb][1] = a.y - d; nb++; }
	if (last.my >= 0) { band[nb][0] = last.my - d - R; band[nb][1] = last.my - d + R; nb++; }
	if (ui.my >= 0) { band[nb][0] = ui.my - R; band[nb][1] = ui.my + R; nb++; }
	for (int i = 0; i < nb; i++) {
		if (band[i][0] < a.y) band[i][0] = a.y;
		if (band[i][1] > a.y + a.h) band[i][1] = a.y + a.h;
	}
	for (int i = 0; i < nb; i++)                        /* sorted by start (at most three) */
		for (int j = i + 1; j < nb; j++)
			if (band[j][0] < band[i][0]) { int t0 = band[i][0], t1 = band[i][1]; band[i][0] = band[j][0]; band[i][1] = band[j][1]; band[j][0] = t0; band[j][1] = t1; }
	int m = 0;
	for (int i = 0; i < nb; i++) {
		if (band[i][1] <= band[i][0]) continue;
		if (m && band[i][0] <= band[m - 1][1]) { if (band[i][1] > band[m - 1][1]) band[m - 1][1] = band[i][1]; }
		else { band[m][0] = band[i][0]; band[m][1] = band[i][1]; m++; }
	}
	list_off = off;
	/* the scroll bar: its old place (moved with the rows) and its new one */
	int ty, th;
	thumb_of(a, last.list_h, off, &ty, &th);
	int bx = a.x + a.w - S(&ui, 6), bw = S(&ui, 4), t0 = a.y + a.h, t1 = a.y;
	if (last.th > 0) { t0 = last.ty - d; t1 = last.ty - d + last.th; }
	if (th > 0) { if (ty < t0) t0 = ty; if (ty + th > t1) t1 = ty + th; }
	if (t0 < a.y) t0 = a.y;
	if (t1 > a.y + a.h) t1 = a.y + a.h;
	/* What these rows hold now (the moved picture), so that only the rows that really change are sent: most of the rows
	   around the pointer and of the bar come out the same. */
	int rng[4][2], nr = 0;
	for (int i = 0; i < m; i++) { rng[nr][0] = band[i][0]; rng[nr][1] = band[i][1]; nr++; }
	if (t1 > t0) { rng[nr][0] = t0; rng[nr][1] = t1; nr++; }
	size_t rows_kept = 0, wpx = (size_t)cv->w;
	for (int i = 0; i < nr; i++) rows_kept += (size_t)(rng[i][1] - rng[i][0]);
	uint32_t *was = rows_kept ? malloc(rows_kept * wpx * 4) : NULL;
	if (was) {
		size_t o = 0;
		for (int i = 0; i < nr; i++) for (int y = rng[i][0]; y < rng[i][1]; y++, o++) memcpy(was + o * wpx, vk_row(cv, y), wpx * 4);
	}
	for (int i = 0; i < m; i++) {
		for (int y = band[i][0]; y < band[i][1]; y++) { uint32_t *row = vk_row(cv, y); for (int x = 0; x < cv->w; x++) row[x] = C_BG; }
		vui_scroll_part(&ui, a, band[i][0], band[i][1], off);
		draw_list(last.c, a, last.lw);
		vui_scroll_end(&ui);
	}
	if (t1 > t0) {
		for (int y = t0; y < t1; y++) { uint32_t *row = vk_row(cv, y); for (int x = bx; x < bx + bw && x < cv->w; x++) row[x] = C_BG; }
		draw_thumb(cv, a, ty, th);
	}
	/* the rows to send: those that came in (always: the compositor's copy has nothing there) and those that changed */
	int in0 = d > 0 ? a.y + a.h - d : a.y, in1 = d > 0 ? a.y + a.h : d < 0 ? a.y - d : a.y;
	int run0 = -1, runs = 0;
	for (int y = a.y; y <= a.y + a.h; y++) {
		int ch = 0;
		if (y < a.y + a.h) {
			if (y >= in0 && y < in1) ch = 1;
			else {
				size_t o = 0;
				for (int i = 0; i < nr && !ch; i++) {
					if (y >= rng[i][0] && y < rng[i][1]) ch = !was || memcmp(was + (o + (size_t)(y - rng[i][0])) * wpx, vk_row(cv, y), wpx * 4) != 0;
					o += (size_t)(rng[i][1] - rng[i][0]);
				}
			}
		}
		if (ch && run0 < 0) run0 = y;
		if (!ch && run0 >= 0) { vwin_touched(wv, run0, y); runs++; sent_rows += y - run0; run0 = -1; }
	}
	free(was);
	if (!runs) vwin_touched(wv, 0, 0);
	wv->touched_sure = 1;
	if (d) vwin_moved(wv, a.y, a.h, d);
	moved_rows += d < 0 ? -d : d;
	last.off = off; last.ty = ty; last.th = th; last.mx = ui.mx; last.my = ui.my;
	return 1;
}

static void draw_whole(struct vk_canvas *cv);
static void draw_pick(struct vwin *wv, struct vk_canvas *cv);

/* VACTIVITY_DUMP (tests): every picture is also written to this file (binary PPM), to be compared with what the compositor
   shows. */
static void dump_picture(const struct vk_canvas *cv)
{
	const char *path = getenv("VACTIVITY_DUMP");
	if (!path) return;
	char tmp[600];
	snprintf(tmp, sizeof tmp, "%.580s.new", path);
	FILE *f = fopen(tmp, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", cv->w, cv->h);
	unsigned char *line = malloc((size_t)cv->w * 3);
	for (int y = 0; line && y < cv->h; y++) {
		const uint32_t *r = vk_row(cv, y);
		for (int x = 0; x < cv->w; x++) { line[3 * x] = (unsigned char)(r[x] >> 16); line[3 * x + 1] = (unsigned char)(r[x] >> 8); line[3 * x + 2] = (unsigned char)r[x]; }
		fwrite(line, 1, (size_t)cv->w * 3, f);
	}
	free(line);
	fclose(f);
	rename(tmp, path);
}

static void draw(struct vwin *wv, struct vk_canvas *cv)
{
	draw_pick(wv, cv);
	dump_picture(cv);
}

static void draw_pick(struct vwin *wv, struct vk_canvas *cv)
{
	vui_begin(&ui, cv);
	if (scroll_only(wv, cv)) {
		fast_pictures++;
		vui_end(&ui);
		if (check_scroll) {
			struct vk_canvas t = { cv->w, cv->h, malloc((size_t)cv->w * cv->h * 4), 0 };
			if (t.pix) {
				vui_begin(&ui, &t);
				draw_whole(&t);
				int bad = 0, first = -1;
				for (int y = 0; y < cv->h; y++)
					if (memcmp(vk_row(cv, y), vk_row(&t, y), (size_t)cv->w * 4)) { if (first < 0) first = y; bad++; }
				fprintf(stderr, "activity check: picture %ld scrolled to %d: %d rows differ%s%d (so far: %ld rows moved in, %ld rows sent)\n",
				        fast_pictures, list_off, bad, bad ? ", the first " : "", bad ? first : 0, moved_rows, sent_rows);
				free(t.pix);
			}
		}
		return;
	}
	draw_whole(cv);
}

/* The whole window (vui_begin done). */
static void draw_whole(struct vk_canvas *cv)
{
	int had_input = ui.had_input;
	vk_fill(cv, C_BG);
	int pad = S(&ui, LOOK_GROUP), x = pad, w = cv->w - 2 * pad, y = S(&ui, LOOK_TOP + LOOK_INSET);
	vui_header(&ui, "Activity", 0);
	if (vui_icon(&ui, R(cv->w - S(&ui, 44), S(&ui, 8), S(&ui, 32), S(&ui, 32)), VK_ICON_RESTART, 1)) {      /* (or F5) */
		next_at = vwin_now_ms();
		schedule_timer(win);
	}
	int bottom;
	draw_tiles(x, y, w, &bottom);
	y = bottom + S(&ui, 6);
	struct cols c;
	c.name = x + S(&ui, 14);
	c.right = x + w - S(&ui, 14);
	c.end = c.right - S(&ui, 144);                                 /* room for "Cancel  End" (the columns do not move) */
	/* The names need room: a narrow window leaves out the network column, then the disk's. */
	int rate = S(&ui, 170), room = c.end - S(&ui, 180) - c.name - S(&ui, 180);
	c.net = c.end - (room >= 2 * rate ? rate : 0);
	c.disk = c.net - (room >= rate ? rate : 0);
	c.mem = c.disk - S(&ui, 100);
	c.cpu = c.mem - S(&ui, 80);
	header(c, y);
	y += S(&ui, 34);
	vk_rrect(cv, (float)x, (float)y, (float)w, 1, 0, C_LINE);
	int note_h = note[0] ? S(&ui, 30) : 0;
	struct vui_rect area = R(x, y + S(&ui, 2), w, cv->h - y - S(&ui, 2) - note_h - S(&ui, 8));
	if (area.h < S(&ui, 40)) area.h = S(&ui, 40);
	vui_scroll_begin(&ui, area, list_h, &list_off);
	list_h = draw_list(c, area, w);
	vui_scroll_end(&ui);
	int ty, th;
	thumb_of(area, list_h, list_off, &ty, &th);
	draw_thumb(cv, area, ty, th);
	if (note[0]) vui_text(&ui, x, cv->h - note_h - S(&ui, 4), note_h, note, S(&ui, 13), confirm_key[0] ? C_TEXT : C_LIGHT, VK_REGULAR, w);
	vui_end(&ui);
	/* what the next picture may build on (a click may have changed what is shown: the picture after it is drawn whole) */
	last.valid = 1; last.w = cv->w; last.h = cv->h; last.off = list_off; last.list_h = list_h; last.area = area; last.c = c; last.lw = w;
	last.ty = ty; last.th = th; last.mx = ui.mx; last.my = ui.my;
	full_due = had_input;
}

static void on_pointer(struct vwin *w, int what, int x, int y, int button) { (void)w; vui_pointer(&ui, what, x, y, button); }
/* (not vui_scroll: scroll_only moves the list without telling vui where it is now, and draws next to nothing at its ends) */
static void on_scroll(struct vwin *w, int x, int y, int dy) { (void)x; (void)y; ui.scroll += dy; vwin_redraw(w); }
static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w;
	if ((mods & VW_CTRL) && code == KEY_W) { vwin_quit(win); return; }
	full_due = 1;
	if (code == KEY_F5 || ((mods & VW_CTRL) && code == KEY_R)) { next_at = vwin_now_ms(); schedule_timer(w); return; }
	if (code == KEY_ESC && confirm_key[0]) { confirm_key[0] = 0; note[0] = 0; vwin_redraw(win); return; }
	vui_key(&ui, code, ch, mods);
}
static void on_resized(struct vwin *w) { ui.s = w->scale; full_due = 1; }
static void on_timer(struct vwin *w)
{
	long long now = vwin_now_ms();
	if (quit_at && now >= quit_at) { vwin_quit(w); return; }
	if (!confirm_key[0] && note[0] && note_until && now >= note_until) {
		note[0] = 0;
		note_until = 0;
		full_due = 1;
		vwin_redraw(w);
	}
	if (now >= next_at) {
		sample();
		int period = !w->kbd && interval_ms < BACKGROUND_INTERVAL_MS ? BACKGROUND_INTERVAL_MS : interval_ms;
		next_at = now + period;
		full_due = 1;                                              /* new numbers everywhere */
		vwin_redraw(w);
	}
	schedule_timer(w);
}
static void on_focus(struct vwin *w, int has)
{
	/* Refresh promptly on return from background polling, with enough time between samples to measure rates. */
	long long now = vwin_now_ms();
	if (has && next_at > now + interval_ms) {
		long long earliest = (long long)(last_t * 1000) + 500;
		next_at = earliest > now ? earliest : now;
		schedule_timer(w);
	}
	full_due = 1;
	vwin_redraw(w);
}

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus };

/* ---- the text form (--print) ----------------------------------------------------------------------------------------------------- */

static void print_table(int details)
{
	char a[48], b[48], c2[48];
	printf("CPU %.1f%%", tot.cpu);
	if (tot.fmax_ghz > 0) printf(" (fastest core %.1f GHz)", tot.fmax_ghz);
	printf("  memory %.0f / %.0f MB", tot.mem_used_kb / 1024.0, tot.mem_total_kb / 1024.0);
	fmt_rate(a, sizeof a, tot.disk_rd); fmt_rate(b, sizeof b, tot.disk_wr);
	printf("  disk read %s write %s", a, b);
	fmt_rate(a, sizeof a, tot.net_down); fmt_rate(b, sizeof b, tot.net_up);
	printf("  network down %s up %s", a, b);
	if (tot.gpu >= 0) printf("  GPU %.0f%%", tot.gpu); else printf("  GPU -");
	if (tot.temp > -200) printf("  temperature %.0f C\n", tot.temp); else printf("  temperature -\n");
	const int *idx;
	for (int service = 0; service < 2; service++) {
		printf("%s\n", service ? "VOIDIX SERVICES" : "APPS");
		int k = list_rows(service, &idx);
		for (int i = 0; i < k; i++) {
			struct row *w = &rows[idx[i]];
			fmt_bytes(a, sizeof a, (double)w->mem_kb * 1024);
			fmt_rate(b, sizeof b, w->rd);
			fmt_rate(c2, sizeof c2, w->wr);
			char nt[120];
			fmt_net(nt, sizeof nt, w);
			printf("  %-20s %6.1f%%  %9s  read %-10s write %-10s network %-24s (%d processes)\n", w->name, w->cpu, a, b, c2, nt, w->pids);
			if (!details) continue;
			char sp[200];
			fmt_split(sp, sizeof sp, w->anon_kb, w->file_kb, w->shm_kb, w->gpu_kb, 1);
			printf("      %s\n", sp);
			for (int j = 0; j < nprocs[cur_set]; j++) {
				struct proc *p = &procs[cur_set][j];
				if (p->row != idx[i]) continue;
				fmt_bytes(a, sizeof a, (double)p->pss * 1024);
				fmt_split(sp, sizeof sp, p->anon, p->file, p->shm, p->gpu, 0);
				printf("      %-16s %7d %6.1f%%  %9s  %s\n", p->comm, p->pid, p->cpu, a, sp);
			}
		}
	}
	printf("SYSTEM\n");
	fmt_bytes(a, sizeof a, (double)sys_graphics_kb * 1024); printf("  %-20s %9s\n", "Graphics memory", a);
	fmt_bytes(a, sizeof a, (double)sys_kernel_kb * 1024); printf("  %-20s %9s\n", "Kernel", a);
	fmt_bytes(a, sizeof a, (double)sys_other_kb * 1024); printf("  %-20s %9s\n", "Other", a);
	if (sys_gcache_kb > 0) { fmt_bytes(a, sizeof a, (double)sys_gcache_kb * 1024); printf("  %-20s %9s  (not counted above: given back when needed)\n", "Graphics cache", a); }
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (getenv("VACTIVITY_APPS_CGROUP")) apps_cg = getenv("VACTIVITY_APPS_CGROUP");
	if (getenv("VACTIVITY_STATUS")) status_file = getenv("VACTIVITY_STATUS");
	if (getenv("VACTIVITY_APPDIR")) app_dir = getenv("VACTIVITY_APPDIR");
	if (getenv("VACTIVITY_MEMINFO")) meminfo_file = getenv("VACTIVITY_MEMINFO");
	if (getenv("VACTIVITY_INTERVAL_MS")) interval_ms = atoi(getenv("VACTIVITY_INTERVAL_MS")) > 0 ? atoi(getenv("VACTIVITY_INTERVAL_MS")) : INTERVAL_MS;
	force_full = getenv("VACTIVITY_FULL") != NULL;
	check_scroll = getenv("VACTIVITY_CHECK") != NULL;
	ncpu = sysconf(_SC_NPROCESSORS_ONLN);
	if (ncpu < 1) ncpu = 1;
	hz = sysconf(_SC_CLK_TCK);
	if (hz < 1) hz = 100;
	load_names();
	int shot = 0, print = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--print")) print = 1;
		else if (!strcmp(argv[i], "--details")) print = 2;
		else if (!strcmp(argv[i], "--secs") && i + 1 < argc) shot = atoi(argv[++i]);
	}
	if (print) {
		sample();
		usleep(INTERVAL_MS * 1000);
		sample();
		print_table(print == 2);
		return 0;
	}
	win = vwin_create("Activity", "activity", LOOK_WIDTH(640), 640, 620, 440, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	sample();
	next_at = vwin_now_ms() + 500;                     /* the first rates after half a second, then every 2 s */
	if (shot) quit_at = vwin_now_ms() + shot * 1000L;
	schedule_timer(win);
	vwin_redraw(win);
	vwin_run(win);
	vwin_destroy(win);
	return 0;
}
