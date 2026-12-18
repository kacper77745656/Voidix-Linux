/* Shared document chrome. Each app owns its commands and its active task.
 * Coordinates here are logical. Two rows of controls stay above a group label. */
#ifndef VAPPS_RIBBON_H
#define VAPPS_RIBBON_H
#include "vui.h"
#define RIBBON_H 184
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

static inline void rb_group(struct vui *u, int x, int width, const char *label)
{
	int s = u->s;
	if (x > 0) vk_rrect(u->cv, x*s, 89*s, s, 82*s, 0, C_LINE);
	rb_label(u, rb_rect(u,x,159,width,21), label, 12, VK_REGULAR, C_TEXT2);
}

/* A large command takes both rows. Small commands use row 0 or 1. */
static inline int rb_cmd(struct vui *u, int x, int row, int width, int icon, const char *label, int active, int enabled)
{
	int s = u->s, big = row < 0;
	struct vui_rect r = rb_rect(u,x,big ? 86 : 86+row*37,width,big ? 71 : 34);
	int mx = u->mx, my = u->my;
	if (!enabled) u->mx = u->my = -1;
	int click = vui_row(u,r,active,7*s);
	u->mx = mx; u->my = my;
	uint32_t col = !enabled ? C_OFF : active ? C_LIGHT : C_TEXT;
	if (big) {
		vk_icon(u->cv,icon,r.x+(r.w-28*s)/2,r.y+7*s,28*s,enabled ? C_LIGHT : C_OFF);
		rb_label(u,rb_rect(u,x,126,width,26),label,13,VK_REGULAR,col);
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
	vk_rrect(c,0,0,c->w,RIBBON_H*s,0,C_PANEL);
	vk_rrect(c,0,0,c->w,80*s,0,C_FIELD);
	vk_rrect(c,0,183*s,c->w,s,0,C_LINE);
	vui_top_row(u,rb_rect(u,0,0,c->w/s,LOOK_TOP));
	int x = LOOK_DOTS_W;
	const char *quick[] = { "Save", "Undo", "Redo" };
	int enabled[] = { dirty, undo, redo };
	for (int i=0; i<3; i++, x+=61) {
		struct vui_rect r = rb_rect(u,x,8,58,32);
		if (i == 0 && dirty) {
			if (vui_button(u,r,quick[i],1,1)) action = RB_SAVE;
		} else {
			if (vui_row(u,r,0,6*s) && enabled[i]) action = RB_SAVE+i;
			rb_label(u,r,quick[i],13,VK_REGULAR,enabled[i] ? C_TEXT : C_OFF);
		}
	}
	x += 12;
	vk_rrect(c,x*s,15*s,s,18*s,0,C_BORDER);
	x += 16;
	int aw = vk_text_width(u->font,VK_SEMIBOLD,14*s,app);
	vui_text(u,x*s,0,48*s,app,14*s,C_LIGHT,VK_SEMIBOLD,aw+2*s);
	int nx = (x+16)*s+aw;
	vui_text(u,nx,0,48*s,*name ? name : "Untitled",14*s,C_TEXT,VK_REGULAR,c->w-nx-58*s);
	int underline = 0, length = 0;
	x = 10;
	for (int i=0; i<count; i++) {
		int width = (vk_text_width(u->font,VK_SEMIBOLD,14*s,tabs[i])+s-1)/s+30;
		struct vui_rect r = rb_rect(u,x,46,width,34);
		if (vui_row(u,r,0,6*s) && i != *tab) {
			*tab = i;
			vwin_redraw(u->win);
		}
		if (i == *tab) { underline = r.x+12*s; length = r.w-24*s; }
		rb_label(u,r,tabs[i],14,VK_SEMIBOLD,i == *tab ? C_TEXT : C_TEXT2);
		x += width;
	}
	vk_rrect(c,underline,77*s,length,3*s,s,C_LIGHT);
	if (*tab == 0) {
		rb_group(u,0,174,"Document");
		if (rb_cmd(u,10,-1,76,VK_ICON_PLUS,"New",0,1)) action = RB_NEW;
		if (rb_cmd(u,88,-1,76,VK_ICON_FOLDER,"Open",0,1)) action = RB_OPEN;
		rb_group(u,174,240,"Save and export");
		if (rb_cmd(u,184,-1,88,VK_ICON_COPY,"Save as",0,1)) action = RB_AS;
		if (rb_cmd(u,274,-1,130,VK_ICON_DOWNLOAD,export_label,0,1)) action = RB_EXPORT;
	}
	return action;
}
#endif
