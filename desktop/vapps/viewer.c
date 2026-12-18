#include "viewer.h"
#include "vwin.h"
#include "look.h"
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
	char name[256];
	int fit, drag, last_x, last_y, page;
	double scale, pan_x, pan_y;
	struct layout drawn;
	int drawn_fit, drawn_page, drawn_error;
	/* the window buttons at the top bar's left (the look redesign, 2026-12-15: no title strip; the bar's free part moves
	   the window, a double click there maximises it) */
	int dot_hover, dot_down, drawn_hover, drawn_down, drawn_gen, drawn_active;
	int btn_hover, btn_down, drawn_btn_hover, drawn_btn_down, press_x, press_y;   /* a bar button held (done when let go on it) and where the press was */
	long long top_click;
};

static double clamp(double value, double low, double high)
{
	return fmin(high, fmax(low, value));
}

static struct layout layout(const struct vwin *w, struct viewer *v)
{
	struct layout g = { .top = LOOK_TOP * w->scale, .margin = 12 * w->scale };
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
	[PREV] = { "Prev", 82, 52 }, [NEXT] = { "Next", 138, 52 },
	[SMALLER] = { "−", 202, 32 }, [LARGER] = { "+", 238, 32 },
	[FIT] = { "Fit", 274, 40 }, [ACTUAL] = { "100%", 318, 52 },
};

/* A button's left edge, logical: with one page there is no Prev and Next, and the rest move up to the window buttons. */
static int button_x(const struct viewer *v, int i)
{
	return buttons[i].x - (v->doc.pages <= 1 ? buttons[SMALLER].x - buttons[PREV].x : 0);
}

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

static void draw_bar(struct vwin *w, struct vk_canvas *c, struct layout g);

static void draw(struct vwin *w, struct vk_canvas *c)
{
	struct viewer *v = w->user;
	struct layout g = layout(w, v);
	struct layout old = v->drawn;
	int bar = v->btn_hover != v->drawn_btn_hover || v->btn_down != v->drawn_btn_down ||
	          v->dot_hover != v->drawn_hover || v->dot_down != v->drawn_down || w->look_gen != v->drawn_gen ||
	          w->active != v->drawn_active;
	v->drawn_btn_hover = v->btn_hover; v->drawn_btn_down = v->btn_down;
	v->drawn_hover = v->dot_hover; v->drawn_down = v->dot_down; v->drawn_gen = w->look_gen; v->drawn_active = w->active;
	if (!w->fresh && g.top == old.top && g.x == old.x && g.y == old.y && g.scale == old.scale &&
	    v->fit == v->drawn_fit && v->page == v->drawn_page && !v->message[0] && !v->drawn_error) {
		if (bar) { draw_bar(w, c, g); vwin_touched(w, 0, g.top); }        /* only the buttons changed: the bar alone */
		else vwin_touched(w, 0, 0);
		return;
	}
	v->drawn = g;
	v->drawn_fit = v->fit;
	v->drawn_page = v->page;
	v->drawn_error = !!v->message[0];
	int s = w->scale;
	vk_fill(c, VK_RGB(LOOK_BG));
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
		const char *message = v->message[0] ? v->message : viewer_empty;
		int width = vk_text_width(w->font, VK_REGULAR, 13 * s, message);
		if (width > w->w - 48 * s) width = w->w - 48 * s;
		text(w, c, message, (w->w - width) / 2, (w->h + g.top - 32 * s) / 2, 32 * s,
		     width, VK_RGB(v->message[0] ? LOOK_TEXT : LOOK_MUTED));
	}
	draw_bar(w, c, g);
}

static void draw_bar(struct vwin *w, struct vk_canvas *c, struct layout g)
{
	struct viewer *v = w->user;
	int s = w->scale;
	vk_rrect(c, 0, 0, w->w, g.top, 0, VK_RGB(LOOK_PANEL));
	vwin_dots_draw(w, c, 0, g.top, v->dot_hover, v->dot_down);
	if (!v->doc.backend) {
		vk_text(c,w->font,VK_SEMIBOLD,15*s,LOOK_DOTS_W*s,0,g.top,viewer_name,VK_RGB(LOOK_TEXT),w->w-100*s);
		return;
	}
	for (int i = 0; i < BUTTONS; i++) {
		if (i <= NEXT && v->doc.pages <= 1) continue;
		int x = button_x(v, i) * s, width = buttons[i].width * s;
		int on = enabled(v, i);
		int over = on && i == v->btn_hover;
		uint32_t bg = over && i == v->btn_down ? vwin_look(w)->accent :
		              i == FIT && v->fit && on ? LOOK_SELECTED : over ? LOOK_BORDER : LOOK_TILE;
		if (on && (over || (i == FIT && v->fit)))
			vk_soft_rect(c, x, 8*s, width, 32*s, 11*s, VK_RGB(bg));
		if (i == SMALLER && v->doc.pages > 1)
			vk_rrect(c, x-3*s, 15*s, s, 18*s, 0, LOOK_HAIRLINE);
		int tw = vk_text_width(w->font, VK_REGULAR, 13 * s, buttons[i].label);
		text(w, c, buttons[i].label, x + (width - tw) / 2, 8 * s, 32 * s, width, VK_RGB(on ? LOOK_TEXT : LOOK_DISABLED));
	}
	if (v->doc.backend) {
		char buf[72];
		if (v->doc.pages > 1) snprintf(buf, sizeof buf, "Page %d of %d    %.0f%%", v->page + 1, v->doc.pages, g.scale * 100);
		else snprintf(buf, sizeof buf, "%.0f%%", g.scale * 100);
		int tx = button_x(v, ACTUAL) + buttons[ACTUAL].width + 14;
		int room = w->w - (tx+12)*s;
		if (room < vk_text_width(w->font,VK_REGULAR,13*s,buf) && v->doc.pages > 1)
			snprintf(buf,sizeof buf,"%d/%d",v->page+1,v->doc.pages);
		text(w,c,buf,tx*s,8*s,32*s,room,VK_RGB(LOOK_MUTED));
		int start = tx*s + vk_text_width(w->font,VK_REGULAR,13*s,buf) + 24*s;
		if (v->name[0] && w->w-start > 110*s) {
			vk_rrect(c,start-12*s,14*s,s,20*s,0,VK_RGB(LOOK_LINE));
			vk_text(c,w->font,VK_SEMIBOLD,14*s,start,0,g.top,v->name,VK_RGB(LOOK_TEXT),w->w-start-16*s);
		}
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
		zoom(w, button == LARGER ? 1.25 : 0.8, w->w / 2, (w->h + LOOK_TOP * w->scale) / 2);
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
	/* a window button or a bar button pressed and dragged more than 6 px: the window moves (maintainer, 2026-12-15:
	   "grabbing a window by anywhere at the top should work") */
	if (state == VW_PTR_MOVE && (v->dot_down >= 0 || v->btn_down >= 0) &&
	    (x - v->press_x) * (x - v->press_x) + (y - v->press_y) * (y - v->press_y) > 36 * s * s) {
		v->dot_down = v->btn_down = -1;
		vwin_move(w);
		vwin_redraw(w);
		return;
	}
	int hit = -1;
	if (state != VW_PTR_LEAVE && y >= 8 * s && y < 40 * s)
		for (int i = v->doc.pages > 1 ? PREV : SMALLER; i < BUTTONS; i++)
			if (x >= button_x(v, i) * s && x < (button_x(v, i) + buttons[i].width) * s) hit = i;
	if (hit != v->btn_hover) { v->btn_hover = hit; vwin_redraw(w); }
	if (state == VW_PTR_LEAVE) v->btn_down = -1;
	if (state == VW_PTR_UP && button == BTN_LEFT && v->btn_down >= 0) {
		int i = v->btn_down;
		v->btn_down = -1;
		vwin_redraw(w);
		if (hit == i) { act(w, i); return; }
	}
	/* the window buttons: hover shows them lit; a press and a let-go on the same one does it */
	int dot = state == VW_PTR_LEAVE ? -1 : vwin_dot_at(w, 0, LOOK_TOP * s, x, y);
	if (state == VW_PTR_UP && button == BTN_LEFT) {
		int was = v->dot_down;
		v->dot_down = -1;
		if (was >= 0 && was == dot) { v->dot_hover = -1; vwin_redraw(w); vwin_dot_do(w, dot); return; }
	}
	if (dot != v->dot_hover || (state == VW_PTR_LEAVE && v->dot_down >= 0)) {
		v->dot_hover = dot;
		if (state == VW_PTR_LEAVE) v->dot_down = -1;
		vwin_redraw(w);
	}
	if (state == VW_PTR_MOVE && v->drag) {
		pan(w, v->last_x - x, v->last_y - y);
		v->last_x = x;
		v->last_y = y;
	}
	if (state != VW_PTR_DOWN || button != BTN_LEFT) return;
	if (y >= LOOK_TOP * s) {
		v->drag = 1;
		v->last_x = x;
		v->last_y = y;
	} else {
		v->press_x = x; v->press_y = y;
		if (dot >= 0) { v->dot_down = dot; vwin_redraw(w); return; }
		if (hit >= 0) { v->btn_down = hit; vwin_redraw(w); return; }
		/* the bar's free part: a double click maximises, else a drag moves the window */
		long long now = vwin_now_ms();
		if (v->top_click && now - v->top_click < 400) { v->top_click = 0; vwin_toggle_maximize(w); }
		else { v->top_click = now; vwin_move(w); }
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
	if (code == KEY_W && (mods & VW_CTRL)) vwin_quit(w);
	else if (ch == '-' || code == KEY_KPMINUS) act(w, SMALLER);
	else if (ch == '+' || ch == '=' || code == KEY_KPPLUS) act(w, LARGER);
	else if (code == KEY_0 || code == KEY_F) act(w, FIT);
	else if (code == KEY_1) act(w, ACTUAL);
	else if (code == KEY_PAGEUP || (code == KEY_SPACE && (mods & VW_SHIFT))) act(w, PREV);
	else if (code == KEY_PAGEDOWN || code == KEY_SPACE) act(w, NEXT);
	else if (code == KEY_HOME) page(w, 0);
	else if (code == KEY_END) page(w, v->doc.pages - 1);
	else if (code == KEY_UP) pan(w, 0, -step);
	else if (code == KEY_DOWN) pan(w, 0, step);
	else if (code == KEY_LEFT) pan(w, -step, 0);
	else if (code == KEY_RIGHT) pan(w, step, 0);
}

static void load_file(struct viewer *v, const char *file, char *title, size_t size)
{
	const char *base = strrchr(file, '/');
	snprintf(v->name, sizeof v->name, "%s", base ? base + 1 : file);
	snprintf(title, size, "%s — %s", v->name, viewer_name);
	v->message[0] = 0;
	if (view_open(&v->doc, file, v->message, sizeof v->message))
		view_close(&v->doc);   /* release a failed PDF load before another drop */
}

static int drop_file(struct vwin *w, const char *path)
{
	struct viewer *v = w->user;
	if (!path || v->doc.backend) return !v->doc.backend;
	char title[300];
	load_file(v, path, title, sizeof title);
	vwin_set_title(w, title);
	return 0;
}

int main(int argc, char **argv)
{
	struct viewer v = { .fit = 1, .scale = 1, .dot_hover = -1, .dot_down = -1, .btn_hover = -1, .btn_down = -1, .drawn_hover = -1, .drawn_down = -1 };
	const char *file = argc == 2 ? argv[1] : NULL;
	char title[300];
	if (file) load_file(&v, file, title, sizeof title);
	else snprintf(title, sizeof title, "%s", viewer_name);
	static const struct vwin_ops ops = { .drop = drop_file, .draw = draw, .pointer = pointer, .scroll = scroll, .key = key };
	struct vwin *w = vwin_create(title, viewer_id, LOOK_WIDTH(620), 620, 444, 270, &ops, &v);
	if (w) {
		vwin_run(w);
		vwin_destroy(w);
	}
	view_close(&v.doc);
	return w ? 0 : 1;
}
