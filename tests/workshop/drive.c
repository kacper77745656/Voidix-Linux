/* Runs Workshop's team (desktop/vapps/workshop_team.c) without a window, for team.sh. Each argument is a step:
 *   say:TEXT  to:NAME:TEXT  start  no-plan  answer:N  yes  no  stop  go  later  close  new  open:N  sleep:MS  show  die  kill:NAME
 *   shorten  commands  delete:N  stays:N (how many folders deleting it leaves)  age:SECONDS (the last steps were so long ago)
 *   until:TEXT   waits (10 s at most, or WAIT seconds) until the picture of the team has TEXT in it; not:TEXT fails if it has
 * The picture: a line for each Claude, "NAME state percent now", and one for each entry of its chat, "NAME> kind/state text". */
#define _GNU_SOURCE
#include "workshop.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static long long now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000LL + t.tv_nsec / 1000000; }

static char *look(void)
{
	static const char *const state[] = { "queued", "working", "waiting", "done", "problem", "stopped", "removed" };
	static const char *const kind[] = { "user", "claude", "manager", "note", "tools", "plan", "ask", "permit", "trouble" };
	struct wbuf b = { 0 };
	char t[400];
	wb_f(&b, "long %l commands %d", (long long)team_long(), team.ncommands);
	for (int i = 0; i < team.ncommands; i++) wb_f(&b, " %s%s", team.commands[i].name, team.commands[i].own ? "*" : "");
	wb_f(&b, "\njob %s: busy %d cut %d waits %d full %d five %d week %d closing %d\n", team.job->title, team_busy(), team_cut(), team_waits(), team.usage.full, team.usage.five, team.usage.week, team.closing);
	for (int i = 0; i < team.job->n; i++) {
		const struct wclaude *c = team.job->who[i];
		const char *n = i ? c->name : "manager";
		wb_f(&b, "%s %s%s %d%s%s %s pid %s\n", n, state[c->state], c->cut ? " cut" : "", c->percent, "%", c->busy ? " busy" : "", c->now, c->pid ? "yes" : "no");
		for (int k = 0; k < c->nchat; k++) {
			const struct wentry *e = c->chat[k];
			wb_f(&b, "%s> %s/%d %s%s%s\n", n, kind[e->kind], e->state, e->who[0] ? e->who : "", e->who[0] ? " " : "", e->kind == WE_TOOLS ? team_tool_words(e, t, sizeof t) : e->text);
		}
	}
	return b.p;
}

static void go(int ms)
{
	struct pollfd p = { team.fd, POLLIN, 0 };
	poll(&p, 1, ms);
	team_poll();
}
static int last(int kind)
{
	const struct wclaude *m = team.job->who[0];
	for (int i = m->nchat - 1; i >= 0; i--) if (m->chat[i]->kind == kind && m->chat[i]->state == WS_OPEN) return i;
	return -1;
}

int main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "mcp")) return workshop_mcp(argv[2], argv[3]);
	char self[4096];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	self[n > 0 ? n : 0] = 0;
	signal(SIGPIPE, SIG_IGN);
	if (team_open(self)) return 2;
	for (int i = 1; i < argc; i++) {
		char *a = argv[i], *v = strchr(a, ':');
		size_t l = v ? (size_t)(v - a) : strlen(a);
		v = v ? v + 1 : a + l;
		#define IS(s) (l == strlen(s) && !strncmp(a, s, l))
		if (IS("say")) team_say(team.job->who[0], v, NULL, 0);
		else if (IS("picture")) team_say(team.job->who[0], v, &(struct wpicture){ (unsigned char *)"abcde", 5 }, 1);
		else if (IS("to")) {
			char *t = strchr(v, ':');
			for (int k = 1; k < team.job->n; k++) if (!strncmp(team.job->who[k]->name, v, (size_t)(t - v)) && !team.job->who[k]->name[t - v]) team_say(team.job->who[k], t + 1, NULL, 0);
		} else if (IS("start")) team_start(last(WE_PLAN));
		else if (IS("no-plan")) team_drop_plan(last(WE_PLAN));
		else if (IS("answer")) team_answer(last(WE_ASK), atoi(v));
		else if (IS("yes") || IS("no")) team_permit(last(WE_PERMIT), IS("yes"));
		else if (IS("stop")) team_interrupt();
		else if (IS("go")) team_go_on();
		else if (IS("later")) team_go_on_later();
		else if (IS("shorten")) team_shorten();
		else if (IS("commands")) team_ask_commands();
		else if (IS("age")) { for (int k = 0; k < team.job->n; k++) team.job->who[k]->used_at -= atoi(v); }
		else if (IS("delete")) { struct wpast *p; int c = team_past(&p); if (atoi(v) < c) team_delete(p[atoi(v)].id); team_past_free(p, c); }
		else if (IS("stays")) {
			struct wpast *p;
			char *f = NULL;
			int c = team_past(&p), k = atoi(v) < c ? team_stays(p[atoi(v)].id, &f) : -1;
			printf("stays %d %s\n", k, f ? f : "");
			free(f); team_past_free(p, c);
		}
		else if (IS("new")) team_new_job();
		else if (IS("open")) { struct wpast *p; int c = team_past(&p); if (atoi(v) < c) team_switch(p[atoi(v)].id); team_past_free(p, c); }
		else if (IS("close")) { team_close(); for (long long t = now(); team.closing != 2 && now() - t < 12000; ) go(100); }
		else if (IS("sleep")) { for (long long t = now(); now() - t < atoi(v); ) go(20); }
		else if (IS("die")) kill(getpid(), SIGKILL);
		else if (IS("show")) { char *s = look(); fputs(s, stdout); free(s); }
		else if (IS("kill")) { for (int k = 0; k < team.job->n; k++) if (!strcmp(team.job->who[k]->name, v)) kill(team.job->who[k]->pid, SIGKILL); }
		else if (IS("until") || IS("not")) {
			long long t = now();
			for (;;) {
				char *s = look();
				int has = strstr(s, v) != NULL;
				if (has == IS("until")) { free(s); break; }
				if (IS("not") || now() - t > (getenv("WAIT") ? atoi(getenv("WAIT")) * 1000 : 10000)) { printf("at \"%s\":\n%s", a, s); free(s); team_close(); for (int k = 0; k < 40 && team.closing != 2; k++) go(100); return 1; }
				free(s);
				go(50);
			}
		} else { printf("no such step: %s\n", a); return 2; }
	}
	if (team.closing != 2) { team_close(); for (long long t = now(); team.closing != 2 && now() - t < 12000; ) go(100); }
	int left = team.closing != 2;
	team_free();
	if (left) printf("somebody is still running\n");
	return left;
}
