#include "viewer.h"
#include "vwin.h"
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { PREV, NEXT, SMALLER, LARGER, FIT, ACTUAL, BUTTONS };

struct layout {
	int top, margin;
	double scale, x, y, width, height, overflow_x, overflow_y;
};

struct viewer {
	struct view_document doc;
	char message[240];
	int fit, drag, last_x, last_y, page;
	double scale, pan_x, pan_y;
	struct layout drawn;
	int drawn_fit, drawn_page, drawn_error;
};

static double clamp(double value, double low, double high)
{
	return fmin(high, fmax(low, value));
}

static struct layout layout(const struct vwin *w, struct viewer *v)
{
	struct layout g = { .top = 42 * w->scale, .margin = 12 * w->scale };
	double aw = fmax(1, w->w - 2 * g.margin), ah = fmax(1, w->h - g.top - 2 * g.margin);
	if (!v->doc.backend) return g;
	g.scale = v->fit ? fmin(aw / v->doc.width, ah / v->doc.height) : v->scale;
	g.width = v->doc.width * g.scale;
	g.height = v->doc.height * g.scale;
	g.overflow_x = fmax(0, g.width - aw);
	g.overflow_y = fmax(0, g.height - ah);
	v->pan_x = clamp(v->pan_x, 0, g.overflow_x);
	v->pan_y = clamp(v->pan_y, 0, g.overflow_y);
	g.x = round(g.margin + fmax(0, aw - g.width) / 2 - v->pan_x);
	g.y = round(g.top + g.margin + fmax(0, ah - g.height) / 2 - v->pan_y);
	return g;
}

static const struct { const char *label; int x, width; } buttons[BUTTONS] = {
	[PREV] = { "Prev", 8, 52 }, [NEXT] = { "Next", 64, 52 },
	[SMALLER] = { "−", 128, 32 }, [LARGER] = { "+", 164, 32 },
	[FIT] = { "Fit", 200, 40 }, [ACTUAL] = { "100%", 244, 52 },
};

static int enabled(const struct viewer *v, int button)
{
	if (!v->doc.backend) return 0;
	if (button == PREV) return v->page > 0;
	if (button == NEXT) return v->page + 1 < v->doc.pages;
	return 1;
}

static void text(struct vwin *w, struct vk_canvas *c, const char *s, int x, int y, int height, int maxw, uint32_t color)
{
	if (maxw > 0) vk_text(c, w->font, VK_REGULAR, 13 * w->scale, x, y, height, s, color, maxw);
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	struct viewer *v = w->user;
	struct layout g = layout(w, v);
	struct layout old = v->drawn;
	if (!w->fresh && g.top == old.top && g.x == old.x && g.y == old.y && g.scale == old.scale &&
	    v->fit == v->drawn_fit && v->page == v->drawn_page && !v->message[0] && !v->drawn_error) {
		vwin_touched(w, 0, 0);
		return;
	}
	v->drawn = g;
	v->drawn_fit = v->fit;
	v->drawn_page = v->page;
	v->drawn_error = !!v->message[0];
	int s = w->scale;
	vk_fill(c, VK_RGB(0x111317));
	if (v->doc.backend && !v->message[0]) {
		/* The window's existing pixels are the render target. The page never gets its own full-size bitmap. */
		int stride = c->stride ? c->stride : c->w;
		cairo_surface_t *surface = cairo_image_surface_create_for_data((unsigned char *)c->pix,
			CAIRO_FORMAT_RGB24, c->w, c->h, stride * 4);
		cairo_t *cr = cairo_create(surface);
		int top = vk_top(c) > g.top ? vk_top(c) : g.top;
		cairo_rectangle(cr, 0, top, c->w, vk_bottom(c) - top);
		cairo_clip(cr);
		cairo_rectangle(cr, g.x, g.y, g.width, g.height);
		cairo_clip(cr);
		cairo_translate(cr, g.x, g.y);
		view_paint(&v->doc, cr, g.scale);
		cairo_destroy(cr);
		cairo_surface_flush(surface);
		cairo_surface_destroy(surface);
	} else {
		text(w, c, v->message[0] ? v->message : viewer_empty, 24 * s, g.top + 32 * s, 28 * s,
		     w->w - 48 * s, VK_RGB(0xe2e5eb));
	}
	vk_rrect(c, 0, 0, w->w, g.top, 0, VK_RGB(0x1a1d23));
	for (int i = 0; i < BUTTONS; i++) {
		if (i <= NEXT && v->doc.pages <= 1) continue;
		int x = buttons[i].x * s, width = buttons[i].width * s;
		int on = enabled(v, i);
		uint32_t bg = i == FIT && v->fit && on ? 0x334b67 : on ? 0x2a2f38 : 0x20242c;
		vk_rrect(c, x, 7 * s, width, 28 * s, 5 * s, VK_RGB(bg));
		int tw = vk_text_width(w->font, VK_REGULAR, 13 * s, buttons[i].label);
		text(w, c, buttons[i].label, x + (width - tw) / 2, 7 * s, 28 * s, width, VK_RGB(on ? 0xf0f2f6 : 0x777e88));
	}
	if (v->doc.backend) {
		char buf[72];
		if (v->doc.pages > 1) snprintf(buf, sizeof buf, "%d / %d   %.0f%%", v->page + 1, v->doc.pages, g.scale * 100);
		else snprintf(buf, sizeof buf, "%.0f%%", g.scale * 100);
		text(w, c, buf, 310 * s, 7 * s, 28 * s, w->w - 320 * s, VK_RGB(0xbec6d3));
	}
}

static void page(struct vwin *w, int n)
{
	struct viewer *v = w->user;
	if (n < 0 || n >= v->doc.pages || n == v->page) return;
	if (view_page(&v->doc, n)) snprintf(v->message, sizeof v->message, "Cannot render page %d.", n + 1);
	else {
		v->page = n;
		v->message[0] = 0;
		v->pan_x = v->pan_y = 0;
	}
	vwin_redraw(w);
}

static void zoom(struct vwin *w, double factor, int anchor_x, int anchor_y)
{
	struct viewer *v = w->user;
	struct layout g = layout(w, v);
	if (g.scale <= 0) return;
	double next = clamp(g.scale * factor, fmin(0.025, g.scale), fmax(16, g.scale));
	v->fit = 0;
	v->scale = next;
	v->pan_x = (anchor_x - g.x) * next / g.scale - (anchor_x - g.margin);
	v->pan_y = (anchor_y - g.y) * next / g.scale - (anchor_y - g.top - g.margin);
	vwin_redraw(w);
}

static void act(struct vwin *w, int button)
{
	struct viewer *v = w->user;
	if (!enabled(v, button)) return;
	switch (button) {
	case PREV: page(w, v->page - 1); return;
	case NEXT: page(w, v->page + 1); return;
	case SMALLER: case LARGER:
		zoom(w, button == LARGER ? 1.25 : 0.8, w->w / 2, (w->h + 42 * w->scale) / 2);
		return;
	default:
		v->fit = button == FIT;
		v->scale = 1;
		v->pan_x = v->pan_y = 0;
		vwin_redraw(w);
	}
}

static void pan(struct vwin *w, int dx, int dy)
{
	struct viewer *v = w->user;
	struct layout g = layout(w, v);
	double x = clamp(v->pan_x + dx, 0, g.overflow_x), y = clamp(v->pan_y + dy, 0, g.overflow_y);
	if (v->pan_x == x && v->pan_y == y) return;
	v->pan_x = x;
	v->pan_y = y;
	vwin_redraw(w);
}

static void pointer(struct vwin *w, int state, int x, int y, int button)
{
	struct viewer *v = w->user;
	int s = w->scale;
	if (state == VW_PTR_LEAVE || (state == VW_PTR_UP && button == BTN_LEFT)) v->drag = 0;
	if (state == VW_PTR_MOVE && v->drag) {
		pan(w, v->last_x - x, v->last_y - y);
		v->last_x = x;
		v->last_y = y;
	}
	if (state != VW_PTR_DOWN || button != BTN_LEFT) return;
	if (y >= 42 * s) {
		v->drag = 1;
		v->last_x = x;
		v->last_y = y;
	} else if (y >= 7 * s && y < 35 * s) {
		for (int i = 0; i < BUTTONS; i++)
			if (x >= buttons[i].x * s && x < (buttons[i].x + buttons[i].width) * s) act(w, i);
	}
}

static void scroll(struct vwin *w, int x, int y, int dy)
{
	struct viewer *v = w->user;
	if (!dy || !v->doc.backend) return;
	struct layout g = layout(w, v);
	if (w->mods & VW_CTRL) zoom(w, dy < 0 ? 1.15 : 1 / 1.15, x, y > g.top ? y : g.top);
	else if (w->mods & VW_SHIFT) pan(w, dy, 0);
	else if (g.overflow_y > 0) pan(w, 0, dy);
	else if (w->scroll_wheel) page(w, v->page + (dy > 0 ? 1 : -1));
}

static void key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	struct viewer *v = w->user;
	int step = w->scale * 40;
	if (code == KEY_ESC || (code == KEY_W && (mods & VW_CTRL))) vwin_quit(w);
	else if (ch == '-' || code == KEY_KPMINUS) act(w, SMALLER);
	else if (ch == '+' || ch == '=' || code == KEY_KPPLUS) act(w, LARGER);
	else if (code == KEY_0) act(w, FIT);
	else if (code == KEY_1) act(w, ACTUAL);
	else if (code == KEY_PAGEUP) act(w, PREV);
	else if (code == KEY_PAGEDOWN || code == KEY_SPACE) act(w, NEXT);
	else if (code == KEY_HOME) page(w, 0);
	else if (code == KEY_END) page(w, v->doc.pages - 1);
	else if (code == KEY_UP) pan(w, 0, -step);
	else if (code == KEY_DOWN) pan(w, 0, step);
	else if (code == KEY_LEFT) pan(w, -step, 0);
	else if (code == KEY_RIGHT) pan(w, step, 0);
}

int main(int argc, char **argv)
{
	struct viewer v = { .fit = 1, .scale = 1 };
	const char *file = argc == 2 ? argv[1] : NULL;
	char title[300];
	if (file) {
		const char *base = strrchr(file, '/');
		snprintf(title, sizeof title, "%s — %s", base ? base + 1 : file, viewer_name);
		view_open(&v.doc, file, v.message, sizeof v.message);
	} else snprintf(title, sizeof title, "%s", viewer_name);
	static const struct vwin_ops ops = { .draw = draw, .pointer = pointer, .scroll = scroll, .key = key };
	struct vwin *w = vwin_create(title, viewer_id, 800, 620, 444, 270, &ops, &v);
	if (w) {
		vwin_run(w);
		vwin_destroy(w);
	}
	view_close(&v.doc);
	return w ? 0 : 1;
}
