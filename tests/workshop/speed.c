/* Workshop's window with a clock in it, for speed.sh: how long each drawing takes, and how long the window is away when one of the
 * Claudes said something. One line for each to the file TIMES: "draw MS-SINCE-START MICROSECONDS" or "team ...". */
#define main app_main
#include "../../desktop/vapps/workshop.c"
#undef main

static FILE *times;
static long long first;
static long long us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000LL + t.tv_nsec / 1000; }
static void took(const char *what, long long from) { long long t = us(); fprintf(times, "%s %lld %lld\n", what, (from - first) / 1000, t - from); }
static void timed_draw(struct vwin *v, struct vk_canvas *c) { long long t = us(); draw(v, c); took("draw", t); }
static void timed_team(struct vwin *w, int fd, void *ud) { long long t = us(); on_team(w, fd, ud); took("team", t); }

int main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "mcp")) return workshop_mcp(argv[2], argv[3]);
	char self[4096];
	ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
	if (n <= 0 || !(times = fopen(getenv("TIMES"), "w"))) return 1;
	self[n] = 0;
	signal(SIGPIPE, SIG_IGN);
	first = us();
	if (team_open(self)) return 1;
	took("open", first);
	struct vwin_ops o = ops;
	o.draw = timed_draw;
	if (!(win = vwin_create("Workshop", "workshop", LOOK_WIDTH(720), 720, 620, 440, &o, NULL))) return 1;
	vui_init(&ui, win);
	vwin_page(win);
	team.changed = changed;
	team.forget = forget;
	vwin_watch_fd(win, team.fd, timed_team, NULL);
	changed();
	vwin_run(win);
	vwin_destroy(win);
	fclose(times);
	team_free();
	return 0;
}
