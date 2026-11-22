/* TEMPORARY measuring (2026-11-22, maintainer: scrolling a small Terminal window costs 20 % of the GPU over the wallpaper and
   30-40 % over the browser, a maximised one 7-9 %; he asked for "a temperary measuring kit that will go once the fix is found").
   Remove this file, its calls in main.c and its line in the Makefile once the cause is fixed.

   Once a second in which the compositor showed pictures, one line goes to /run/vcomp-measure.log (at most MEASURE_MAX_LINES
   lines, so it can never fill the memory):
     pictures   how many pictures were shown that second
     drawn      the part of the screen each picture drew, on average and the biggest (frame_clip)
     hidden     how many pictures skipped what a window hides (srv_cover)
     cpu draw   the compositor's processor time to give the drawing orders, per picture
     gpu draw   the graphics chip's time for those drawing orders, per picture (GL_EXT_disjoint_timer_query; "?" if the
                driver does not offer it). It does not include what happens when the picture is handed to the screen.
     GPU        each process's share of the graphics chip's render engine that second, from the driver's own numbers
                (/proc/PID/fdinfo, as Activity reads them): the compositor first, then any others it may read (it has given
                up its special rights, so the apps of another user are usually not among them; Activity's total has them)
     CPU        the processes that used the most processor time that second (/proc/PID/stat), as % of one core */
#define _GNU_SOURCE
#include "measure.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MEASURE_MAX_LINES 1500
#define MAXP 1024                  /* processes looked at */
#define MAXG 64                    /* graphics clients (open device files) */
#define NQ 8                       /* timer queries in flight */

static FILE *lf;
static int lines;
static double t0;

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

void measure_note(const char *fmt, ...)
{
	if (!lf) {
		if (lines) return;                                        /* could not be opened */
		lines = 1;
		int fd = open("/run/vcomp-measure.log", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		lf = fd >= 0 ? fdopen(fd, "w") : NULL;
		if (!lf) return;
		fchmod(fd, 0644);
		t0 = now_s();
		lines = 0;
	}
	if (lines > MEASURE_MAX_LINES) return;
	if (lines++ == MEASURE_MAX_LINES) { fprintf(lf, "(log full)\n"); fflush(lf); return; }
	fprintf(lf, "[%7.1f] ", now_s() - t0);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(lf, fmt, ap);
	va_end(ap);
	fputc('\n', lf);
	fflush(lf);
}

/* ---- this second's pictures ---- */
static int pics, hidden;
static double area_sum, area_max, cpu_ms;
static double gpu_ns;
static int gpu_n;

void measure_frame(int clip_w, int clip_h, int screen_w, int screen_h, int covered, double paint_ms)
{
	double a = screen_w > 0 && screen_h > 0 ? (double)clip_w * clip_h / ((double)screen_w * screen_h) * 100 : 0;
	pics++;
	area_sum += a;
	if (a > area_max) area_max = a;
	if (covered) hidden++;
	cpu_ms += paint_ms;
}

/* ---- the graphics chip's time for the drawing orders ---- */
static PFNGLGENQUERIESEXTPROC q_gen;
static PFNGLBEGINQUERYEXTPROC q_begin;
static PFNGLENDQUERYEXTPROC q_end;
static PFNGLGETQUERYOBJECTUIVEXTPROC q_avail;
static PFNGLGETQUERYOBJECTUI64VEXTPROC q_res;
static GLuint qs[NQ];
static int q_busy[NQ], q_next, q_ok = -1, q_open;

static void q_init(void)
{
	q_ok = 0;
	const char *e = (const char *)glGetString(GL_EXTENSIONS);
	if (!e || !strstr(e, "GL_EXT_disjoint_timer_query")) { measure_note("gpu draw time: the driver has no timer queries"); return; }
	q_gen = (PFNGLGENQUERIESEXTPROC)eglGetProcAddress("glGenQueriesEXT");
	q_begin = (PFNGLBEGINQUERYEXTPROC)eglGetProcAddress("glBeginQueryEXT");
	q_end = (PFNGLENDQUERYEXTPROC)eglGetProcAddress("glEndQueryEXT");
	q_avail = (PFNGLGETQUERYOBJECTUIVEXTPROC)eglGetProcAddress("glGetQueryObjectuivEXT");
	q_res = (PFNGLGETQUERYOBJECTUI64VEXTPROC)eglGetProcAddress("glGetQueryObjectui64vEXT");
	if (!q_gen || !q_begin || !q_end || !q_avail || !q_res) { measure_note("gpu draw time: timer query functions missing"); return; }
	q_gen(NQ, qs);
	q_ok = 1;
}

static void q_collect(void)
{
	for (int i = 0; i < NQ; i++) {
		if (!q_busy[i]) continue;
		GLuint av = 0;
		q_avail(qs[i], GL_QUERY_RESULT_AVAILABLE_EXT, &av);
		if (!av) continue;
		GLuint64 ns = 0;
		q_res(qs[i], GL_QUERY_RESULT_EXT, &ns);
		GLint disj = 0;
		glGetIntegerv(GL_GPU_DISJOINT_EXT, &disj);
		if (!disj) { gpu_ns += (double)ns; gpu_n++; }
		q_busy[i] = 0;
	}
}

void measure_gpu_begin(void)
{
	if (q_ok < 0) q_init();
	if (!q_ok) return;
	q_collect();
	if (q_busy[q_next]) return;                                  /* all in flight: this picture is not timed */
	q_begin(GL_TIME_ELAPSED_EXT, qs[q_next]);
	q_open = 1;
}

void measure_gpu_end(void)
{
	if (!q_ok || !q_open) return;
	q_end(GL_TIME_ELAPSED_EXT);
	q_busy[q_next] = 1;
	q_next = (q_next + 1) % NQ;
	q_open = 0;
}

/* ---- processes: graphics chip and processor ---- */
struct gcl { int pid; char path[64]; unsigned long long used, total; int ns; int seen; };
static struct gcl gc[MAXG];
static int ngc;
static double last_scan;

struct pcpu { int pid; unsigned long long ticks; int seen; };
static struct pcpu pc[MAXP];
static int npc;

static int rd(const char *p, char *buf, size_t n)
{
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t r = read(fd, buf, n - 1);
	close(fd);
	if (r < 0) return -1;
	buf[r] = 0;
	return (int)r;
}

static void comm_of(int pid, char *out, size_t n)
{
	char p[64], b[64];
	snprintf(p, sizeof p, "/proc/%d/comm", pid);
	if (rd(p, b, sizeof b) <= 0) { snprintf(out, n, "%d", pid); return; }
	b[strcspn(b, "\n")] = 0;
	snprintf(out, n, "%.31s", b);
}

/* The render engine's numbers of one open device file: xe drm-cycles-rcs / drm-total-cycles-rcs, i915 drm-engine-render (ns).
   The busiest engine kind is what Activity shows; for drawing it is the render engine. */
static int engine_numbers(const char *path, unsigned long long *used, unsigned long long *total, int *ns)
{
	char t[4096];
	if (rd(path, t, sizeof t) <= 0 || !strstr(t, "drm-client-id")) return -1;
	*used = *total = 0; *ns = 0;
	int found = 0;
	for (char *l = t; l && *l; l = strchr(l, '\n'), l = l ? l + 1 : NULL) {
		if (!strncmp(l, "drm-cycles-rcs:", 15)) { *used = strtoull(l + 15, NULL, 10); found = 1; }
		else if (!strncmp(l, "drm-total-cycles-rcs:", 21)) *total = strtoull(l + 21, NULL, 10);
		else if (!strncmp(l, "drm-engine-render:", 18)) { *used = strtoull(l + 18, NULL, 10); *ns = 1; found = 1; }
	}
	return found ? 0 : -1;
}

/* Find the open graphics device files of every process (every 5 s; in between only the known ones are read). */
static void find_clients(void)
{
	for (int i = 0; i < ngc; i++) gc[i].seen = 0;
	DIR *d = opendir("/proc");
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0])) continue;
		int pid = atoi(e->d_name);
		char fp[64];
		snprintf(fp, sizeof fp, "/proc/%d/fd", pid);
		DIR *fd = opendir(fp);
		if (!fd) continue;
		struct dirent *f;
		while ((f = readdir(fd))) {
			if (f->d_name[0] == '.') continue;
			char lp[300], tg[64];
			snprintf(lp, sizeof lp, "/proc/%d/fd/%s", pid, f->d_name);
			ssize_t n = readlink(lp, tg, sizeof tg - 1);
			if (n <= 0) continue;
			tg[n] = 0;
			if (strncmp(tg, "/dev/dri/renderD", 16) && strncmp(tg, "/dev/dri/card", 13)) continue;
			char ip[64];
			snprintf(ip, sizeof ip, "/proc/%d/fdinfo/%.20s", pid, f->d_name);
			int k = -1;
			for (int i = 0; i < ngc; i++) if (!strcmp(gc[i].path, ip)) k = i;
			if (k < 0 && ngc < MAXG) {
				unsigned long long u, t; int ns;
				if (engine_numbers(ip, &u, &t, &ns)) continue;
				k = ngc++;
				gc[k] = (struct gcl){ pid, "", u, t, ns, 0 };
				snprintf(gc[k].path, sizeof gc[k].path, "%s", ip);
			}
			if (k >= 0) gc[k].seen = 1;
		}
		closedir(fd);
	}
	closedir(d);
	int j = 0;
	for (int i = 0; i < ngc; i++) if (gc[i].seen) gc[j++] = gc[i];
	ngc = j;
}

struct share { int pid; double pct; };

static int by_pct(const void *a, const void *b)
{
	double x = ((const struct share *)a)->pct, y = ((const struct share *)b)->pct;
	return x < y ? 1 : x > y ? -1 : 0;
}

/* Each process's GPU share since the last call (several device files of one process are added up). */
static int gpu_shares(double dt, struct share *out, int max)
{
	int n = 0;
	for (int i = 0; i < ngc; i++) {
		unsigned long long u, t; int ns;
		if (engine_numbers(gc[i].path, &u, &t, &ns)) { gc[i].seen = 0; continue; }
		double pct = -1;
		if (ns) { if (u >= gc[i].used && dt > 0) pct = (double)(u - gc[i].used) / (dt * 1e9) * 100; }
		else if (u >= gc[i].used && t > gc[i].total) pct = (double)(u - gc[i].used) / (double)(t - gc[i].total) * 100;
		else if (u == gc[i].used) pct = 0;
		gc[i].used = u; gc[i].total = t;
		if (pct < 0) continue;
		int k = -1;
		for (int m = 0; m < n; m++) if (out[m].pid == gc[i].pid) k = m;
		if (k < 0 && n < max) { k = n++; out[k] = (struct share){ gc[i].pid, 0 }; }
		if (k >= 0) out[k].pct += pct;
	}
	return n;
}

/* Each process's processor time since the last call, as % of one core. */
static int cpu_shares(double dt, struct share *out, int max)
{
	static long hz;
	if (!hz) hz = sysconf(_SC_CLK_TCK);
	for (int i = 0; i < npc; i++) pc[i].seen = 0;
	int n = 0;
	DIR *d = opendir("/proc");
	if (!d) return 0;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!isdigit((unsigned char)e->d_name[0])) continue;
		int pid = atoi(e->d_name);
		char p[64], b[1024];
		snprintf(p, sizeof p, "/proc/%d/stat", pid);
		if (rd(p, b, sizeof b) <= 0) continue;
		char *q = strrchr(b, ')');
		if (!q) continue;
		unsigned long long ut = 0, st = 0;
		if (sscanf(q + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &ut, &st) != 2) continue;
		int k = -1;
		for (int i = 0; i < npc; i++) if (pc[i].pid == pid) k = i;
		if (k < 0) {
			if (npc >= MAXP) continue;
			k = npc++;
			pc[k] = (struct pcpu){ pid, ut + st, 1 };
			continue;
		}
		double pct = dt > 0 ? (double)(ut + st - pc[k].ticks) / hz / dt * 100 : 0;
		pc[k].ticks = ut + st;
		pc[k].seen = 1;
		if (pct >= 0.5 && n < max) out[n++] = (struct share){ pid, pct };
	}
	closedir(d);
	int j = 0;
	for (int i = 0; i < npc; i++) if (pc[i].seen) pc[j++] = pc[i];
	npc = j;
	return n;
}

void measure_tick(void)
{
	double t = now_s();
	if (last_scan && t - last_scan < 1.0) return;
	double dt = last_scan ? t - last_scan : 0;
	static double last_find;
	if (!last_find || t - last_find >= 5) { find_clients(); last_find = t; }
	struct share g[MAXG], c[MAXP];
	int ng = gpu_shares(dt, g, MAXG), nc = cpu_shares(dt, c, MAXP);
	last_scan = t;
	if (q_ok > 0) q_collect();
	if (dt > 0 && pics > 0) {
		char gl[600] = "", cl[600] = "";
		int me = getpid(), o = 0;
		qsort(g, ng, sizeof g[0], by_pct);
		for (int i = 0; i < ng; i++) if (g[i].pid == me) o += snprintf(gl + o, sizeof gl - o, " vcomp %.1f%%", g[i].pct);
		for (int i = 0, shown = 0; i < ng && shown < 4 && o < (int)sizeof gl - 40; i++) {
			if (g[i].pid == me || g[i].pct < 0.1) continue;
			char nm[32];
			comm_of(g[i].pid, nm, sizeof nm);
			o += snprintf(gl + o, sizeof gl - o, ", %s %.1f%%", nm, g[i].pct);
			shown++;
		}
		qsort(c, nc, sizeof c[0], by_pct);
		o = 0;
		for (int i = 0; i < nc && i < 5 && o < (int)sizeof cl - 40; i++) {
			char nm[32];
			comm_of(c[i].pid, nm, sizeof nm);
			o += snprintf(cl + o, sizeof cl - o, "%s%s %.0f%%", i ? ", " : " ", nm, c[i].pct);
		}
		char gd[32];
		if (gpu_n) snprintf(gd, sizeof gd, "%.2f ms", gpu_ns / gpu_n / 1e6); else snprintf(gd, sizeof gd, "?");
		measure_note("pictures %d, drawn %.0f%% of the screen on average (biggest %.0f%%), hidden skipped in %d, cpu draw %.2f ms, gpu draw %s | GPU:%s | CPU:%s",
		             (int)(pics / dt + 0.5), area_sum / pics, area_max, hidden, cpu_ms / pics, gd, gl[0] ? gl : " none", cl[0] ? cl : " none");
	}
	pics = hidden = 0;
	area_sum = area_max = cpu_ms = 0;
	gpu_ns = 0; gpu_n = 0;
}
