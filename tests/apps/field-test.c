/* Text fields (field in desktop/vapps/vui.c), drawn into memory without a window:
     1  a field without the keys shows its (long) text from the start, whatever is typed into another one
     2  nothing of a long text or of its selection is drawn outside the field, and the end being typed is shown
   (2026-12-22: a long name in one field moved the long texts in the others.)
   Build and run: tests/apps/field-test.sh */
#include "vui.h"
#include "vk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* what vui.c asks of the window */
static struct look look;
const struct look *vwin_look(struct vwin *w) { (void)w; return &look; }
long long vwin_now_ms(void) { return 100000; }
char *vwin_clip_get(struct vwin *w) { (void)w; return NULL; }
void vwin_clip_set(struct vwin *w, const char *s) { (void)w; (void)s; }
void vwin_dot_do(struct vwin *w, int dot) { (void)w; (void)dot; }
void vwin_dots_draw(struct vwin *w, struct vk_canvas *c, int y, int h, int hover, int down) { (void)w; (void)c; (void)y; (void)h; (void)hover; (void)down; }
void vwin_move(struct vwin *w) { (void)w; }
void vwin_next_frame(struct vwin *w) { (void)w; }
void vwin_redraw(struct vwin *w) { (void)w; }
void vwin_redraw_rows(struct vwin *w, int a, int b) { (void)w; (void)a; (void)b; }
void vwin_redraw_rows_at(struct vwin *w, long long ms, int a, int b) { (void)w; (void)ms; (void)a; (void)b; }
void vwin_toggle_maximize(struct vwin *w) { (void)w; }
void vwin_wake_sooner(struct vwin *w, long long ms) { (void)w; (void)ms; }

enum { W = 640, H = 200 };
static struct vwin win;
static struct vui ui;
static const struct vui_rect A = { 200, 20, 180, 34 }, B = { 200, 100, 180, 34 };
static char a[400], b[64] = "Stonebridge on the Long River of the Far North";

/* One picture with both fields. The keys go to `focus` (0: A, 1: B, -1: none), its caret and the other end of its selection. */
static uint32_t *draw(int focus, int cursor, int anchor)
{
	uint32_t *pix = calloc((size_t)W * H, 4);
	struct vk_canvas c = { .w = W, .h = H, .pix = pix };
	vk_fill(&c, C_BG);
	ui.focus = focus; ui.cursor = cursor; ui.anchor = anchor; ui.caret_still = 1;
	vui_begin(&ui, &c);
	vui_field(&ui, A, a, sizeof a, 0, "Name");
	vui_field(&ui, B, b, sizeof b, 0, "Place");
	vui_end(&ui);
	return pix;
}

/* How many pixels differ inside r (in = 1) or outside both fields (in = 0). */
static int differ(const uint32_t *p, const uint32_t *q, struct vui_rect r, int in)
{
	int n = 0;
	for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
		int ina = x >= A.x && x < A.x + A.w && y >= A.y && y < A.y + A.h, inb = x >= B.x && x < B.x + B.w && y >= B.y && y < B.y + B.h;
		int inr = x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
		if (in ? inr : !ina && !inb) n += p[y * W + x] != q[y * W + x];
	}
	return n;
}

static int bad;
static void check(int ok, const char *what, int n) { printf("%s  %s%s", ok ? "PASS" : "FAIL", what, ok ? "\n" : ""); if (!ok) { printf(" (%d dots differ)\n", n); bad = 1; } }

int main(int argc, char **argv)
{
	if (argc != 2) return 2;
	win.scale = 1; win.kbd = win.active = 1; win.w = W; win.h = H;
	if (!(win.font = vk_font_open(argv[1]))) { fprintf(stderr, "no fonts in %s\n", argv[1]); return 2; }
	vui_init(&ui, &win);
	ui.mx = ui.my = -1;
	for (int i = 0; i < 12; i++) strcat(a, "The Long Name of a Hero ");
	int n = (int)strlen(a), d;
	uint32_t *rest = draw(-1, 0, 0), *end = draw(0, n, n), *all = draw(0, n, 0), *back = draw(0, 0, n);
	d = differ(rest, end, B, 1);  check(!d, "a long text in one field leaves the text of another where it is", d);
	d = differ(rest, end, B, 0);  check(!d, "the end of a long text stays inside its field", d);
	d = differ(rest, all, B, 0);  check(!d, "so does a selection made towards the end", d);
	d = differ(rest, back, B, 0); check(!d, "and one made towards the start", d);
	d = differ(rest, end, A, 1);  check(d > 100, "the end being typed is shown", d);
	return bad;
}
