/* Workshop's team: the job, its Claude Code processes, their tools and what is kept (see workshop.h).
 *
 * Kept in ~/.apps/workshop, for its owner only:
 *     jobs/ID/job.json     who is in the team, how far they are, their conversations' numbers. Written whole when it changed
 *     jobs/ID/chat.jsonl   what was said, one line each, only ever added to; a line with "set" settles an earlier card
 *     jobs/ID/tools-*.json how Claude Code reaches our tools, with a secret that is new at every start of the app
 * The conversations themselves are Claude Code's (~/.claude/projects). Workers that change code work in a git worktree of their
 * own, ~/vwork/workshop/ID/NAME, on the branch workshop/ID/NAME; those that only look get a worktree without a branch.
 *
 * For tests: WORKSHOP_HOME, WORKSHOP_WORK and WORKSHOP_SHARE put these folders elsewhere, WORKSHOP_CLAUDE is run as Claude Code.
 */
#define _GNU_SOURCE
#include "workshop.h"
#include "vk_grow.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define BIG "claude-opus-5-6"
#define SMALL "claude-sonnet-5-6"
#define LINE_MAX_BYTES (64u << 20)
#define ENOUGH_MB 1500                         /* a worker starts only if this much memory is left with it */
#define WORKER_MB 450
#define COMPACT_AT "200000"                    /* tokens: Claude Code shortens a conversation by itself when it gets this long (its own idea is 400000) */
#define LONG_ONE 40000                         /* a conversation this long is worth asking about ... */
#define CACHE_S 3300                           /* ... when Anthropic's cache, which keeps it for an hour, has forgotten it */
#define SKILL_LIST "6000"                      /* letters for the list of skills in the manager's conversation: all names, few descriptions */

struct wteam team;

struct conn { int fd; struct wbuf in, out; struct wclaude *who; struct conn *next; };
struct ask { struct wentry *card; struct conn *k; char *id; struct ask *next; };   /* a permission Claude Code waits for */

static struct conn *conns;
static struct ask *asks;
static int listen_fd = -1, kill_timer = -1, late_timer = -1, lock_fd = -1;
#define CARRY_ON "[Workshop] You were interrupted. Carry on where you stopped. A command that was cut off may have done part of its work: look before you run it again."
static int wake_fd = -1, polling;               /* an eventfd that makes team_poll come; it is in it */
static int dirty, shown;                       /* job.json is to be written; the window has something new */
static char *home_dir, *work_dir, *claude, *me, *sock_path;
static char *gone;                             /* the open job is to be deleted when everybody has ended */
static char *after;                            /* the job to open when everybody has ended; NULL: none, the app ends */

enum { K_OUT = 1, K_IN, K_PID, K_PREP, K_LISTEN, K_CONN, K_KILL, K_LATE, K_WAKE };

static struct wclaude *manager(void) { return team.job->who[0]; }
static void start(struct wclaude *c);
static void start_next(void);
static void flush_held(struct wclaude *c);
static void drop_conn(struct conn *k);
static void close_all(void);

/* ---- small things ---- */

static void *must(void *p) { if (!p) { fprintf(stderr, "workshop: no memory\n"); abort(); } return p; }
static char *copy(const char *s) { return must(strdup(s ? s : "")); }
static void set(char **p, const char *s) { char *n = copy(s); free(*p); *p = n; }
static char *join(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static char *join(const char *fmt, ...)
{
	va_list ap;
	char *s = NULL;
	va_start(ap, fmt);
	if (vasprintf(&s, fmt, ap) < 0) s = NULL;
	va_end(ap);
	return must(s);
}
static long long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }
static void show(void) { shown = 1; }
/* The job is to be saved: at the end of team_poll, which is made to come if this is not in one. */
static void keep(void)
{
	uint64_t one = 1;
	if (!dirty && !polling && wake_fd >= 0 && write(wake_fd, &one, sizeof one) < 0) { }
	dirty = shown = 1;
}

static void make_dirs(const char *path)
{
	char *p = copy(path);
	for (char *s = p + 1; ; s++) {
		if (*s && *s != '/') continue;
		char c = *s;
		*s = 0;
		mkdir(p, 0700);
		*s = c;
		if (!c) break;
	}
	free(p);
}

static char *read_file(const char *path, size_t *len)
{
	struct wbuf b = { 0 };
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	char t[16384];
	ssize_t n;
	while ((n = read(fd, t, sizeof t)) > 0) wb_add(&b, t, (size_t)n);
	close(fd);
	if (b.bad) { wb_free(&b); return NULL; }
	if (len) *len = b.n;
	return b.p ? b.p : copy("");
}

/* A whole file, for its owner only: the old one stays until the new one is complete. */
static int write_file(const char *path, const char *s, size_t n)
{
	char *tmp = join("%s.new", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), ok = fd >= 0;
	for (size_t at = 0; ok && at < n; ) { ssize_t w = write(fd, s + at, n - at); if (w <= 0) ok = 0; else at += (size_t)w; }
	if (fd >= 0 && close(fd)) ok = 0;
	if (ok) ok = !rename(tmp, path);
	if (!ok) unlink(tmp);
	free(tmp);
	return ok;
}

static void random_hex(char *out, int bytes)
{
	unsigned char r[32];
	if (getrandom(r, (size_t)bytes, 0) != bytes) { fprintf(stderr, "workshop: no random numbers\n"); abort(); }
	for (int i = 0; i < bytes; i++) sprintf(out + 2 * i, "%02x", r[i]);
}
static void new_session(struct wclaude *c)
{
	char h[33];
	random_hex(h, 16);
	h[12] = '4';
	h[16] = "89ab"[(h[16] >= 'a' ? h[16] - 'a' + 10 : h[16] - '0') & 3];
	snprintf(c->session, sizeof c->session, "%.8s-%.4s-%.4s-%.4s-%.12s", h, h + 8, h + 12, h + 16, h + 20);
	c->begun = c->cleared = 0;
	c->tokens = 0;
}
/* It talks in another conversation from now on. The old number is kept: a deleted job takes all its conversations along. */
static void other_session(struct wclaude *c, const char *id)
{
	char *e = join("%s%s ", c->earlier, c->session);
	free(c->earlier);
	c->earlier = e;
	if (id) snprintf(c->session, sizeof c->session, "%s", id);
	else new_session(c);
	keep();
}

static long memory_mb(void)
{
	char *t = read_file("/proc/meminfo", NULL), *p = t ? strstr(t, "MemAvailable:") : NULL;
	long mb = p ? atol(p + 13) / 1024 : 100000;
	free(t);
	return mb;
}
static int cores(void) { long n = sysconf(_SC_NPROCESSORS_ONLN); return n > 0 ? (int)n : 1; }

static void watch(int fd, int kind, void *p, unsigned events)
{
	struct epoll_event e = { .events = events, .data.u64 = (uint64_t)kind << 56 | (uint64_t)(uintptr_t)p };
	if (epoll_ctl(team.fd, EPOLL_CTL_ADD, fd, &e) && errno == EEXIST) epoll_ctl(team.fd, EPOLL_CTL_MOD, fd, &e);
}

/* ---- the chat, and what is kept of the job ---- */

static char *job_path(const char *file) { return join("%s/%s", team.job->folder, file); }

static void log_line(struct wbuf *b)
{
	if (b->bad) { wb_free(b); return; }
	wb_add(b, "\n", 1);
	make_dirs(team.job->folder);
	char *p = job_path("chat.jsonl");
	int fd = open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	if (fd < 0 || write(fd, b->p, b->n) != (ssize_t)b->n) fprintf(stderr, "workshop: cannot write %s: %s\n", p, strerror(errno));
	if (fd >= 0) close(fd);
	free(p);
	wb_free(b);
}

/* Everything in c's chat that is finished goes into the log, in its order. */
static void log_chat(struct wclaude *c, int all)
{
	while (c->logged < c->nchat) {
		struct wentry *e = c->chat[c->logged];
		if (!all && (e->open || (e->kind == WE_TOOLS && c->logged == c->nchat - 1 && c->busy))) break;
		struct wbuf b = { 0 };
		wb_f(&b, "{\"in\":%q,\"kind\":%d,\"text\":%q,\"state\":%d,\"who\":%q,\"pictures\":%d,\"did\":[%d,%d,%d,%d,%d],\"data\":%j}", c->name, e->kind, e->text, e->state,
		     e->who, e->pictures, e->did[0], e->did[1], e->did[2], e->did[3], e->did[4], e->data);
		log_line(&b);
		c->logged++;
	}
}

static struct wentry *add_entry(struct wclaude *c, int kind, const char *text, const char *who)
{
	struct wentry **p = must(vk_grow(c->chat, &c->chat_cap, c->nchat + 1, sizeof *c->chat));
	c->chat = p;
	struct wentry *e = must(calloc(1, sizeof *e));
	e->kind = kind;
	e->text = copy(text);
	e->who = copy(who);
	c->chat[c->nchat++] = e;
	show();
	return e;
}
static struct wentry *say_in(struct wclaude *c, int kind, const char *text, const char *who)
{
	struct wentry *e = add_entry(c, kind, text, who);
	log_chat(c, 0);
	return e;
}
static void note(struct wclaude *c, int kind, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void note(struct wclaude *c, int kind, const char *fmt, ...)
{
	va_list ap;
	char *s = NULL;
	va_start(ap, fmt);
	if (vasprintf(&s, fmt, ap) < 0) s = NULL;
	va_end(ap);
	say_in(c, kind, must(s), "");
	free(s);
}
static void free_entry(struct wentry *e) { wj_free(e->data); free(e->text); free(e->who); if (e->look && team.forget) team.forget(e->look); free(e); }

static void settle(struct wclaude *c, struct wentry *e, int state)
{
	e->state = state;
	e->changed++;
	show();
	for (int i = 0; i < c->logged; i++) if (c->chat[i] == e) {
		struct wbuf b = { 0 };
		wb_f(&b, "{\"in\":%q,\"set\":%d,\"state\":%d}", c->name, i, state);
		log_line(&b);
	}
}

static void save(void)
{
	struct wbuf b = { 0 };
	const struct wjob *j = team.job;
	if (!manager()->nchat) return;                                  /* (nothing was said yet: no job to keep) */
	wb_f(&b, "{\"title\":%q,\"full_until\":%l,\"who\":[", j->title, team.usage.full ? team.usage.full_until : 0LL);
	for (int i = 0; i < j->n; i++) {
		const struct wclaude *c = j->who[i];
		struct wbuf told = { 0 };                                /* (a worker that never began gets its brief again) */
		if (c->unread && c->sent.n && (c->begun || !c->name[0])) wb_f(&told, "%s%s", c->sent.p, c->held.n ? "\n\n" : "");
		if (c->held.n) wb_add(&told, c->held.p, c->held.n);
		wb_f(&b, "%s\n{\"name\":%q,\"task\":%q,\"brief\":%q,\"repo\":%q,\"dir\":%q,\"branch\":%q,\"small\":%d,\"edits\":%d,\"state\":%d,\"percent\":%d,"
		     "\"now\":%q,\"session\":%q,\"begun\":%d,\"cut\":%d,\"asked\":%d,\"done\":%d,\"held\":%q,\"wake\":%d,\"report\":%q,"
		     "\"effort\":%q,\"earlier\":%q,\"tokens\":%l,\"used_at\":%l}", i ? "," : "", c->name, c->task,
		     c->brief, c->repo, c->dir, c->branch, c->small, c->edits, c->state, c->percent, c->now, c->session, c->begun,
		     c->cut || (c->busy && !c->running) || c->unread, c->asked, c->told_done, told.p ? told.p : "", c->held_wake || c->unread, c->report, c->effort, c->earlier, (long long)c->tokens, c->used_at);
		wb_free(&told);
	}
	wb_f(&b, "\n]}\n");
	make_dirs(j->folder);
	char *p = job_path("job.json");
	if (b.bad || !write_file(p, b.p, b.n)) fprintf(stderr, "workshop: cannot write %s: %s\n", p, strerror(errno));
	free(p);
	wb_free(&b);
}

static struct wclaude *add_claude(const char *name)
{
	struct wjob *j = team.job;
	j->who = must(vk_grow(j->who, &j->cap, j->n + 1, sizeof *j->who));
	struct wclaude *c = must(calloc(1, sizeof *c));
	char **text[] = { &c->task, &c->brief, &c->repo, &c->dir, &c->branch, &c->now, &c->doing, &c->report, &c->effort, &c->earlier };
	for (size_t i = 0; i < sizeof text / sizeof *text; i++) *text[i] = copy("");
	c->name = copy(name);
	c->percent = -1;
	c->in = c->out = c->pidfd = -1;
	random_hex(c->secret, 16);
	new_session(c);
	j->who[j->n++] = c;
	return c;
}

static void free_job(void)
{
	struct wjob *j = team.job;
	if (!j) return;
	for (int i = 0; i < j->n; i++) {
		struct wclaude *c = j->who[i];
		for (int k = 0; k < c->nchat; k++) free_entry(c->chat[k]);
		free(c->chat); free(c->name); free(c->task); free(c->brief); free(c->repo); free(c->dir); free(c->branch); free(c->now); free(c->doing); free(c->report);
		free(c->effort); free(c->earlier); free(c->command); free(c->running);
		wb_free(&c->inq); wb_free(&c->line); wb_free(&c->held); wb_free(&c->sent);
		free(c);
	}
	free(j->who); free(j->title); free(j->folder); free(j);
	team.job = NULL;
}

static struct wclaude *find(const char *name)
{
	for (int i = 0; i < team.job->n; i++) if (!strcasecmp(team.job->who[i]->name, name)) return team.job->who[i];
	return NULL;
}

/* A job from its folder, or a new one (id NULL). */
static void load(const char *id)
{
	struct wjob *j = team.job = must(calloc(1, sizeof *j));
	if (id) snprintf(j->id, sizeof j->id, "%s", id);
	else {
		time_t t = time(NULL);
		struct tm tm;
		localtime_r(&t, &tm);
		strftime(j->id, sizeof j->id, "%Y%m%d-%H%M%S", &tm);
	}
	j->folder = join("%s/jobs/%s", home_dir, j->id);
	j->title = copy("New job");
	struct wclaude *m = add_claude("");
	m->state = WM_WAITING;
	set(&m->dir, getenv("HOME"));
	if (!id) return;

	size_t n = 0;
	char *p = job_path("job.json"), *t = read_file(p, &n);
	struct wj *all = t ? wj_parse(t, n) : NULL;
	free(p); free(t);
	if (all && wj_str(all, "title")[0]) set(&j->title, wj_str(all, "title"));
	const struct wj *who = wj_get(all, "who");
	for (const struct wj *w = who ? who->child : NULL; w; w = w->next) {
		struct wclaude *c = w == who->child ? m : add_claude(wj_str(w, "name"));
		if (c != m) set(&c->dir, wj_str(w, "dir"));
		set(&c->task, wj_str(w, "task")); set(&c->brief, wj_str(w, "brief")); set(&c->repo, wj_str(w, "repo"));
		set(&c->branch, wj_str(w, "branch")); set(&c->now, wj_str(w, "now")); set(&c->report, wj_str(w, "report"));
		c->small = (int)wj_num(w, "small", 0); c->edits = (int)wj_num(w, "edits", 0);
		c->state = (int)wj_num(w, "state", WM_PROBLEM); c->percent = (int)wj_num(w, "percent", -1);
		set(&c->effort, wj_str(w, "effort")); set(&c->earlier, wj_str(w, "earlier"));
		if (strlen(wj_str(w, "session")) == 36) {
			strcpy(c->session, wj_str(w, "session"));
			if (!(c->begun = (int)wj_num(w, "begun", 0))) other_session(c, NULL);     /* (cleared: Claude Code may know this number, with nothing in it) */
			else { c->tokens = (long)wj_num(w, "tokens", 0); c->used_at = (long long)wj_num(w, "used_at", 0); }
		}
		c->cut = (int)wj_num(w, "cut", 0); c->asked = (int)wj_num(w, "asked", 0); c->told_done = (int)wj_num(w, "done", 0);
		c->held_wake = (int)wj_num(w, "wake", 0);
		const char *held = wj_str(w, "held");
		if (held[0]) wb_add(&c->held, held, strlen(held));
		if (c->state < 0 || c->state > WM_REMOVED) c->state = WM_PROBLEM;
		if (c == m) c->state = WM_WAITING;
	}
	long long full = (long long)wj_num(all, "full_until", 0);
	if (full > (long long)time(NULL)) { team.usage.full = 1; team.usage.full_until = full; }
	wj_free(all);

	p = job_path("chat.jsonl");
	t = read_file(p, &n);
	free(p);
	for (char *l = t, *e; l && l < t + n; l = e + 1) {
		if (!(e = memchr(l, '\n', (size_t)(t + n - l)))) break;           /* (a line that was cut off when the power went) */
		struct wj *v = wj_parse(l, (size_t)(e - l));
		struct wclaude *c = v ? find(wj_str(v, "in")) : NULL;
		int set_at = (int)wj_num(v, "set", -1);
		if (c && set_at >= 0) { if (set_at < c->nchat) c->chat[set_at]->state = (int)wj_num(v, "state", WS_GONE); }
		else if (c) {
			struct wentry *en = add_entry(c, (int)wj_num(v, "kind", WE_NOTE), wj_str(v, "text"), wj_str(v, "who"));
			en->state = (int)wj_num(v, "state", 0);
			en->pictures = (int)wj_num(v, "pictures", 0);
			const struct wj *d = wj_get(v, "did"), *data = wj_get(v, "data");
			d = d ? d->child : NULL;
			for (int i = 0; d && i < WD_KINDS; i++, d = d->next) en->did[i] = atoi(d->str);
			if (data && data->type == WJ_OBJECT) { struct wbuf b = { 0 }; wb_f(&b, "%j", data); if (!b.bad) en->data = wj_parse(b.p, b.n); wb_free(&b); }
			c->logged = c->nchat;
		}
		wj_free(v);
	}
	free(t);
	/* Nobody waits for these answers any more. */
	for (int i = 0; i < m->nchat; i++) if (m->chat[i]->kind == WE_PERMIT && m->chat[i]->state == WS_OPEN) settle(m, m->chat[i], WS_GONE);
}

/* ---- processes ---- */

static void arm(void)
{
	long long first = 0;
	for (int i = 0; i < team.job->n; i++) { long long t = team.job->who[i]->end_by; if (t && (!first || t < first)) first = t; }
	struct itimerspec s = { .it_value = { first / 1000, first % 1000 * 1000000 } };
	timerfd_settime(kill_timer, TFD_TIMER_ABSTIME, &s, NULL);
}

/* Closing alone does not end the events: a child that was just forked has the same files until it runs its program. */
static void close_fd(int *fd)
{
	if (*fd < 0) return;
	if (team.fd >= 0 && fd != &team.fd) epoll_ctl(team.fd, EPOLL_CTL_DEL, *fd, NULL);
	close(*fd);
	*fd = -1;
}

/* No more to say to it: Claude Code finishes and ends. In a turn it gets SIGTERM and notes that its command was cut off. (Not SIGINT: it
   notes that as "the user rejected this", which nobody did, and auto mode then does not let it try again. Tried 2026-12-28 with 2.1.358.)
   What does not end is ended harder (arm). */
static void end(struct wclaude *c)
{
	if (!c->pid || c->ending) return;                                /* (a copy of the code that is being made is finished first) */
	c->ending = 1;
	c->was_busy = c->busy || c->unread || c->tasks;
	if (c->busy || c->tasks) kill(c->pid, SIGTERM);
	close_fd(&c->in);
	wb_free(&c->inq);
	c->end_by = now_ms() + 5000;
	c->hard = 0;
	arm();
}

static void on_kill_timer(void)
{
	uint64_t x;
	if (read(kill_timer, &x, sizeof x) < 0) return;
	long long t = now_ms();
	for (int i = 0; i < team.job->n; i++) {
		struct wclaude *c = team.job->who[i];
		if (!c->end_by || c->end_by > t) continue;
		if (c->pid) kill(c->hard ? -c->pid : c->pid, c->hard ? SIGKILL : SIGTERM);
		c->hard = 1;
		c->end_by = c->pid ? t + 3000 : 0;
	}
	arm();
}

/* The texts for the Claudes and the icon are beside the program's folder: /var/apps/workshop/bin and /var/apps/workshop/share. */
static char *share_file(const char *name)
{
	const char *share = getenv("WORKSHOP_SHARE"), *e = strrchr(me, '/');
	return share ? join("%s/%s.md", share, name) : join("%.*s/../share/%s.md", (int)(e ? e - me : 0), me, name);
}

static char *worker_text(const struct wclaude *c)
{
	char *p = share_file(c->name[0] ? "worker" : "manager"), *t = read_file(p, NULL), *all;
	if (!t) fprintf(stderr, "workshop: %s is missing\n", p);
	int at_work = 1;
	for (int i = 1; i < team.job->n; i++) at_work += team.job->who[i]->state <= WM_WAITING;
	int jobs = cores() / at_work;
	if (c->name[0]) all = join("%s\nYour name is %s. Your folder is %s%s%s. This computer has %d cores for the whole team: build with at most -j%d.\n", t ? t : "", c->name, c->dir,
	                           c->branch[0] ? ", your branch " : "", c->branch, cores(), jobs < 2 ? 2 : jobs);
	else all = join("%s\nThis computer has %d cores and %ld MB of free memory. Copies of code for workers are made in %s/%s.\n", t ? t : "", cores(), memory_mb(), work_dir, team.job->id);
	free(t); free(p);
	return all;
}

/* The environment of a Claude: ours, without what an outer Claude Code left in it. */
static char **make_env(const struct wclaude *c)
{
	extern char **environ;
	int n = 0, inside = getenv("CLAUDECODE") != NULL;
	while (environ[n]) n++;
	char **e = must(calloc((size_t)n + 6, sizeof *e));
	int k = 0;
	const char *path = getenv("PATH");
	for (int i = 0; i < n; i++)
		if ((!inside || (strncmp(environ[i], "CLAUDE", 6) && strncmp(environ[i], "AI_AGENT=", 9))) && strncmp(environ[i], "PATH=", 5) && strncmp(environ[i], "MCP_", 4) && strncmp(environ[i], "WORKSHOP_", 9)) e[k++] = copy(environ[i]);
	e[k++] = join("PATH=%s/.local/bin:%s:/usr/sbin:/sbin", getenv("HOME"), path && path[0] ? path : "/usr/bin:/bin");
	e[k++] = copy("MCP_TOOL_TIMEOUT=2000000000");                       /* a permission waits until the user is back */
	e[k++] = copy("CLAUDE_CODE_MCP_TOOL_IDLE_TIMEOUT=2000000000");
	if (c->name[0]) e[k++] = copy("CLAUDE_CODE_DISABLE_AUTO_MEMORY=1");  /* only the manager writes memory */
	else if (!getenv("SLASH_COMMAND_TOOL_CHAR_BUDGET")) e[k++] = copy("SLASH_COMMAND_TOOL_CHAR_BUDGET=" SKILL_LIST);
	return e;
}
static void free_list(char **v) { for (int i = 0; v[i]; i++) free(v[i]); free(v); }

/* Starts argv in dir with these ends of pipes (-1: none). 0 if it cannot. */
enum { USUAL, CALM, IN_TURN };       /* CALM: after the desktop and the manager; IN_TURN: when the one before is done */
static int run(char **argv, char **env, const char *dir, int in, int out, int err, int how)
{
	int pid = fork();
	if (pid) return pid < 0 ? 0 : pid;
	setsid();
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	const int usual[] = { SIGINT, SIGTERM, SIGPIPE, SIGCHLD, SIGHUP };
	for (size_t i = 0; i < sizeof usual / sizeof *usual; i++) signal(usual[i], SIG_DFL);
	int null = open("/dev/null", O_RDWR | O_CLOEXEC);
	dup2(in >= 0 ? in : null, 0);
	dup2(out >= 0 ? out : null, 1);
	dup2(err >= 0 ? err : null, 2);
	if (how == CALM) setpriority(PRIO_PROCESS, 0, 5);
	if (how == IN_TURN) { char *l = join("%s/copies.lock", home_dir); (void)!flock(open(l, O_RDWR | O_CREAT, 0600), LOCK_EX); }     /* (kept open until argv ends) */
	if (chdir(dir)) { dprintf(2, "cannot enter %s: %s\n", dir, strerror(errno)); _exit(127); }
	execve(argv[0], argv, env);
	dprintf(2, "cannot run %s: %s\n", argv[0], strerror(errno));
	_exit(127);
}

static int err_file(const struct wclaude *c)
{
	char *f = join("%s/%s.err", team.job->folder, c->name[0] ? c->name : "manager");
	int fd = open(f, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	free(f);
	return fd;
}
/* The last line a program left in its .err file; free it. */
static char *last_words(const struct wclaude *c)
{
	size_t n = 0;
	char *f = join("%s/%s.err", team.job->folder, c->name[0] ? c->name : "manager"), *t = read_file(f, &n);
	free(f);
	if (!t) return copy("");
	while (n && (t[n - 1] == '\n' || t[n - 1] == ' ')) t[--n] = 0;
	char *l = strrchr(t, '\n'), *s = copy(l ? l + 1 : t);
	free(t);
	if (strlen(s) > 300) s[300] = 0;
	return s;
}

static int pidfd_for(int pid) { return (int)syscall(SYS_pidfd_open, pid, 0); }

/* Not the user's own setting, which is for talking to one Claude and may be much more than a part of a job needs. */
static const char *effort(const struct wclaude *c)
{
	static const char *const all[] = { "low", "medium", "high", "xhigh" };
	for (int i = 0; i < 4; i++) if (!strcmp(c->effort, all[i])) return all[i];
	return c->small ? "medium" : "high";
}

/* The first thing the manager's Claude Code is told: to say which commands it knows. No model hears of it. */
#define COMMANDS "{\"type\":\"control_request\",\"request_id\":\"commands\",\"request\":{\"subtype\":\"initialize\"}}\n"

static void start_claude(struct wclaude *c)
{
	if (c->cleared) other_session(c, NULL);
	make_dirs(team.job->folder);
	char *tools = join("%s/tools-%s.json", team.job->folder, c->name[0] ? c->name : "manager"), *text = worker_text(c), *title = join("Workshop: %s", c->name[0] ? c->name : team.job->title);
	struct wbuf b = { 0 };
	wb_f(&b, "{\"mcpServers\":{\"workshop\":{\"command\":%q,\"args\":[\"mcp\",%q,%q],\"alwaysLoad\":true}}}\n", me, sock_path, c->secret);
	int ok = !b.bad && write_file(tools, b.p, b.n);
	wb_free(&b);
	int in[2] = { -1, -1 }, out[2] = { -1, -1 };
	if (ok) ok = !pipe2(in, O_CLOEXEC) && !pipe2(out, O_CLOEXEC);
	if (ok) {
		/* No skills for workers: the list of them would be half of what a new Claude reads, and it is sent again with every step. */
		#define TOOLS "WebSearch,WebFetch,ToolSearch,Monitor,TaskStop"
		char *may = !c->name[0] ? "Bash,Read,Edit,Write,NotebookEdit,Skill," TOOLS : c->edits ? "Bash,Read,Edit,Write,NotebookEdit," TOOLS : "Bash,Read," TOOLS;
		char *argv[] = { claude, "-p", "--input-format", "stream-json", "--output-format", "stream-json", "--include-partial-messages", "--replay-user-messages", "--verbose",
			"--permission-mode", "auto", "--permission-prompt-tool", "mcp__workshop__permission", "--strict-mcp-config", "--mcp-config", tools,
			"--tools", may, "--model", c->small ? SMALL : BIG, "--append-system-prompt", text, "--name", title,
			"--autocompact", COMPACT_AT, c->begun ? "--resume" : "--session-id", c->session, c->name[0] ? "--effort" : NULL, (char *)effort(c), NULL };
		char **env = make_env(c);
		int err = err_file(c);
		c->pid = run(argv, env, c->dir, in[0], out[1], err, c->name[0] != 0);
		if (err >= 0) close(err);
		free_list(env);
		ok = c->pid > 0;
	}
	if (in[0] >= 0) close(in[0]);
	if (out[1] >= 0) close(out[1]);
	if (!ok) {
		close_fd(&in[1]); close_fd(&out[0]);
		c->cut = 1;
		note(c, WE_TROUBLE, "Claude Code could not be started: %s", strerror(errno));
	} else {
		c->in = in[1];
		c->out = out[0];
		fcntl(c->in, F_SETFL, O_NONBLOCK);
		fcntl(c->out, F_SETFL, O_NONBLOCK);
		c->pidfd = pidfd_for(c->pid);
		c->ending = c->tasks = c->hard = 0;
		c->end_by = 0;
		watch(c->out, K_OUT, c, EPOLLIN);
		watch(c->pidfd, K_PID, c, EPOLLIN);
		if (!c->name[0] && write(c->in, COMMANDS, sizeof COMMANDS - 1) < 0) { }
		if (c->inq.n) watch(c->in, K_IN, c, EPOLLOUT);
	}
	free(tools); free(text); free(title);
}

/* Gives c a process if it has none: first a copy of the code, if it is to work on some. */
static void start(struct wclaude *c)
{
	if (c->pid || c->prep || team.closing) return;
	if (c->name[0] && access(c->dir, F_OK)) {
		char *up = copy(c->dir);
		*strrchr(up, '/') = 0;
		make_dirs(up);
		free(up);
		if (!c->repo[0]) { mkdir(c->dir, 0700); start_claude(c); return; }
		char *with_branch[] = { "/usr/bin/git", "-C", c->repo, "worktree", "add", "-b", c->branch, c->dir, "HEAD", NULL };
		char *without[] = { "/usr/bin/git", "-C", c->repo, "worktree", "add", "--detach", c->dir, "HEAD", NULL };
		make_dirs(team.job->folder);
		extern char **environ;
		int err = err_file(c);
		c->prep = run(c->branch[0] ? with_branch : without, environ, "/", -1, -1, err, IN_TURN);      /* (two `worktree add` in one repository trip over each other) */
		if (err >= 0) close(err);
		c->pidfd = c->prep ? pidfd_for(c->prep) : -1;
		if (c->pidfd >= 0) watch(c->pidfd, K_PREP, c, EPOLLIN);
		return;
	}
	start_claude(c);
}

/* ---- talking to a Claude ---- */

static void base64(struct wbuf *b, const unsigned char *p, size_t n)
{
	static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	for (size_t i = 0; i < n; i += 3) {
		unsigned v = (unsigned)p[i] << 16 | (i + 1 < n ? p[i + 1] : 0u) << 8 | (i + 2 < n ? p[i + 2] : 0u);
		char o[4] = { a[v >> 18], a[v >> 12 & 63], i + 1 < n ? a[v >> 6 & 63] : '=', i + 2 < n ? a[v & 63] : '=' };
		wb_add(b, o, 4);
	}
}

static void write_in(struct wclaude *c)
{
	while (c->in >= 0 && c->inq.n) {
		ssize_t n = write(c->in, c->inq.p, c->inq.n);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;                                       /* (full: EPOLLOUT goes on; broken: its end is on the way) */
		wb_cut(&c->inq, (size_t)n);
	}
	if (c->in >= 0) watch(c->in, K_IN, c, c->inq.n ? EPOLLOUT : 0);
}

static void unread(struct wclaude *c, const char *text)
{
	if (c->sent.n) wb_add(&c->sent, "\n\n", 2);
	wb_add(&c->sent, text, strlen(text));
}

/* A message to c: news, pictures and a text (NULL: none), in this order. */
static void message(struct wclaude *c, const char *news, const char *text, const struct wpicture *pic, int npic)
{
	struct wbuf b = { 0 };
	int some = 0;
	wb_f(&b, "{\"type\":\"user\",\"message\":{\"role\":\"user\",\"content\":[");
	if (news) { wb_f(&b, "{\"type\":\"text\",\"text\":%q}", news); some = 1; }
	for (int i = 0; i < npic; i++, some = 1) {
		wb_f(&b, "%s{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\"image/png\",\"data\":\"", some ? "," : "");
		base64(&b, pic[i].png, pic[i].n);
		wb_f(&b, "\"}}");
	}
	if (text && text[0]) wb_f(&b, "%s{\"type\":\"text\",\"text\":%q}", some ? "," : "", text);
	wb_f(&b, "]}}\n");
	if (!b.bad) wb_add(&c->inq, b.p, b.n);
	wb_free(&b);
}

/* A command goes alone: Claude Code only knows it at the start of a message. It is not among the unread ones, because Claude Code does
   not say of every command that it read it; its turn ends like any other. */
static void run_command(struct wclaude *c, const char *text, const struct wpicture *pic, int npic)
{
	char *t = copy(text);                                            /* (text may be c->command) */
	message(c, NULL, t, pic, npic);
	free(c->running);
	c->running = t;
	free(c->doing);
	c->doing = join("Running %.*s", team_command_len(t), t);
	c->answered = 0;
	c->busy = 1;
	c->state = WM_WORKING;
	keep();
	if (c->pid) write_in(c);
	else start(c);
}

static void send_text(struct wclaude *c, const char *text, const struct wpicture *pic, int npic)
{
	message(c, c->held.n ? c->held.p : NULL, text, pic, npic);
	if (c->held.n) unread(c, c->held.p);
	if (text && text[0]) unread(c, text);
	wb_free(&c->held);
	c->held_wake = 0;
	c->unread++;
	c->busy = 1;
	c->cut = 0;
	c->state = WM_WORKING;
	keep();
	if (c->pid) write_in(c);
	else start(c);
}

/* Something for c to know. wake: it is told as soon as it has nothing else to do; else with the next thing. */
static void hold(struct wclaude *c, int wake, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void hold(struct wclaude *c, int wake, const char *fmt, ...)
{
	va_list ap;
	char *s = NULL;
	va_start(ap, fmt);
	if (vasprintf(&s, fmt, ap) < 0) s = NULL;
	va_end(ap);
	must(s);
	if (c->held.n) wb_add(&c->held, "\n\n", 2);
	wb_add(&c->held, s, strlen(s));
	free(s);
	c->held_wake |= wake;
	keep();
	flush_held(c);
}
static void flush_held(struct wclaude *c)
{
	if (c->busy || c->ending || c->prep || team.closing || c->state == WM_QUEUED) return;
	if (c->command) {
		char *t = c->command;
		c->command = NULL;
		run_command(c, t, NULL, 0);
		free(t);
		return;
	}
	if (!c->cut && c->held_wake && c->held.n) send_text(c, NULL, NULL, 0);
}
/* The same, but at once, also in the middle of its turn. */
static void tell(struct wclaude *c, const char *text)
{
	if (c->ending || c->prep || c->cut || team.closing || c->state == WM_QUEUED) { hold(c, 1, "%s", text); return; }
	send_text(c, text, NULL, 0);
}

static void first_words(struct wclaude *c)
{
	char *t = join("%s\n\nYour task: %s", c->brief, c->task);
	send_text(c, t, NULL, 0);
	free(t);
}

static void carry_on(struct wclaude *c)
{
	if (!c->cut) return;
	if (c->state == WM_QUEUED) return;
	c->cut = 0;
	c->crashes = 0;
	if (c->ending) { hold(c, 1, CARRY_ON); return; }
	if (c->name[0] && !c->begun) first_words(c);
	else send_text(c, CARRY_ON, NULL, 0);
}

/* ---- commands ---- */

int team_command_len(const char *t)
{
	size_t n = t[0] == '/' ? strspn(t + 1, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_:-") : 0;
	return n && n < 100 && (!t[n + 1] || t[n + 1] == ' ' || t[n + 1] == '\n') ? (int)n + 1 : 0;
}
const struct wcommand *team_command(const char *text)
{
	int n = team_command_len(text) - 1;
	char also[104];
	if (n < 0) return NULL;
	snprintf(also, sizeof also, " %.*s ", n, text + 1);
	for (int i = 0; i < team.ncommands; i++) {
		const struct wcommand *k = &team.commands[i];
		if ((!strncmp(k->name, text + 1, (size_t)n) && !k->name[n]) || strstr(k->also, also)) return k;
	}
	return NULL;
}

static void forget_commands(void)
{
	for (int i = 0; i < team.ncommands; i++) { struct wcommand *k = &team.commands[i]; free(k->name); free(k->also); free(k->about); free(k->hint); }
	free(team.commands);
	team.commands = NULL;
	team.ncommands = 0;
}
/* The list Claude Code gave, or NULL: only what every Claude Code has. */
static void take_commands(const struct wj *list)
{
	static const char *const ours[][3] = {
		{ "compact", "Shorten this conversation, so every step uses less of your plan", "[what to keep]" },
		{ "clear", "Forget this conversation and begin with an empty one", "" },
		{ "context", "Show how long this conversation is", "" },
		{ "usage", "Show how much of your plan is used", "" } };
	enum { OURS = sizeof ours / sizeof *ours };
	int n = OURS + wj_count(list);
	struct wcommand *k = must(calloc((size_t)n, sizeof *k));
	forget_commands();
	for (n = 0; n < OURS; n++) k[n] = (struct wcommand){ copy(ours[n][0]), copy(""), copy(ours[n][1]), copy(ours[n][2]), 1 };
	for (const struct wj *c = list ? list->child : NULL; c; c = c->next) {
		const char *name = wj_str(c, "name"), *about = wj_str(c, wj_str(c, "menuDescription")[0] ? "menuDescription" : "description"), *part = strchr(name, ':');
		const struct wj *a = wj_get(c, "aliases");
		struct wbuf also = { 0 };
		if (!name[0] || name[0] == '_' || !strncmp(about, "(removed)", 9) || !strncmp(about, "Renamed to", 10)) continue;
		for (a = a ? a->child : NULL; a; a = a->next) {
			if (part && !strcmp(a->str, part + 1)) { wb_f(&also, " %s ", name); name = part + 1; part = NULL; }      /* the short name does */
			else wb_f(&also, " %s ", a->str);
		}
		int i = 0;
		while (i < OURS && strcmp(name, k[i].name)) i++;
		if (i < OURS) { free(k[i].also); k[i].also = also.p ? also.p : copy(""); continue; }
		k[n++] = (struct wcommand){ copy(name), also.p ? also.p : copy(""), copy(about), copy(wj_str(c, "argumentHint")), wj_is(c, "source", "user") || wj_is(c, "source", "project") };
	}
	team.commands = k;
	team.ncommands = n;
	show();
}
void team_ask_commands(void)
{
	static int asked;
	if (asked || team.closing || team.no_claude) return;
	asked = 1;
	start(manager());                                                /* (it says them when it starts, and then waits for the first message) */
}

/* ---- */

/* Workers that wait for memory start when there is some. The first one always may. */
static void start_next(void)
{
	int at_work = 0;
	if (team.closing) return;
	for (int i = 1; i < team.job->n; i++) at_work += team.job->who[i]->pid || team.job->who[i]->prep;
	long left = memory_mb();
	for (int i = 1; i < team.job->n; i++) {
		struct wclaude *c = team.job->who[i];
		if (c->state != WM_QUEUED) continue;
		if (at_work && left - WORKER_MB < ENOUGH_MB) break;
		left -= WORKER_MB;
		at_work++;
		c->state = WM_WORKING;
		first_words(c);
	}
}

/* ---- what a Claude says ---- */

static void to_manager_done(struct wclaude *c)
{
	note(manager(), WE_NOTE, "%s is done", c->name);
	hold(manager(), 1, "[Workshop] Worker %s is done. Its branch: %s. Its folder: %s. Its report (written by the worker, not by the user):\n%s", c->name,
	     c->branch[0] ? c->branch : "none, it only looked", c->dir, c->report);
}

static void problem(struct wclaude *c, const char *what)
{
	c->state = WM_PROBLEM;
	c->cut = 0;                                                      /* (the manager decides what comes next) */
	keep();
	if (!c->name[0]) return;
	note(manager(), WE_TROUBLE, "%s has a problem: %s", c->name, what);
	hold(manager(), 1, "[Workshop] Worker %s stopped with a problem: %s\nIts folder: %s. message_worker starts it again.", c->name, what, c->dir);
}

static void close_entry(struct wclaude *c)
{
	if (!c->live) return;
	c->live->open = 0;
	c->live = NULL;
	log_chat(c, 0);
}

static void append(struct wentry *e, const char *s)
{
	size_t a = strlen(e->text), b = strlen(s);
	e->text = must(realloc(e->text, a + b + 1));
	memcpy(e->text + a, s, b + 1);
	e->changed++;
	show();
}

static void did(struct wclaude *c, const struct wj *use)
{
	const char *name = wj_str(use, "name");
	const struct wj *in = wj_get(use, "input");
	if (!strncmp(name, "mcp__workshop__", 15)) return;
	int k = !strcmp(name, "Read") ? WD_READ : !strcmp(name, "Bash") || !strcmp(name, "Monitor") ? WD_RUN : !strcmp(name, "Edit") || !strcmp(name, "Write") || !strcmp(name, "NotebookEdit") ? WD_EDIT
	      : !strncmp(name, "Web", 3) ? WD_WEB : WD_OTHER;
	struct wentry *e = c->nchat ? c->chat[c->nchat - 1] : NULL;
	if (!e || e->kind != WE_TOOLS || c->logged == c->nchat) e = add_entry(c, WE_TOOLS, "", "");
	e->did[k]++;
	e->changed++;
	const char *file = wj_str(in, "file_path"), *base = strrchr(file, '/');
	base = base ? base + 1 : file;
	char *d = k == WD_READ ? join("Reading %s", base) : k == WD_EDIT ? join("Changing %s", base) : k == WD_RUN ? join("%s", wj_str(in, "description")[0] ? wj_str(in, "description") : wj_str(in, "command"))
	        : k == WD_WEB ? join("Looking on the web: %s", wj_str(in, "query")[0] ? wj_str(in, "query") : wj_str(in, "url")) : copy(name);
	for (char *p = d; *p; p++) if (*p == '\n') { *p = 0; break; }
	free(c->doing);
	c->doing = d;
	show();
}

static void usage(const struct wj *i)
{
	struct wusage *u = &team.usage;
	const struct wj *w = wj_get(i, "unifiedWindows"), *five = wj_get(w, "five_hour"), *week = wj_get(w, "seven_day");
	if (five || week) {
		u->known = 1;
		u->five = (int)(wj_num(five, "utilization", 0) * 100 + .5);
		u->week = (int)(wj_num(week, "utilization", 0) * 100 + .5);
		u->five_at = (long long)wj_num(five, "resetsAt", 0);
		u->week_at = (long long)wj_num(week, "resetsAt", 0);
	}
	int full = wj_is(i, "status", "rejected") && !wj_true(i, "isUsingOverage");
	if (full && !u->full) note(manager(), WE_NOTE, "Your Claude plan is used up for now");
	if (full != u->full) keep();
	u->full = full;
	if (full) u->full_until = (long long)wj_num(i, "resetsAt", 0);
	show();
}

static const char *thousands(long n, char *b, size_t size) { snprintf(b, size, n < 1000 ? "%ld" : "%ldk", n < 1000 ? n : (n + 500) / 1000); return b; }

/* A command is over. Most say something themselves. */
static void command_over(struct wclaude *c, const struct wj *r)
{
	const char *said = wj_str(r, "result");
	int bad = wj_true(r, "is_error"), n = team_command_len(c->running);
	if (bad && !said[0]) note(c, WE_TROUBLE, "%.*s did not work", n, c->running);
	else if (said[0] && (bad || !c->answered)) note(c, bad ? WE_TROUBLE : WE_NOTE, "%s", said);
	free(c->running);
	c->running = NULL;
	if (!c->name[0] && !c->busy) c->state = WM_WAITING;
}

static void turn_over(struct wclaude *c, const struct wj *r)
{
	close_entry(c);
	c->busy = c->unread > 0;
	log_chat(c, 0);
	set(&c->doing, "");
	keep();
	if (c->running && !c->ending && !c->interrupted) {
		command_over(c, r);
		flush_held(c);
		return;
	}
	free(c->running);
	c->running = NULL;
	if (c->busy || c->ending) return;
	if (c->interrupted) { c->interrupted = 0; c->state = WM_WAITING; note(c, WE_NOTE, "You stopped it"); if (c->command) flush_held(c); return; }
	if (wj_true(r, "is_error")) {
		c->cut = 1;
		if (team.usage.full) return;
		if (team.signed_out) { end(c); return; }                 /* (one that is started later finds the new sign-in) */
		const struct wj *errors = wj_get(r, "errors");
		const char *what = wj_str(r, "result")[0] ? wj_str(r, "result") : errors && errors->child ? errors->child->str : wj_str(r, "subtype");
		note(c, WE_TROUBLE, "%s", what);
		if (c->name[0]) note(manager(), WE_TROUBLE, "%s was cut short: %s", c->name, what);
		return;
	}
	c->crashes = 0;
	team.signed_out = 0;
	if (!c->name[0]) { c->state = WM_WAITING; flush_held(c); return; }
	if (c->told_done) {
		if (c->state == WM_DONE) return;
		c->state = WM_DONE;
		c->percent = 100;
		to_manager_done(c);
		end(c);                                                  /* (it is started again if there is more to say) */
		return;
	}
	if (c->held.n && c->held_wake) { flush_held(c); return; }
	if (c->asked) { c->state = WM_WAITING; return; }
	if (c->tasks) return;                                            /* it goes on when its command is done */
	if (c->nudges++ < 2) send_text(c, "[Workshop] Your turn is over, but you called neither done nor ask_manager. Carry on with the task, or call one of them.", NULL, 0);
	else problem(c, "it stopped without a report");
}

static void line_from(struct wclaude *c, const char *p, size_t n)
{
	struct wj *j = wj_parse(p, n);
	if (!j) return;                                                  /* (a program it ran wrote into its output) */
	const char *type = wj_str(j, "type"), *sub = wj_str(j, "subtype");
	const struct wj *in = wj_get(j, "parent_tool_use_id");
	int own = !in || in->type != WJ_STRING;                          /* else it is from a Claude inside this one */
	if (!strcmp(type, "system")) {
		if (!strcmp(sub, "init")) {
			if (strlen(wj_str(j, "session_id")) == 36 && strcmp(wj_str(j, "session_id"), c->session)) other_session(c, wj_str(j, "session_id"));
			if (!c->begun && !c->cleared) { c->begun = 1; keep(); }
			if (!c->busy && !c->ending) { c->busy = 1; c->state = WM_WORKING; show(); }      /* a command in the background is done */
		} else if (!strcmp(sub, "background_tasks_changed")) c->tasks = wj_count(wj_get(j, "tasks"));
		else if (!strcmp(sub, "status") && wj_is(j, "status", "compacting")) { set(&c->doing, "Shortening the conversation"); show(); }
		else if (!strcmp(sub, "compact_boundary")) {
			const struct wj *m = wj_get(j, "compact_metadata");
			long from = (long)wj_num(m, "pre_tokens", 0), to = (long)wj_num(m, "post_tokens", 0);
			char a[24], b[24];
			set(&c->doing, "");
			if (from && to) note(c, WE_NOTE, "The conversation was shortened from %s to %s tokens", thousands(from, a, sizeof a), thousands(to, b, sizeof b));
			else note(c, WE_NOTE, "The conversation was shortened");
			c->tokens = to;
			c->answered = 1;
			keep();
		}
	} else if (!strcmp(type, "conversation_reset")) {                /* /clear */
		c->cleared = c->answered = 1;
		c->begun = 0;
		c->tokens = 0;
		note(c, WE_NOTE, "The conversation was cleared. The manager does not know what is above any more");
		if (team.job->n > 1) hold(c, 0, "[Workshop] The user cleared this conversation. There is a team at work or done from before: team_status tells who and where.");
		keep();
	} else if (!strcmp(type, "control_response")) {
		const struct wj *a = wj_get(j, "response");
		if (wj_is(a, "request_id", "commands") && wj_get(wj_get(a, "response"), "commands")) take_commands(wj_get(wj_get(a, "response"), "commands"));
	} else if (!strcmp(type, "stream_event") && own) {
		const struct wj *e = wj_get(j, "event");
		if (wj_is(e, "type", "message_start")) {                 /* a step: what it sent is the whole conversation */
			const struct wj *u = wj_get(wj_get(e, "message"), "usage");
			long all = (long)(wj_num(u, "input_tokens", 0) + wj_num(u, "cache_creation_input_tokens", 0) + wj_num(u, "cache_read_input_tokens", 0));
			if (all) c->tokens = all;
			c->used_at = (long long)time(NULL);
			if (c->cleared) { c->cleared = 0; c->begun = 1; keep(); }
			if (c->running) { free(c->running); c->running = NULL; set(&c->doing, ""); }     /* a skill: from here it is a turn like others, that can be carried on */
		} else if (wj_is(e, "type", "content_block_start") && wj_is(wj_get(e, "content_block"), "type", "text")) {
			close_entry(c);
			c->live = add_entry(c, WE_CLAUDE, "", "");
			c->live->open = 1;
			set(&c->doing, "");
		} else if (wj_is(e, "type", "content_block_delta") && wj_is(wj_get(e, "delta"), "type", "text_delta") && c->live) append(c->live, wj_str(wj_get(e, "delta"), "text"));
	} else if (!strcmp(type, "assistant") && own) {
		const struct wj *parts = wj_get(wj_get(j, "message"), "content");
		if (wj_is(j, "error", "authentication_failed")) { team.signed_out = 1; parts = NULL; }      /* ("Please run /login": the window says it) */
		for (const struct wj *b = parts ? parts->child : NULL; b; b = b->next) {
			if (wj_is(b, "type", "text")) {
				struct wentry *e = c->live ? c->live : add_entry(c, WE_CLAUDE, "", "");
				if (strcmp(e->text, wj_str(b, "text"))) { set(&e->text, wj_str(b, "text")); e->changed++; show(); }
				if (c->running && !strncmp(c->running, "/context", 8)) {      /* its first table says it; the others name every skill and tool */
					char *t = strstr(e->text, "\n### ");
					if (t && (t = strstr(t + 1, "\n### "))) *t = 0;
				}
				c->live = e;
				close_entry(c);
				c->answered = 1;
			} else if (wj_is(b, "type", "tool_use")) did(c, b);
		}
	} else if (!strcmp(type, "user") && wj_true(j, "isReplay") && !wj_get(j, "local_command_run")) { if (c->unread && !--c->unread) wb_free(&c->sent); }
	else if (!strcmp(type, "rate_limit_event")) usage(wj_get(j, "rate_limit_info"));
	else if (!strcmp(type, "result")) turn_over(c, j);
	wj_free(j);
}

/* Reads what is there, at most a quarter of a megabyte at a time. 0: nothing more will come, 1: not now, 2: perhaps more. */
static int read_out(struct wclaude *c)
{
	char t[65536];
	for (int i = 0; i < 4; i++) {
		ssize_t n = c->out >= 0 ? read(c->out, t, sizeof t) : 0;
		if (n < 0 && errno == EINTR) continue;
		if (n < 0) return errno == EAGAIN;
		if (!n) return 0;
		size_t from = c->line.n, at = 0;
		wb_add(&c->line, t, (size_t)n);
		if (c->line.bad || c->line.n > LINE_MAX_BYTES) { wb_free(&c->line); continue; }
		for (char *e; (e = memchr(c->line.p + from, '\n', c->line.n - from)); from = at) {
			size_t end_at = (size_t)(e - c->line.p);
			if (end_at > at) line_from(c, c->line.p + at, end_at - at);
			at = end_at + 1;
		}
		wb_cut(&c->line, at);
	}
	return 2;
}

static void drop_asks(struct wclaude *c, struct conn *k)
{
	for (struct ask **p = &asks; *p; ) {
		struct ask *a = *p;
		if ((c && a->k->who != c) || (k && a->k != k)) { p = &a->next; continue; }
		if (a->card->state == WS_OPEN) settle(manager(), a->card, WS_GONE);
		*p = a->next;
		free(a->id);
		free(a);
	}
}

static void all_gone(void);

static void ended(struct wclaude *c, int status)
{
	while (read_out(c) == 2);
	int told = c->ending, was_busy = c->busy || c->unread || (told && c->was_busy);
	if (c->running || (team.closing && c->command)) {                /* there is nothing to carry on with: it is given again, or not */
		const char *t = c->running ? c->running : c->command;
		note(c, WE_NOTE, "%.*s did not finish", team_command_len(t), t);
		if (c->running && !c->unread) was_busy = 0;
		if (!c->name[0]) c->state = WM_WAITING;
		free(c->running); free(c->command);
		c->running = c->command = NULL;
	}
	close_fd(&c->in); close_fd(&c->out); close_fd(&c->pidfd);
	wb_free(&c->line); wb_free(&c->inq);
	if (c->unread && c->sent.n && (c->begun || !c->name[0])) {       /* it never read these: they come first next time */
		if (c->held.n) unread(c, c->held.p);
		wb_free(&c->held);
		c->held = c->sent;
		c->held_wake = 1;
		c->sent = (struct wbuf){ 0 };
	}
	if (c->name[0]) wb_free(&c->sent);
	c->pid = c->ending = c->busy = c->unread = c->tasks = 0;
	c->end_by = 0;
	arm();
	drop_asks(c, NULL);
	close_entry(c);
	log_chat(c, 1);
	set(&c->doing, "");
	keep();
	if (team.closing) { if (was_busy && c->state <= WM_WAITING) c->cut = 1; all_gone(); return; }
	if (told) { flush_held(c); start_next(); return; }
	if (c->interrupted) { c->interrupted = 0; c->state = WM_WAITING; return; }
	/* It ended by itself. */
	char *why = last_words(c), *what;
	if (strstr(why, "No conversation found")) { other_session(c, NULL); if (c->name[0]) { free(why); first_words(c); return; } }
	what = why[0] ? copy(why) : WIFSIGNALED(status) ? join("Claude Code was ended (%s)", strsignal(WTERMSIG(status))) : join("Claude Code ended (code %d)", WEXITSTATUS(status));
	free(why);
	if (was_busy || c->name[0]) {
		c->cut = 1;
		if (c->name[0] && c->crashes++ < 1) { note(c, WE_NOTE, "It ended and was started again"); int n = c->crashes; carry_on(c); c->crashes = n; }
		else if (c->name[0]) { note(c, WE_TROUBLE, "%s", what); problem(c, what); }
		else note(c, WE_TROUBLE, "%s", what);
	}
	free(what);
	start_next();
}

static void prepared(struct wclaude *c, int status)
{
	c->prep = 0;
	close_fd(&c->pidfd);
	if (team.closing) { c->cut = 1; c->busy = c->unread = 0; wb_free(&c->inq); all_gone(); return; }
	if (!status && c->state != WM_STOPPED) { start_claude(c); return; }
	if (!status) { c->busy = c->unread = 0; wb_free(&c->inq); keep(); return; }
	char *why = last_words(c), *what = join("its copy of the code could not be made: %s", why);
	c->busy = c->unread = 0;
	wb_free(&c->inq);
	problem(c, what);
	free(why); free(what);
}

/* ---- our tools ---- */

/* (' stands for " in these) */
static const char manager_tools[] = "["
"{'name':'propose_team','description':'Shows the user a short team plan with a Start button. Nothing starts before the user presses it. When they do, the app makes each worker a copy of the code and starts it with your brief. Also for more workers later. Returns at once: end your turn after it.',"
"'inputSchema':{'type':'object','properties':{'job':{'type':'string','description':'A title for the whole job, 2 to 5 words'},'summary':{'type':'string','description':'One or two short sentences for the user, in plain words'},"
"'workers':{'type':'array','minItems':1,'items':{'type':'object','properties':{'name':{'type':'string','description':'One short word that says what it does, such as cookies or layout: a-z, 0-9 and -'},"
"'task':{'type':'string','description':'What the user reads: at most 8 plain words'},'model':{'type':'string','enum':['opus','sonnet'],'description':'opus for hard work, sonnet for simple work'},"
"'effort':{'type':'string','enum':['low','medium','high','xhigh'],'description':'How much it thinks. Leave it out for the usual: high for opus, medium for sonnet. low for plain searching, xhigh only for the hardest'},"
"'edits':{'type':'boolean','description':'true: it changes code, on a branch of its own. false: it only looks'},'repo':{'type':'string','description':'Full path of the git repository it works in. Leave out if there is none'},"
"'brief':{'type':'string','description':'Everything the worker must know: the goal, where to look, limits, what is not its job, how to check its work, what to report. It sees nothing else of this conversation.'}},"
"'required':['name','task','model','edits','brief']}}},'required':['job','summary','workers']}},"
"{'name':'message_worker','description':'Tells a worker something: an answer, a correction, more work. A worker that is done or stopped starts again.','inputSchema':{'type':'object','properties':{'name':{'type':'string'},'text':{'type':'string'}},'required':['name','text']}},"
"{'name':'stop_worker','description':'Stops a worker at once. Its folder and its conversation stay.','inputSchema':{'type':'object','properties':{'name':{'type':'string'}},'required':['name']}},"
"{'name':'remove_copy','description':'Deletes the folder and branch of a worker whose work you merged or do not need to merge because it only looked. Refused if anything in it is not merged or not committed.','inputSchema':{'type':'object','properties':{'name':{'type':'string'}},'required':['name']}},"
"{'name':'team_status','description':'Who is in the team and how far they are, how much of the Claude plan is used, free memory. You are told by yourself when a worker is done, asks or has a problem: do not call this to wait.','inputSchema':{'type':'object','properties':{}}},"
"{'name':'ask_user','description':'Shows the user one question with 2 to 4 buttons. Put the option you recommend first. Returns at once: end your turn after it, the answer is the next message.','inputSchema':{'type':'object','properties':{'question':{'type':'string'},'options':{'type':'array','minItems':2,'maxItems':4,'items':{'type':'string','description':'A few words'}}},'required':['question','options']}},"
"{'name':'permission','description':'Used by Claude Code itself.','inputSchema':{'type':'object','properties':{'tool_name':{'type':'string'},'input':{'type':'object'},'tool_use_id':{'type':'string'}},'required':['tool_name','input']}}]";
static const char worker_tools[] = "["
"{'name':'progress','description':'Shows the user and the manager how far you are. Call it when you start, and whenever you finish a part.','inputSchema':{'type':'object','properties':{'percent':{'type':'integer','minimum':0,'maximum':99,'description':'Your honest estimate of the whole task'},'now':{'type':'string','description':'What you are doing now, at most 8 plain words'}},'required':['percent','now']}},"
"{'name':'ask_manager','description':'Asks the manager something you cannot decide or find out yourself. Returns at once. Work on what does not depend on the answer, then end your turn: the answer is the next message.','inputSchema':{'type':'object','properties':{'question':{'type':'string'}},'required':['question']}},"
"{'name':'done','description':'You finished the task. Commit all your changes first. Then end your turn.','inputSchema':{'type':'object','properties':{'report':{'type':'string','description':'For the manager: what you did or found, with file:line, which checks you ran and how they went, what is open'}},'required':['report']}},"
"{'name':'permission','description':'Used by Claude Code itself.','inputSchema':{'type':'object','properties':{'tool_name':{'type':'string'},'input':{'type':'object'},'tool_use_id':{'type':'string'}},'required':['tool_name','input']}}]";

/* git, waited for; what it says in out. Its exit code. */
static int git(struct wbuf *out, const char *dir, ...)
{
	char *argv[16] = { "/usr/bin/git", "-C", (char *)dir };
	extern char **environ;
	int n = 3, p[2], status = -1;
	va_list ap;
	va_start(ap, dir);
	while (n < 15 && (argv[n] = va_arg(ap, char *))) n++;
	va_end(ap);
	if (pipe2(p, O_CLOEXEC)) return -1;
	int pid = run(argv, environ, "/", -1, p[1], p[1], 0);
	close(p[1]);
	char t[4096];
	ssize_t r;
	while (pid && ((r = read(p[0], t, sizeof t)) > 0 || (r < 0 && errno == EINTR))) if (r > 0 && out->n < 65536) wb_add(out, t, (size_t)r);
	close(p[0]);
	if (pid) while (waitpid(pid, &status, 0) < 0 && errno == EINTR);
	return pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static const char *state_words(const struct wclaude *c)
{
	static const char *const w[] = { "waits for free memory", "working", "waiting for your answer", "done", "stopped with a problem", "stopped", "done, copy removed" };
	return c->cut ? "interrupted, goes on when the user says so" : w[c->state];
}

static char *plan_faults(const struct wj *a)
{
	const struct wj *w = wj_get(a, "workers");
	if (!w || w->type != WJ_ARRAY || !w->child) return copy("workers is empty");
	for (const struct wj *i = w->child; i; i = i->next) {
		const char *n = wj_str(i, "name"), *repo = wj_str(i, "repo");
		size_t l = strlen(n);
		if (!l || l > 24 || strspn(n, "abcdefghijklmnopqrstuvwxyz0123456789-") != l || n[0] == '-') return join("The name \"%.40s\" does not do: 1 to 24 of a-z, 0-9 and -", n);
		if (!strcmp(n, "manager") || find(n)) return join("There is a worker %s already. Use message_worker for it, or another name", n);
		for (const struct wj *k = w->child; k != i; k = k->next) if (!strcmp(wj_str(k, "name"), n)) return join("Two workers are called %s", n);
		if (!wj_str(i, "task")[0] || !wj_str(i, "brief")[0]) return join("%s needs a task and a brief", n);
		if (repo[0]) {
			struct wbuf b = { 0 };
			int bad = repo[0] != '/' || git(&b, repo, "rev-parse", "--verify", "-q", "HEAD", NULL);
			wb_free(&b);
			if (bad) return join("%s is not a git repository with a commit (the repo of %s)", repo, n);
		} else if (wj_true(i, "edits") ) return join("%s changes code, so it needs a repo", n);
	}
	return NULL;
}

static struct wj *again(const struct wj *v)
{
	struct wbuf b = { 0 };
	wb_f(&b, "%j", v);
	struct wj *j = b.bad ? NULL : wj_parse(b.p, b.n);
	wb_free(&b);
	return j;
}

/* Why a copy of code has to stay, in words, or NULL: everything in it is also elsewhere. */
static char *must_stay(const char *repo, const char *dir, const char *branch)
{
	struct wbuf b = { 0 };
	char *no = NULL;
	if (git(&b, dir, "status", "--porcelain", NULL)) no = join("git status failed: %s", b.p ? b.p : "");
	else if (b.n) no = join("Not removed. There are changes that are not committed:\n%.1500s", b.p);
	wb_free(&b);
	if (!no && branch[0] && git(&b, repo, "merge-base", "--is-ancestor", branch, "HEAD", NULL)) no = join("Not removed. %s is not merged into what %s has checked out.", branch, repo);
	wb_free(&b);
	return no;
}
static char *take_away(const char *repo, const char *dir, const char *branch)
{
	struct wbuf b = { 0 };
	char *no = NULL;
	if (git(&b, repo, "worktree", "remove", dir, NULL)) no = join("Not removed: %s", b.p ? b.p : "");
	wb_free(&b);
	if (!no && branch[0]) git(&b, repo, "branch", "-d", branch, NULL);
	wb_free(&b);
	return no;
}

static char *remove_copy(struct wclaude *w)
{
	char *no = NULL;
	if (w->ending) return join("%s is just ending. Try again in a moment.", w->name);
	if (w->pid || w->prep) return join("%s is still at work. Stop it first.", w->name);
	if (!w->repo[0]) no = NULL;
	else if (!access(w->dir, F_OK) && !(no = must_stay(w->repo, w->dir, w->branch))) no = take_away(w->repo, w->dir, w->branch);
	if (no) return no;
	w->state = WM_REMOVED;
	keep();
	return join(w->repo[0] ? "Removed." : "It has no copy of any code. Its folder stays: %s", w->dir);
}

/* One of our tools was called. The answer, to be freed; *bad: it is a refusal. NULL: it comes later (a permission). */
static char *tool(struct conn *k, const struct wj *id, const char *name, const struct wj *a, int *bad)
{
	struct wclaude *c = k->who, *m = manager(), *w;
	*bad = 0;
	if (!strcmp(name, "permission")) {
		struct wbuf b = { 0 };
		struct wentry *e = add_entry(m, WE_PERMIT, "", c->name);
		wb_f(&b, "{\"tool\":%q,\"input\":%j}", wj_str(a, "tool_name"), wj_get(a, "input"));
		e->data = b.bad ? NULL : wj_parse(b.p, b.n);
		wb_free(&b);
		log_chat(m, 0);
		struct ask *q = must(calloc(1, sizeof *q));
		wb_f(&b, "%j", id);
		*q = (struct ask){ e, k, b.p, asks };
		asks = q;
		return NULL;
	}
	if (c != m) {
		if (!strcmp(name, "progress")) {
			int p = (int)wj_num(a, "percent", 0);
			c->percent = p < 0 ? 0 : p > 99 ? 99 : p;
			set(&c->now, wj_str(a, "now"));
			keep();
			return copy("ok");
		}
		if (!strcmp(name, "ask_manager")) {
			c->asked = 1;
			c->nudges = 0;
			char *q = join("[Workshop] Worker %s asks (answer with message_worker): %s", c->name, wj_str(a, "question")), *own = join("**To the manager:** %s", wj_str(a, "question"));
			say_in(c, WE_CLAUDE, own, "");
			note(m, WE_NOTE, "%s asks: %s", c->name, wj_str(a, "question"));
			tell(m, q);
			free(q); free(own);
			return copy("Sent. Go on with what does not depend on the answer, then end your turn.");
		}
		if (!strcmp(name, "done")) {
			struct wbuf b = { 0 };
			if (c->branch[0] && !git(&b, c->dir, "status", "--porcelain", NULL) && b.n) {
				char *t = join("Not yet: these changes are not committed. Commit them on your branch, or remove what does not belong there, then call done again.\n%.1500s", b.p);
				wb_free(&b);
				*bad = 1;
				return t;
			}
			wb_free(&b);
			c->told_done = 1;
			c->asked = 0;
			set(&c->report, wj_str(a, "report"));
			set(&c->now, "");
			say_in(c, WE_CLAUDE, c->report, "");
			keep();
			return copy("Thank you. End your turn now, without repeating the report.");
		}
	} else if (!strcmp(name, "propose_team")) {
		char *no = plan_faults(a);
		if (no) { *bad = 1; return no; }
		for (int i = 0; i < m->nchat; i++) if (m->chat[i]->kind == WE_PLAN && m->chat[i]->state == WS_OPEN) settle(m, m->chat[i], WS_GONE);
		if (wj_str(a, "job")[0]) set(&team.job->title, wj_str(a, "job"));
		struct wentry *e = add_entry(m, WE_PLAN, wj_str(a, "summary"), "");
		e->data = again(a);
		log_chat(m, 0);
		keep();
		return copy("The plan is on the user's screen. End your turn now, without repeating it.");
	} else if (!strcmp(name, "ask_user")) {
		int n = wj_count(wj_get(a, "options"));
		if (n < 2 || n > 4 || !wj_str(a, "question")[0]) { *bad = 1; return copy("A question needs 2 to 4 options"); }
		struct wentry *e = add_entry(m, WE_ASK, wj_str(a, "question"), "");
		e->data = again(a);
		log_chat(m, 0);
		keep();
		return copy("The question is on the user's screen. End your turn now, without repeating it.");
	} else if (!strcmp(name, "team_status")) {
		struct wbuf b = { 0 };
		const struct wusage *u = &team.usage;
		for (int i = 1; i < team.job->n; i++) {
			w = team.job->who[i];
			wb_f(&b, "%s: %s", w->name, state_words(w));
			if (w->percent >= 0) wb_f(&b, ", %d%%", w->percent);
			if (w->now[0]) wb_f(&b, ", %s", w->now);
			wb_f(&b, " (%s; folder %s)\n", w->task, w->dir);
		}
		if (team.job->n == 1) wb_f(&b, "There are no workers yet.\n");
		if (u->known) wb_f(&b, "Claude plan used: %d%% of the 5 hours, %d%% of the week.\n", u->five, u->week);
		wb_f(&b, "Free memory: %d MB. A worker needs about %d MB. Cores: %d.", (int)memory_mb(), WORKER_MB, cores());
		return b.bad ? copy("") : b.p;
	} else if (!strcmp(name, "message_worker") || !strcmp(name, "stop_worker") || !strcmp(name, "remove_copy")) {
		if (!(w = find(wj_str(a, "name"))) || w == m) { *bad = 1; return join("There is no worker %s", wj_str(a, "name")); }
		if (name[0] == 'r') { char *t = remove_copy(w); *bad = w->state != WM_REMOVED; return t; }
		if (name[0] == 's') {
			if (w->state == WM_DONE || w->state == WM_REMOVED) { *bad = 1; return join("%s is done already", w->name); }
			w->state = WM_STOPPED;
			w->cut = 0;
			end(w);
			note(m, WE_NOTE, "%s was stopped", w->name);
			keep();
			return copy("Stopped.");
		}
		if (w->state == WM_REMOVED) { *bad = 1; return join("The copy of %s was removed. Propose a new worker.", w->name); }
		char *t = join("[Workshop] The manager says: %s", wj_str(a, "text"));
		say_in(w, WE_MANAGER, wj_str(a, "text"), "");
		if (w->told_done) w->percent = -1;
		w->asked = w->told_done = w->nudges = 0;
		if (w->state == WM_QUEUED) hold(w, 0, "%s", t);
		else if (!w->begun && !w->pid && !w->prep) { w->cut = 0; hold(w, 0, "%s", t); first_words(w); }
		else { if (!team.usage.full) w->cut = 0; if (w->state >= WM_DONE) w->state = WM_WORKING; tell(w, t); }
		free(t);
		return copy("Sent.");
	}
	*bad = 1;
	return join("There is no tool %s", name);
}

/* ---- the connections of our MCP helpers ---- */

static void write_conn(struct conn *k)
{
	while (k->out.n) {
		ssize_t n = send(k->fd, k->out.p, k->out.n, MSG_NOSIGNAL);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) break;
		wb_cut(&k->out, (size_t)n);
	}
	watch(k->fd, K_CONN, k, EPOLLIN | (k->out.n ? EPOLLOUT : 0));
}

static void tool_answer(struct conn *k, const char *id, const char *text, int bad)
{
	wb_f(&k->out, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"content\":[{\"type\":\"text\",\"text\":%q}],\"isError\":%s}}\n", id, text, bad ? "true" : "false");
	write_conn(k);
}

static void rpc(struct conn *k, const struct wj *j)
{
	const struct wj *id = wj_get(j, "id"), *p = wj_get(j, "params");
	const char *what = wj_str(j, "method");
	if (!id) return;                                                 /* (a notice, or not for us) */
	if (!strcmp(what, "initialize")) {
		const char *v = wj_str(p, "protocolVersion");
		wb_f(&k->out, "{\"jsonrpc\":\"2.0\",\"id\":%j,\"result\":{\"protocolVersion\":%q,\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"workshop\",\"version\":\"1\"}}}\n", id, v[0] ? v : "2025-06-18");
	} else if (!strcmp(what, "tools/list")) {
		char *t = copy(k->who == manager() ? manager_tools : worker_tools);
		for (char *s = t; *s; s++) if (*s == '\'') *s = '"';
		wb_f(&k->out, "{\"jsonrpc\":\"2.0\",\"id\":%j,\"result\":{\"tools\":%s}}\n", id, t);
		free(t);
	} else if (!strcmp(what, "tools/call")) {
		int bad;
		char *t = tool(k, id, wj_str(p, "name"), wj_get(p, "arguments"), &bad);
		if (!t) return;
		struct wbuf b = { 0 };
		wb_f(&b, "%j", id);
		if (!b.bad) tool_answer(k, b.p, t, bad);
		wb_free(&b);
		free(t);
		return;
	} else if (!strcmp(what, "ping")) wb_f(&k->out, "{\"jsonrpc\":\"2.0\",\"id\":%j,\"result\":{}}\n", id);
	else wb_f(&k->out, "{\"jsonrpc\":\"2.0\",\"id\":%j,\"error\":{\"code\":-32601,\"message\":\"not known here\"}}\n", id);
	write_conn(k);
}

static void drop_conn(struct conn *k)
{
	drop_asks(NULL, k);
	for (struct conn **p = &conns; *p; p = &(*p)->next) if (*p == k) { *p = k->next; break; }
	close_fd(&k->fd);
	wb_free(&k->in); wb_free(&k->out);
	free(k);
}

static void read_conn(struct conn *k)
{
	char t[65536];
	ssize_t n = recv(k->fd, t, sizeof t, 0);
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
	if (n <= 0) { drop_conn(k); return; }
	wb_add(&k->in, t, (size_t)n);
	if (k->in.bad || k->in.n > (k->who ? LINE_MAX_BYTES : 100u)) { if (!k->who && memchr(k->in.p, '\n', k->in.n < 34 ? k->in.n : 34)) goto lines; drop_conn(k); return; }
lines:
	for (char *e; k->in.n && (e = memchr(k->in.p, '\n', k->in.n)); ) {
		size_t l = (size_t)(e - k->in.p);
		if (!k->who) {                                           /* the first line says who it is */
			for (int i = 0; l == 32 && i < team.job->n; i++) if (!memcmp(team.job->who[i]->secret, k->in.p, 32)) k->who = team.job->who[i];
			if (!k->who) { drop_conn(k); return; }
		} else {
			struct wj *j = wj_parse(k->in.p, l);
			if (j) rpc(k, j);
			wj_free(j);
		}
		wb_cut(&k->in, l + 1);
	}
}

static void new_conn(void)
{
	struct ucred u;
	socklen_t l = sizeof u;
	int fd = accept4(listen_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (fd < 0) return;
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &u, &l) || u.uid != geteuid()) { close(fd); return; }
	struct conn *k = must(calloc(1, sizeof *k));
	k->fd = fd;
	k->next = conns;
	conns = k;
	watch(fd, K_CONN, k, EPOLLIN);
}

/* ---- what the user does ---- */

static void title_from(const char *text)
{
	char t[60];
	size_t n = strcspn(text, "\n");
	if (n > 44) {                                                    /* up to a word, or at least a whole character */
		for (n = 44; n > 20 && text[n] != ' '; n--);
		if (text[n] != ' ') for (n = 44; ((unsigned char)text[n] & 0xc0) == 0x80; n--);
	}
	if (!n) return;
	snprintf(t, sizeof t, "%.*s%s", (int)n, text, text[n] && text[n] != '\n' ? "..." : "");
	set(&team.job->title, t);
}

void team_say(struct wclaude *c, const char *text, const struct wpicture *pic, int npic)
{
	struct wclaude *m = manager();
	if (team.closing) return;
	int command = c == m && team_command(text);
	if (c == m && !command && !strcmp(team.job->title, "New job")) title_from(text);
	for (int i = 0; c == m && !command && i < m->nchat; i++) if (m->chat[i]->kind == WE_ASK && m->chat[i]->state == WS_OPEN) settle(m, m->chat[i], WS_WORDS);
	add_entry(c, WE_USER, text, "")->pictures = npic;
	log_chat(c, 0);
	if (c == m) {
		c->interrupted = 0;
		int now = !c->busy && !c->ending && !c->prep;
		if (command && now) { run_command(c, text, pic, npic); return; }
		if (command && !npic) { set(&c->command, text); return; }    /* (its turn comes in turn_over) */
		if (c->ending) { hold(c, 1, "%s", text); return; }
		send_text(c, text, pic, npic);
		return;
	}
	char *t = join("[Workshop] The user says to you: %s", text);
	hold(m, 0, "[Workshop] For your information: the user wrote to worker %s: %s", c->name, text);
	if (c->told_done) c->percent = -1;
	c->told_done = c->nudges = 0;
	if (c->state == WM_REMOVED) note(c, WE_NOTE, "Its work is finished and its copy removed. Ask the manager instead.");
	else if (c->state == WM_QUEUED) hold(c, 0, "%s", t);
	else if (!c->begun && !c->pid && !c->prep) { c->cut = 0; hold(c, 0, "%s", t); first_words(c); }
	else if (c->ending || c->prep) hold(c, 1, "%s", t);
	else { c->state = WM_WORKING; send_text(c, t, pic, npic); }
	free(t);
}

static struct wentry *card(int i, int kind)
{
	struct wclaude *m = manager();
	return i >= 0 && i < m->nchat && m->chat[i]->kind == kind && m->chat[i]->state == WS_OPEN && !team.closing ? m->chat[i] : NULL;
}

void team_start(int entry)
{
	struct wentry *e = card(entry, WE_PLAN);
	const struct wj *w = wj_get(e ? e->data : NULL, "workers");
	if (!w) return;
	settle(manager(), e, WS_YES);
	struct wbuf names = { 0 };
	for (const struct wj *i = w->child; i; i = i->next) {
		if (find(wj_str(i, "name"))) continue;
		struct wclaude *c = add_claude(wj_str(i, "name"));
		set(&c->task, wj_str(i, "task"));
		set(&c->brief, wj_str(i, "brief"));
		set(&c->repo, wj_str(i, "repo"));
		c->small = wj_is(i, "model", "sonnet");
		set(&c->effort, wj_str(i, "effort"));
		c->edits = wj_true(i, "edits");
		c->state = WM_QUEUED;
		free(c->dir);
		c->dir = join("%s/%s/%s", work_dir, team.job->id, c->name);
		if (c->edits) { free(c->branch); c->branch = join("workshop/%s/%s", team.job->id, c->name); }
		wb_f(&names, "%s%s", names.n ? ", " : "", c->name);
	}
	hold(manager(), 0, "[Workshop] The user pressed Start. These workers started: %s.", names.p ? names.p : "none");
	wb_free(&names);
	keep();
	start_next();
}

void team_drop_plan(int entry)
{
	struct wentry *e = card(entry, WE_PLAN);
	if (e) settle(manager(), e, WS_NO);
}

void team_answer(int entry, int option)
{
	struct wentry *e = card(entry, WE_ASK);
	const struct wj *o = wj_get(e ? e->data : NULL, "options");
	int i = 0;
	for (o = o ? o->child : NULL; o && i < option; o = o->next) i++;
	if (!o) return;
	settle(manager(), e, option + 1);
	char *t = join("[Workshop] The user's answer to \"%s\": %s", e->text, o->str);
	tell(manager(), t);
	free(t);
}

void team_permit(int entry, int yes)
{
	struct wentry *e = card(entry, WE_PERMIT);
	if (!e) return;
	settle(manager(), e, yes ? WS_YES : WS_NO);
	for (struct ask **p = &asks; *p; p = &(*p)->next) {
		struct ask *a = *p;
		if (a->card != e) continue;
		struct wbuf b = { 0 };
		if (yes) wb_f(&b, "{\"behavior\":\"allow\",\"updatedInput\":%j}", wj_get(e->data, "input"));
		else wb_f(&b, "{\"behavior\":\"deny\",\"message\":\"The user said no to this. Do not try it another way.\"}");
		if (!b.bad) tool_answer(a->k, a->id, b.p, 0);
		wb_free(&b);
		*p = a->next;
		free(a->id);
		free(a);
		return;
	}
}

void team_interrupt(void)
{
	struct wclaude *m = manager();
	if (!m->busy || !m->pid || m->ending) return;
	static int n;
	m->interrupted = 1;
	m->unread = 0;
	wb_free(&m->sent);
	wb_f(&m->inq, "{\"type\":\"control_request\",\"request_id\":\"stop-%d\",\"request\":{\"subtype\":\"interrupt\"}}\n", ++n);
	write_in(m);
}

void team_go_on(void)
{
	if (team.closing) return;
	team.usage.full = 0;
	team.go_on_at = 0;
	struct itimerspec off = { 0 };
	timerfd_settime(late_timer, 0, &off, NULL);
	for (int i = team.job->n - 1; i >= 0; i--) carry_on(team.job->who[i]);
	for (int i = 0; i < team.job->n; i++) flush_held(team.job->who[i]);
	start_next();
	keep();
}

/* Has the cache forgotten this long conversation, so that the next step pays for all of it? */
static int costly(const struct wclaude *c) { return c->begun && c->tokens >= LONG_ONE && (long long)time(NULL) - c->used_at > CACHE_S; }
long team_long(void)
{
	long most = 0;
	int cut = team_cut();
	for (int i = 0; i < team.job->n; i++) {
		const struct wclaude *c = team.job->who[i];
		if ((cut ? c->cut : !i && !c->busy) && costly(c) && c->tokens > most) most = c->tokens;
	}
	return most;
}
void team_shorten(void)
{
	if (team.closing) return;
	if (!team_cut()) { set(&manager()->command, "/compact"); flush_held(manager()); return; }
	team.usage.full = 0;
	for (int i = team.job->n - 1; i >= 0; i--) {
		struct wclaude *c = team.job->who[i];
		if (!c->cut || !costly(c) || c->state == WM_QUEUED) continue;
		c->cut = c->crashes = 0;
		set(&c->command, "/compact");
		hold(c, 1, CARRY_ON);
	}
	team_go_on();
}

void team_go_on_later(void)
{
	if (!team.usage.full_until) return;
	team.go_on_at = team.usage.full_until + 30;
	struct itimerspec s = { .it_value = { team.go_on_at, 0 } };
	timerfd_settime(late_timer, TFD_TIMER_ABSTIME, &s, NULL);
	show();
}

int team_busy(void)
{
	int n = 0;
	for (int i = 0; i < team.job->n; i++) { const struct wclaude *c = team.job->who[i]; n += !c->cut && (c->busy || c->prep || c->tasks || c->state == WM_QUEUED); }
	return n;
}
int team_cut(void) { int n = 0; for (int i = 0; i < team.job->n; i++) n += team.job->who[i]->cut; return n; }
int team_waits(void)
{
	int n = 0;
	const struct wclaude *m = manager();
	for (int i = 0; i < m->nchat; i++) n += m->chat[i]->state == WS_OPEN && (m->chat[i]->kind == WE_PLAN || m->chat[i]->kind == WE_ASK || m->chat[i]->kind == WE_PERMIT);
	return n;
}

/* ---- opening and closing ---- */

static void open_job(const char *id)
{
	free_job();
	load(id);
	/* Whoever was in the middle of something goes on (the user's choice, 2026-12-28), unless the plan is used up. After a long pause a
	   long conversation costs as much as all of it did: then nobody goes on before the user says so (team_long). */
	int wait = 0;
	#define WANTS(c) ((c)->cut || ((c)->held_wake && (c)->held.n))
	for (int i = 0; i < team.job->n; i++) wait |= WANTS(team.job->who[i]) && costly(team.job->who[i]);
	for (int i = 0; wait && i < team.job->n; i++) if (WANTS(team.job->who[i])) team.job->who[i]->cut = 1;
	if (!team.usage.full && !wait) { for (int i = 0; i < team.job->n; i++) carry_on(team.job->who[i]); for (int i = 0; i < team.job->n; i++) flush_held(team.job->who[i]); start_next(); }
	show();
}

/* ---- deleting a job ---- */

static struct wj *read_job(const char *id)
{
	size_t n = 0;
	if (!id[0] || id[0] == '.' || strchr(id, '/')) return NULL;
	char *p = join("%s/jobs/%s/job.json", home_dir, id), *t = read_file(p, &n);
	struct wj *j = t ? wj_parse(t, n) : NULL;
	free(p); free(t);
	return j;
}
/* A worker's folder as job.json has it, if it is there and where we make them; free it. */
static char *copy_of(const char *id, const struct wj *w)
{
	char *in = join("%s/%s/", work_dir, id);
	const char *d = wj_str(w, "dir");
	int ok = wj_str(w, "name")[0] && !strncmp(d, in, strlen(in)) && d[strlen(in)] && !strstr(d, "/..") && !access(d, F_OK);
	free(in);
	return ok ? copy(d) : NULL;
}
static int is_empty(const char *dir)
{
	int n = 0;
	DIR *d = opendir(dir);
	for (struct dirent *e; d && (e = readdir(d)); ) n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
	if (d) closedir(d);
	return d && !n;
}

int team_stays(const char *id, char **folder)
{
	int n = 0;
	if (dirty && !strcmp(id, team.job->id)) save();
	struct wj *j = read_job(id);
	const struct wj *w = wj_get(j, "who");
	for (w = w ? w->child : NULL; w; w = w->next) {
		char *d = copy_of(id, w), *no = d && wj_str(w, "repo")[0] ? must_stay(wj_str(w, "repo"), d, wj_str(w, "branch")) : NULL;
		n += no || (d && !wj_str(w, "repo")[0] && !is_empty(d));
		free(d); free(no);
	}
	wj_free(j);
	*folder = join("%s/%s", work_dir, id);
	return n;
}

static int away(const char *p, const struct stat *s, int kind, struct FTW *f) { (void)s; (void)kind; (void)f; return remove(p) && errno != ENOENT ? -1 : 0; }
static void remove_tree(const char *p)
{
	struct stat s;
	if (!lstat(p, &s) && nftw(p, away, 16, FTW_PHYS | FTW_DEPTH)) fprintf(stderr, "workshop: cannot delete %s: %s\n", p, strerror(errno));
}
/* Claude Code's own files about one conversation, all of them named after its number. */
static void remove_session(const char *base, const char *id)
{
	static const char *const more[] = { "file-history", "session-env", "tasks" };
	if (strlen(id) != 36 || strspn(id, "0123456789abcdef-") != 36) return;
	char *all = join("%s/projects", base), *p;
	DIR *d = opendir(all);
	for (struct dirent *e; d && (e = readdir(d)); ) {
		if (e->d_name[0] == '.') continue;
		p = join("%s/%s/%s.jsonl", all, e->d_name, id);
		unlink(p);
		p[strlen(p) - 6] = 0;
		remove_tree(p);
		free(p);
	}
	if (d) closedir(d);
	free(all);
	for (size_t i = 0; i < sizeof more / sizeof *more; i++) { p = join("%s/%s/%s", base, more[i], id); remove_tree(p); free(p); }
}

static void remove_job(const char *id)
{
	struct wj *j = read_job(id);
	if (!j) return;
	const char *set_by = getenv("CLAUDECODE") ? NULL : getenv("CLAUDE_CONFIG_DIR");      /* (as make_env hands it on) */
	char *base = set_by && set_by[0] == '/' ? copy(set_by) : join("%s/.claude", getenv("HOME")), *p;
	const struct wj *w = wj_get(j, "who");
	for (w = w ? w->child : NULL; w; w = w->next) {
		const char *repo = wj_str(w, "repo"), *branch = wj_str(w, "branch");
		char *d = copy_of(id, w), *no = d && repo[0] ? must_stay(repo, d, branch) : NULL, *talks = copy(wj_str(w, "earlier"));
		if (d && repo[0] && !no) no = take_away(repo, d, branch);
		if (d && !repo[0]) rmdir(d);                             /* (only an empty one goes) */
		remove_session(base, wj_str(w, "session"));
		for (char *t = strtok(talks, " "); t; t = strtok(NULL, " ")) remove_session(base, t);
		free(d); free(no); free(talks);
	}
	wj_free(j);
	p = join("%s/%s", work_dir, id); rmdir(p); free(p);
	p = join("%s/jobs/%s", home_dir, id); remove_tree(p); free(p);
	free(base);
}
void team_delete(const char *id)
{
	if (team.closing) return;
	if (strcmp(id, team.job->id)) { remove_job(id); show(); return; }
	set(&gone, id);
	set(&after, "");
	close_all();
}

static void all_gone(void)
{
	for (int i = 0; i < team.job->n; i++) if (team.job->who[i]->pid || team.job->who[i]->prep) return;
	save();
	if (gone) {
		while (conns) drop_conn(conns);                          /* (what that writes into the chat has to come before) */
		remove_job(gone);
		free(gone);
		gone = NULL;
	}
	dirty = 0;
	show();
	if (!after) { team.closing = 2; return; }
	char *id = after;
	after = NULL;
	team.closing = 0;
	while (conns) drop_conn(conns);
	open_job(id[0] ? id : NULL);
	free(id);
}

static void close_all(void)
{
	team.closing = 1;
	for (int i = 0; i < team.job->n; i++) end(team.job->who[i]);
	all_gone();
	show();
}
void team_close(void) { if (!team.closing) { free(after); after = NULL; close_all(); } else if (after) { free(after); after = NULL; } }
void team_new_job(void) { if (!team.closing) { set(&after, ""); close_all(); } }
int team_switch(const char *id)
{
	if (team.closing || !strcmp(id, team.job->id)) return -1;
	set(&after, id);
	close_all();
	return 0;
}

static int newer(const void *a, const void *b) { return strcmp(((const struct wpast *)b)->id, ((const struct wpast *)a)->id); }
int team_past(struct wpast **list)
{
	int n = 0, cap = 0;
	char *p = join("%s/jobs", home_dir);
	DIR *d = opendir(p);
	*list = NULL;
	for (struct dirent *e; d && (e = readdir(d)); ) {
		if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof (*list)->id) continue;
		size_t l = 0;
		char *f = join("%s/%s/job.json", p, e->d_name), *t = read_file(f, &l);
		struct wj *j = t ? wj_parse(t, l) : NULL;
		if (j) {
			*list = must(vk_grow(*list, &cap, n + 1, sizeof **list));
			strcpy((*list)[n].id, e->d_name);
			(*list)[n++].title = copy(wj_str(j, "title"));
		}
		wj_free(j);
		free(f); free(t);
	}
	if (d) closedir(d);
	free(p);
	if (n) qsort(*list, (size_t)n, sizeof **list, newer);
	return n;
}
void team_past_free(struct wpast *l, int n) { for (int i = 0; i < n; i++) free(l[i].title); free(l); }

const char *team_tool_words(const struct wentry *e, char *buf, size_t n)
{
	static const char *const one[] = { "read %d file", "ran %d command", "changed %d file", "looked on the web %d time", "%d other step" };
	size_t at = 0;
	buf[0] = 0;
	for (int k = 0; k < WD_KINDS && at < n; k++) {
		if (!e->did[k]) continue;
		if (at) at += (size_t)snprintf(buf + at, n - at, " \xc2\xb7 ");
		if (at < n) at += (size_t)snprintf(buf + at, n - at, one[k], e->did[k]);
		if (at < n && e->did[k] != 1) at += (size_t)snprintf(buf + at, n - at, "s");
	}
	if (buf[0] >= 'a' && buf[0] <= 'z') buf[0] -= 32;
	return buf;
}

void team_look(void)
{
	if (!access(claude, X_OK)) { team.no_claude = 0; return; }
	team.no_claude = access("/usr/bin/claude", X_OK) != 0;
	if (!team.no_claude) set(&claude, "/usr/bin/claude");
}

int team_open(const char *self)
{
	const char *h = getenv("WORKSHOP_HOME"), *w = getenv("WORKSHOP_WORK"), *c = getenv("WORKSHOP_CLAUDE"), *user = getenv("HOME");
	if (!user || user[0] != '/') { fprintf(stderr, "workshop: HOME is not set\n"); return -1; }
	home_dir = h ? copy(h) : join("%s/.apps/workshop", user);
	work_dir = w ? copy(w) : join("%s/vwork/workshop", user);
	me = copy(self);
	make_dirs(home_dir);
	char *p = join("%s/lock", home_dir);
	lock_fd = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	free(p);
	if (lock_fd < 0) { fprintf(stderr, "workshop: cannot write in %s: %s\n", home_dir, strerror(errno)); return -1; }
	if (flock(lock_fd, LOCK_EX | LOCK_NB)) { fprintf(stderr, "workshop: it is open already\n"); return -1; }
	claude = c ? copy(c) : join("%s/.local/bin/claude", user);
	team_look();

	team.fd = epoll_create1(EPOLL_CLOEXEC);
	kill_timer = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
	late_timer = timerfd_create(CLOCK_REALTIME, TFD_NONBLOCK | TFD_CLOEXEC);
	listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	sock_path = join("%s/tools.sock", home_dir);
	if (strlen(sock_path) >= sizeof a.sun_path) { fprintf(stderr, "workshop: the path %s is too long\n", sock_path); return -1; }
	strcpy(a.sun_path, sock_path);
	unlink(sock_path);
	mode_t old = umask(0177);
	int bad = bind(listen_fd, (struct sockaddr *)&a, sizeof a);
	umask(old);
	if (bad || listen(listen_fd, 64)) { fprintf(stderr, "workshop: cannot listen on %s: %s\n", sock_path, strerror(errno)); return -1; }
	watch(listen_fd, K_LISTEN, NULL, EPOLLIN);
	watch(kill_timer, K_KILL, NULL, EPOLLIN);
	watch(late_timer, K_LATE, NULL, EPOLLIN);
	if ((wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) >= 0) watch(wake_fd, K_WAKE, NULL, EPOLLIN);

	take_commands(NULL);
	struct wpast *l;
	int n = team_past(&l);
	open_job(n ? l[0].id : NULL);
	team_past_free(l, n);
	return 0;
}

void team_poll(void)
{
	struct epoll_event e;
	polling = 1;
	/* One at a time: what one does may close what another is about. */
	for (int i = 0; i < 64 && epoll_wait(team.fd, &e, 1, 0) > 0; i++) {
		void *p = (void *)(uintptr_t)(e.data.u64 & 0xffffffffffffffull);
		struct wclaude *c = p;
		struct conn *k = p;
		uint64_t x;
		int status = 0;
		switch (e.data.u64 >> 56) {
		case K_OUT: if (!read_out(c)) close_fd(&c->out); break;
		case K_IN: if (e.events & (EPOLLERR | EPOLLHUP)) close_fd(&c->in); else write_in(c); break;
		case K_PID: if (c->pid && waitpid(c->pid, &status, WNOHANG) == c->pid) ended(c, status); break;
		case K_PREP: if (c->prep && waitpid(c->prep, &status, WNOHANG) == c->prep) prepared(c, status); break;
		case K_LISTEN: new_conn(); break;
		case K_CONN: if (e.events & EPOLLOUT) write_conn(k); if (e.events & (EPOLLIN | EPOLLHUP | EPOLLERR)) read_conn(k); break;
		case K_KILL: on_kill_timer(); break;
		case K_WAKE: if (read(wake_fd, &x, sizeof x) < 0) { } break;
		case K_LATE: if (read(late_timer, &x, sizeof x) > 0 && team.go_on_at) team_go_on(); break;
		}
	}
	if (dirty) { save(); dirty = 0; }
	polling = 0;
	if (shown) { shown = 0; if (team.changed) team.changed(); }
}

void team_free(void)
{
	while (conns) drop_conn(conns);
	free_job();
	forget_commands();
	if (sock_path) unlink(sock_path);
	close_fd(&listen_fd); close_fd(&kill_timer); close_fd(&late_timer); close_fd(&wake_fd); close_fd(&team.fd); close_fd(&lock_fd);
	free(home_dir); free(work_dir); free(claude); free(me); free(sock_path); free(after); free(gone);
	home_dir = work_dir = claude = me = sock_path = after = gone = NULL;
}
