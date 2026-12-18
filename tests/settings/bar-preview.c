/* Desktop bar interaction study. All values live only in this window. */
#include "vui.h"
#include "look.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct vui ui;
static int layout, size, icons, opacity, hide, revealed;
static uint32_t *art, *sample;
static int aw, ah, sw, sh;

static void reset(void)
{
	layout = 1;
	size = LOOK_SIZE_DEFAULT - LOOK_SIZE_MIN;
	icons = LOOK_ICONS_DEFAULT - LOOK_ICONS_MIN;
	opacity = LOOK_OPACITY;
	hide = 0;
}

static void picture(int x, int y, int w, int h)
{
	/* Cache the crop while the user drags. Only the sample bar changes. */
	if (sw != w || sh != h) {
		free(sample);
		sw = w; sh = h;
		sample = calloc((size_t)w*h, sizeof *sample);
		if (!sample) return;
		struct vk_canvas mask = { .w=w, .h=h, .pix=sample };
		vk_soft_rect(&mask,0,0,w,h,22*ui.s,VK_RGB(0xffffff));
		int cw = aw, ch = ah;
		if (aw*h > ah*w) cw = ah*w/h;
		else ch = aw*h/w;
		for (int j=0; j<h; j++) {
			int sy = (ah-ch)/2 + j*ch/h;
			for (int i=0; i<w; i++) {
				uint32_t col = art ? art[sy*aw + (aw-cw)/2 + i*cw/w] : VK_RGB(0x435971);
				uint32_t *p = sample + j*w+i;
				*p = vk_blend(C_BG,VK_RGB(col),*p >> 24);
			}
		}
	}
	if (!sample) return;
	for (int j=0; j<h; j++) memcpy(vk_row(ui.cv,y+j)+x,sample+j*w,(size_t)w*4);
}

static void desktop(int x, int y, int w, int h)
{
	int s = ui.s, bh = (size+LOOK_SIZE_MIN)*s*3/4;
	int by = y+h-bh-(layout ? 0 : 10*s), cy = by+bh/2;
	int is = bh*(icons+LOOK_ICONS_MIN)/220, step = bh*4/5;
	int start = layout==2 ? x+12*s+step/2 : x+w/2-2*step;
	int end = x+w-15*s;
	uint32_t back = VK_RGBA(LOOK_PILL_DEFAULT,opacity*255/100);
	picture(x,y,w,h);
	if (hide && !opacity) {
		revealed = ui.mx >= x && ui.mx < x+w && ui.my < y+h &&
		           ui.my >= (revealed ? by : y+h-10*s);
		vk_soft_rect(ui.cv,x,y,w,h,22*s,C_PANEL);
		vui_text(&ui,x+20*s,y+12*s,28*s,"Maximised window",14*s,C_TEXT2,VK_SEMIBOLD,w-40*s);
		if (!revealed) return;
	} else revealed = 0;
	if (layout && opacity) {
		int r = 22*s;
		vk_soft_rect(ui.cv,x,by-r,w,bh+r,r,back);
		/* A bar has a straight top edge. Restore the strip above it. */
		if (sample) for (int j=0; j<r; j++)
			memcpy(vk_row(ui.cv,by-r+j)+x,sample+(h-bh-r+j)*w,(size_t)w*4);
	} else if (!layout) {
		vk_rrect(ui.cv,start-step/2-6*s,by,5*step+12*s,bh,bh/2,back);
		vk_rrect(ui.cv,end-134*s,by,134*s,bh,bh/2,back);
	}
	int apps[] = { VK_ICON_HOME,VK_ICON_FILES,VK_ICON_TEXT,VK_ICON_TERMINAL,VK_ICON_SETTINGS };
	for (int i=0; i<5; i++) vk_icon(ui.cv,apps[i],start+i*step-is/2,cy-is/2,is,C_TEXT);
	vk_rrect(ui.cv,start+4*step-5*s,by+bh-4*s,10*s,2*s,s,C_LIGHT);
	int status[] = { VK_ICON_WIFI,VK_ICON_VOLUME,VK_ICON_BATTERY };
	for (int i=0; i<3; i++) vk_icon(ui.cv,status[i],end-(120-22*i)*s,cy-8*s,16*s,C_TEXT);
	vui_text(&ui,end-48*s,by,bh,"10:24",12*s,C_TEXT,VK_SEMIBOLD,42*s);
}

static void draw(struct vwin *win, struct vk_canvas *c)
{
	ui.s = win->scale;
	vui_begin(&ui,c);
	vk_fill(c,C_BG);
	int s = ui.s, w = c->w-48*s;
	if (w > 760*s) w = 760*s;
	int x = (c->w-w)/2, top = (c->h-600*s)/2;
	vui_top_row(&ui,(struct vui_rect){0,0,c->w,48*s});
	vui_text(&ui,82*s,0,48*s,"Personalisation preview",15*s,C_TEXT,VK_SEMIBOLD,260*s);
	vui_text(&ui,x,top+48*s,42*s,"Desktop bar",25*s,C_TEXT,VK_SEMIBOLD,w);
	if (vui_button(&ui,(struct vui_rect){x+w-132*s,top+52*s,132*s,34*s},"Reset preview",0,1)) reset();
	static const char *const layouts[] = { "Pills", "Centred bar", "Left bar" };
	int picked = vui_choice(&ui,(struct vui_rect){x,top+280*s,w,40*s},layouts,3,layout,1,C_PANEL);
	if (picked>=0) layout = picked;
	int y = top+336*s;
	vk_soft_rect(c,x,y,w,210*s,23*s,C_PANEL);
	int *values[] = { &size,&icons,&opacity };
	int mins[] = { LOOK_SIZE_MIN,LOOK_ICONS_MIN,0 };
	int maxs[] = { LOOK_SIZE_MAX,LOOK_ICONS_MAX,100 };
	const char *labels[] = { "Bar height", "App icon size", "Opacity" };
	for (int i=0; i<3; i++) {
		int ry = y+i*46*s;
		vui_text(&ui,x+21*s,ry,46*s,labels[i],15*s,C_TEXT,VK_SEMIBOLD,146*s);
		vui_slider(&ui,(struct vui_rect){x+164*s,ry+6*s,w-260*s,34*s},values[i],maxs[i]-mins[i]);
		char value[24];
		snprintf(value,sizeof value,"%d%s",*values[i]+mins[i],i ? "%" : " px");
		int tw = vk_text_width(ui.font,VK_SEMIBOLD,14*s,value);
		vui_text(&ui,x+w-21*s-tw,ry,46*s,value,14*s,C_LIGHT,VK_SEMIBOLD,tw);
		vui_divider(&ui,x+21*s,ry+46*s,w-42*s);
	}
	vui_text(&ui,x+21*s,y+149*s,24*s,"Hide behind maximised windows",15*s,C_TEXT,VK_SEMIBOLD,w-110*s);
	vui_text(&ui,x+21*s,y+173*s,22*s,opacity ? "Set opacity to 0% to enable this." : "Point at the bottom of the preview to show the bar.",13*s,C_TEXT2,VK_REGULAR,w-110*s);
	if (vui_toggle(&ui,x+w-65*s,y+162*s,hide && !opacity,!opacity)) hide = !hide;
	desktop(x,top+102*s,w,166*s);
	vui_text(&ui,x,top+553*s,34*s,"Preview only. Your desktop settings stay unchanged.",13*s,C_TEXT2,VK_REGULAR,w);
	vui_end(&ui);
}

static void pointer(struct vwin *w, int what, int x, int y, int button)
{
	vui_pointer(&ui,what,x,y,button);
	if (hide && !opacity && what==VW_PTR_MOVE) vwin_redraw(w);
}
static void key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)ch;
	if ((mods & VW_CTRL) && code==KEY_W) vwin_quit(w);
}
int main(void)
{
	static const struct vwin_ops ops = { .draw=draw, .pointer=pointer, .key=key };
	struct vwin *w = vwin_create("Desktop bar preview","bar-preview",768,600,600,600,&ops,NULL);
	if (!w) return 1;
	vui_init(&ui,w);
	reset();
	art = look_picture_read(LOOK_ART_DIR "/smoke",&aw,&ah);
	vwin_run(w);
	vwin_destroy(w);
	free(sample);
	free(art);
	return 0;
}
