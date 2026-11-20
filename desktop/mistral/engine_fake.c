/* A stand-in for the WebKit engine, for the tests in the workspace only (WebKit cannot be built there; not installed).
   A "page" is one flat colour made from its address; what the page is told (loads, the pointer, keys) is written to
   stderr, so a test can see that mistral.c passes the right things on. Uses the real page surface (pagesurf.c). */
#include "engine.h"
#include "pagesurf.h"
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct engine {
	struct pagesurf *ps;
	const struct engine_events *ev;
	void *ud;
	char *hist[32];
	int nhist, cur;                              /* cur: index of the page shown, -1 none */
	int w, h, scale;
	struct wl_buffer *buf;
	int focus;
};
static struct vwin *win;
static gboolean glib_timer(gpointer ud) { (void)ud; static int n; if (++n <= 3) fprintf(stderr, "fake: glib timer ran\n"); return G_SOURCE_CONTINUE; }
static int g_scale = 1, inited;

int engine_init(struct vwin *w, const char *data_dir)
{
	win = w;
	fprintf(stderr, "fake: init data=%s\n", data_dir);
	if (ps_init(w)) return -1;
	int n; ps_formats(&n);
	fprintf(stderr, "fake: %d gpu formats, device %lu\n", n, (unsigned long)ps_device());
	inited = 1;
	g_timeout_add(400, glib_timer, NULL);       /* (the tests check that GLib's ordinary sources run, as WebKit's must) */
	return 0;
}
void engine_exit(void) { if (inited) ps_exit(); inited = 0; }

static void paint(struct engine *e)
{
	if (e->w <= 0 || e->h <= 0) return;
	uint32_t col = 0xff202020;
	if (e->cur >= 0) {
		uint32_t hsh = 2166136261u;
		for (const char *p = e->hist[e->cur]; *p; p++) hsh = (hsh ^ (unsigned char)*p) * 16777619u;
		col = 0xff000000u | (hsh & 0xffffff) | 0x404040;
	}
	uint32_t *px = malloc((size_t)e->w * (size_t)e->h * 4);
	if (!px) return;
	for (size_t i = 0; i < (size_t)e->w * (size_t)e->h; i++) px[i] = col;
	struct wl_buffer *old = e->buf;
	e->buf = ps_buffer_shm(px, e->w, e->h, e->w * 4, NULL, NULL);
	free(px);
	if (e->buf) ps_present(e->ps, e->buf, NULL, 0);
	ps_buffer_free(old);
}

struct engine *engine_new(const struct engine_events *ev, void *ud, struct engine *related)
{
	if (related) fprintf(stderr, "fake: new page opened by another\n");
	struct engine *e = calloc(1, sizeof *e);
	e->ev = ev; e->ud = ud; e->cur = -1; e->scale = g_scale;
	e->ps = ps_new(NULL, NULL);
	return e;
}
void engine_free(struct engine *e)
{
	if (!e) return;
	fprintf(stderr, "fake: page closed %s\n", e->cur >= 0 ? e->hist[e->cur] : "(empty)");
	ps_buffer_free(e->buf);
	ps_free(e->ps);
	for (int i = 0; i < e->nhist; i++) free(e->hist[i]);
	free(e);
}
void engine_place(struct engine *e, int x, int y, int w, int h)
{
	if (!e) return;
	fprintf(stderr, "fake: place %d %d %d %d scale %d\n", x, y, w, h, g_scale);
	ps_place(e->ps, x, y, w, h, g_scale);
	if (w != e->w || h != e->h) { e->w = w; e->h = h; paint(e); }
}
void engine_show(struct engine *e, int on)
{
	if (!e) return;
	if (on) fprintf(stderr, "fake: show %s\n", e->cur >= 0 ? e->hist[e->cur] : "(empty)");
	ps_show(e->ps, on);
	if (on) paint(e);
}
void engine_load(struct engine *e, const char *uri)
{
	if (!e) return;
	/* A page that opens another (as a link to a new window does): https://fake.open/ADDRESS (it opens https://ADDRESS);
	   one that closes itself: https://fake.close. (Typed into the bar as fake.open/two.org and fake.close.) */
	if (!strncmp(uri, "https://fake.open/", 18)) {
		struct engine *n = e->ev->open ? e->ev->open(e->ud) : NULL;
		fprintf(stderr, "fake: page asks for a new page: %s\n", n ? "given" : "refused, loads here");
		char *u = g_strconcat("https://", uri + 18, NULL);
		engine_load(n ? n : e, u);
		g_free(u);
		return;
	}
	if (!strcmp(uri, "https://fake.close")) { fprintf(stderr, "fake: page closes itself\n"); if (e->ev->closed) e->ev->closed(e->ud); return; }
	fprintf(stderr, "fake: load %s\n", uri);
	for (int i = e->cur + 1; i < e->nhist; i++) free(e->hist[i]);
	if (e->cur + 1 >= 32) { free(e->hist[0]); memmove(e->hist, e->hist + 1, 31 * sizeof e->hist[0]); e->cur--; }
	e->hist[++e->cur] = strdup(uri);
	e->nhist = e->cur + 1;
	paint(e);
	e->ev->changed(e->ud);
}
void engine_back(struct engine *e) { if (e && e->cur > 0) { e->cur--; fprintf(stderr, "fake: back\n"); paint(e); e->ev->changed(e->ud); } }
void engine_forward(struct engine *e) { if (e && e->cur + 1 < e->nhist) { e->cur++; fprintf(stderr, "fake: forward\n"); paint(e); e->ev->changed(e->ud); } }
void engine_reload(struct engine *e) { if (e) fprintf(stderr, "fake: reload\n"); }
void engine_stop(struct engine *e) { if (e) fprintf(stderr, "fake: stop\n"); }
const char *engine_uri(struct engine *e) { return e && e->cur >= 0 ? e->hist[e->cur] : ""; }
const char *engine_title(struct engine *e)
{
	static char t[300];
	if (!e || e->cur < 0) return "";
	snprintf(t, sizeof t, "Fake: %.280s", e->hist[e->cur]);
	return t;
}
int engine_progress(struct engine *e) { (void)e; return 100; }
int engine_loading(struct engine *e) { (void)e; return 0; }
int engine_can_back(struct engine *e) { return e && e->cur > 0; }
int engine_can_forward(struct engine *e) { return e && e->cur + 1 < e->nhist; }

void engine_pointer(struct engine *e, int what, int x, int y, int button)
{
	if (!e) return;
	static const char *names[] = { "move", "down", "up", "leave" };
	if (what != VW_PTR_MOVE) fprintf(stderr, "fake: pointer %s %d %d button %d\n", names[what], x, y, button);
}
void engine_scroll(struct engine *e, int x, int y, int dx, int dy) { if (e) fprintf(stderr, "fake: scroll %d %d by %d %d\n", x, y, dx, dy); }
void engine_key(struct engine *e, unsigned code, int pressed) { if (e) fprintf(stderr, "fake: key %u %s\n", code, pressed ? "down" : "up"); }
void engine_focus(struct engine *e, int has) { if (e && e->focus != has) { e->focus = has; fprintf(stderr, "fake: focus %d\n", has); } }
void engine_window_active(int active) { fprintf(stderr, "fake: active %d\n", active); }
void engine_scale(int scale) { g_scale = scale; }
void engine_report(void) { fprintf(stderr, "fake: report\n"); }
void engine_keymap(int fd, uint32_t size) { fprintf(stderr, "fake: keymap %u bytes\n", size); close(fd); }
void engine_mods(uint32_t d, uint32_t la, uint32_t lo, uint32_t g) { (void)d; (void)la; (void)lo; (void)g; }
void engine_selection(int has_text, int ours) { fprintf(stderr, "fake: selection text=%d ours=%d\n", has_text, ours); }
