/* Shared document chrome. Each app owns its commands and its active task.
 * Coordinates here are logical. Tabs share the title row with fixed actions. */
#ifndef VAPPS_RIBBON_H
#define VAPPS_RIBBON_H
#include "vui.h"
enum { RB_FIRST = 49, RB_SECOND = 84, RB_TALL = 69, RB_EXPANDED = 120 };
/* Each document has its own app process. Keep this choice local to its window. */
static int rb_folded;
static inline int rb_height(void) { return rb_folded ? LOOK_TOP : RB_EXPANDED; }
enum { RB_NONE, RB_SAVE, RB_UNDO, RB_REDO, RB_NEW, RB_OPEN, RB_AS, RB_EXPORT };

static inline struct vui_rect rb_rect(struct vui *u, int x, int y, int w, int h)
{
	return (struct vui_rect){ x*u->s, y*u->s, w*u->s, h*u->s };
}

static inline void rb_label(struct vui *u, struct vui_rect r, const char *text, int size, int weight, uint32_t colour)
{
	int width = vk_text_width(u->font, weight, size*u->s, text);
	vui_text(u, r.x + (width < r.w ? (r.w-width)/2 : 0), r.y, r.h, text, size*u->s, colour, weight, r.w);
}

static inline void rb_divider(struct vui *u, int x)
{
	int s = u->s;
	if (x > 0) vk_rrect(u->cv, x*s, (RB_FIRST+8)*s, s, (RB_TALL-16)*s, 0, C_LINE);
}

/* A large command takes both rows. Small commands use row 0 or 1. */
static inline int rb_cmd(struct vui *u, int x, int row, int width, int icon, const char *label, int active, int enabled)
{
	int s = u->s, big = row < 0;
	struct vui_rect r = rb_rect(u,x,row > 0 ? RB_SECOND : RB_FIRST,width,big ? RB_TALL : 34);
	int mx = u->mx, my = u->my;
	if (!enabled) u->mx = u->my = -1;
	int click = vui_row(u,r,active,(big ? 14 : 10)*s);
	u->mx = mx; u->my = my;
	uint32_t col = !enabled ? C_OFF : active ? C_LIGHT : C_TEXT;
	if (big) {
		vk_icon(u->cv,icon,r.x+(r.w-22*s)/2,r.y+10*s,22*s,enabled ? C_LIGHT : C_OFF);
		rb_label(u,rb_rect(u,x,RB_FIRST+34,width,26),label,13,VK_REGULAR,col);
	} else {
		int dx = 9;
		if (icon != VK_ICON_NONE) {
			vk_icon(u->cv,icon,r.x+7*s,r.y+8*s,18*s,col);
			dx = 31;
		}
		vui_text(u,r.x+dx*s,r.y,r.h,label,13*s,col,VK_REGULAR,r.w-dx*s);
	}
	return enabled && click;
}

static inline int rb_header(struct vui *u, const char *app, const char *name, int dirty, int undo, int redo,
                            const char *const *tabs, int count, int *tab, const char *export_label)
{
	struct vk_canvas *c = u->cv;
	int s = u->s, action = RB_NONE;
	vk_rrect(c,0,0,c->w,rb_height()*s,0,C_PANEL);
	vk_rrect(c,0,(rb_height()-1)*s,c->w,s,0,C_LINE);
	vui_top_row(u,rb_rect(u,0,0,c->w/s,LOOK_TOP));
	const char *quick[] = { "Save", "Undo", "Redo" };
	int enabled[] = { dirty, undo, redo };
	for (int i=0; i<3; i++) {
		struct vui_rect r = rb_rect(u,LOOK_DOTS_W+i*50,8,50,32);
		if (vui_row(u,r,!i && dirty,10*s) && enabled[i]) action = RB_SAVE+i;
		rb_label(u,r,quick[i],13,i ? VK_REGULAR : VK_SEMIBOLD,
		         !enabled[i] ? C_OFF : i ? C_TEXT : C_LIGHT);
	}
	vk_rrect(c,237*s,15*s,s,18*s,0,C_BORDER);
	int x = 242;
	static const int widths[] = {46,62,62,78,62};
	for (int i=0; i<count; i++) {
		struct vui_rect r = rb_rect(u,x,7,widths[i],34);
		if (vui_row(u,r,!rb_folded && i == *tab,11*s)) {
			rb_folded = !rb_folded && i == *tab;
			*tab = i;
			vwin_redraw(u->win);
		}
		rb_label(u,r,tabs[i],13,VK_SEMIBOLD,!rb_folded && i == *tab ? C_LIGHT : C_TEXT2);
		x += widths[i];
	}
	/* On narrow windows the File tab has room for the full document title. */
	int room = c->w/s-x-74;
	int y = 0;
	if (room < 100 && !rb_folded && !*tab) { x = 414; y = RB_FIRST+10; room = c->w/s-x-32; }
	if (room >= 100) {
		vk_rrect(c,(x+3)*s,(y+15)*s,s,18*s,0,C_BORDER);
		x += 16;
		if (room >= 240) {
			int aw = vk_text_width(u->font,VK_SEMIBOLD,13*s,app)/s+2;
			vui_text(u,x*s,y*s,48*s,app,13*s,C_TEXT2,VK_SEMIBOLD,aw*s);
			x += aw+13;
			room -= aw+13;
		}
		vui_text(u,x*s,y*s,48*s,*name ? name : "Untitled",13*s,C_TEXT,VK_REGULAR,room*s);
	}
	if (!rb_folded && *tab == 0) {
		if (rb_cmd(u,10,-1,76,VK_ICON_PLUS,"New",0,1)) action = RB_NEW;
		if (rb_cmd(u,88,-1,76,VK_ICON_FOLDER,"Open",0,1)) action = RB_OPEN;
		rb_divider(u,174);
		if (rb_cmd(u,184,-1,88,VK_ICON_COPY,"Save as",0,1)) action = RB_AS;
		if (rb_cmd(u,274,-1,130,VK_ICON_DOWNLOAD,export_label,0,1)) action = RB_EXPORT;
	}
	return action;
}
#endif
