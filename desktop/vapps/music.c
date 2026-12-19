/* V-Music. Library and transport share one window in the app sandbox. */
#include "vui.h"
#include "music_library.h"
#include "music_audio.h"
#include <dirent.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static struct vui ui;
static struct library lib;
static int playlist=-1, rating, current=-1, selected=-1, offset, visible[TRACKS], nvisible;
static enum page { SONGS, PLAYLISTS, CREATE, RENAME, MEMBERSHIP, DELETE_LIST, IMPORT, CHOOSE } page;
static char entry[80], notice[256];
static int writable, dirty, add_after=-1;
static struct dirent **files;
static int file_count;
static struct playback audio;
static int events[2], active, playing, dragging, probe, capture_pause;
static int64_t position, duration;
static pthread_t thread;

static void redraw(void) { vwin_redraw(ui.win); }
static void say(const char *msg) { snprintf(notice,sizeof notice,"%s",msg); redraw(); }
static void save(void)
{
	dirty=!writable || !library_save(&lib);
	redraw();
}

static int matches(int i)
{
	struct song *s=&lib.songs[i];
	return (!rating || s->rating==rating) && (playlist<0 || (s->lists&(UINT64_C(1)<<playlist)));
}

static void show(enum page next)
{
	page=next;
	offset=0;
	notice[0]=0;
	vui_focus(&ui,-1);
	if (next==CREATE || next==RENAME) {
		snprintf(entry,sizeof entry,"%s",next==RENAME?lib.names[playlist]:"");
		vui_focus_next(&ui);
	}
	redraw();
}

static void view(int list)
{
	playlist=list;
	rating=0;
	show(SONGS);
}

static void launch(void)
{
	if (active || (!playing && !probe) || current<0) return;
	audio=(struct playback){.notify=events[1],.probe=probe,.start=position,.position=position,.duration=duration};
	snprintf(audio.path,sizeof audio.path,"%s",lib.songs[current].path);
	if (pthread_create(&thread,NULL,music_play,&audio)) {
		playing=0;
		say("Could not start the audio worker.");
	} else active=1;
}

/* A changed request supersedes any pending seek while the old worker stops. */
static void transport(int id,int64_t at,int play)
{
	capture_pause=0;
	if (active) audio.stop=1;
	probe=id>=0 && !play && (current!=id || !duration);
	if (current!=id) duration=0;
	current=id;
	position=at;
	playing=play && id>=0;
	dragging=0;
	if (playing || probe) { notice[0]=0; launch(); }
	redraw();
}

static void step(int direction,int wrap)
{
	if (!lib.count) return;
	int id=current<0 ? (direction>0?-1:0) : current;
	for (int n=0;n<lib.count;n++) {
		id+=direction;
		if (id<0 || id>=lib.count) {
			if (!wrap) break;
			id=id<0?lib.count-1:0;
		}
		if (matches(id)) { transport(id,0,1); return; }
	}
	if (wrap) say("No songs in this view.");
}

static void toggle(void)
{
	if (current<0 || (!playing && !matches(current))) {
		for (int i=0;i<lib.count;i++) if (matches(i)) { transport(i,0,1); return; }
		say("No songs in this view.");
	}
	else {
		int pause=playing && active && !audio.stop;
		transport(current,position,!playing);
		capture_pause=pause;
	}
}

static void update(struct vwin *w,int fd,void *ud)
{
	(void)w; (void)ud;
	char c;
	if (read(fd,&c,1)!=1) return;
	if (c=='+') {
		audio.pending=0;
		if (!audio.stop) {
			duration=audio.duration;
			if (!dragging) position=audio.position;
			redraw();
		}
		return;
	}
	pthread_join(thread,NULL);
	active=0;
	if (audio.stop) {
		if (capture_pause && !dragging) {
			position=audio.position;
			if (duration && position>=duration) position=0;
			redraw();
		}
		capture_pause=0;
		launch();
		return;
	}
	if (audio.probe) {
		probe=0;
		duration=audio.duration;
		if (audio.error) say(audio.error);
		redraw();
		return;
	}
	playing=0;
	position=0;
	dragging=0;
	if (audio.error) say(audio.error);
	else step(1,0);
	redraw();
}

static void rate(int id,int value)
{
	if (id<0) return;
	lib.songs[id].rating=value;
	save();
}

static int import_path(const char *path,int play)
{
	int id=library_add(&lib,path);
	if (id<0) { say("Cannot add file. Choose WAV, FLAC, MP3 or Opus."); return 0; }
	if (playlist>=0) lib.songs[id].lists|=UINT64_C(1)<<playlist;
	if (play) transport(id,0,1);
	else if (current<0) transport(id,0,0);
	return 1;
}

static int drop(struct vwin *w,const char *path)
{
	(void)w;
	if (!path) return page==SONGS;
	if (page==SONGS && import_path(path,0)) {
		rating=0;
		save();
		say("Added to library.");
	}
	return 0;
}

static int supported(const struct dirent *d)
{
	return d->d_name[0]!='.' && (d->d_type==DT_REG || d->d_type==DT_UNKNOWN) && music_file(d->d_name);
}

static void browse(void)
{
	for (int i=0;i<file_count;i++) free(files[i]);
	free(files);
	files=NULL;
	file_count=scandir(lib.downloads,&files,supported,alphasort);
	show(IMPORT);
	if (file_count<0) say("Could not open Downloads.");
}

static void add_files(int which)
{
	int n=0;
	for (int i=0;i<file_count;i++) if (which<0 || i==which) {
		char path[PATH_MAX+256];
		snprintf(path,sizeof path,"%s/%s",lib.downloads,files[i]->d_name);
		n+=import_path(path,0);
	}
	save();
	view(playlist);
	if (!n) say("No songs added. Check the file names and library size.");
	else if (which<0 && n<file_count) say("Some files could not be added.");
}

static void commit_name(void)
{
	if (!entry[strspn(entry," ")] || strpbrk(entry,"\r\n\t")) { say("Enter a playlist name."); return; }
	for (int i=0;i<lib.nlists;i++) {
		if ((page!=RENAME || playlist!=i) && !strcasecmp(lib.names[i],entry)) {
			say("That playlist name is in use.");
			return;
		}
	}
	if (page==CREATE && lib.nlists>=LISTS) { say("The library already has 64 playlists."); return; }
	int id=page==RENAME?playlist:lib.nlists++;
	strcpy(lib.names[id],entry);
	if (page==CREATE && add_after>=0) {
		lib.songs[add_after].lists|=UINT64_C(1)<<id;
		show(MEMBERSHIP);
	} else view(id);
	save();
}

static void cancel_page(void)
{
	show(page==CREATE && add_after>=0?MEMBERSHIP:SONGS);
}

static void key(struct vwin *w,unsigned k,uint32_t ch,int mods)
{
	if ((mods&VW_CTRL) && k==KEY_W) { vwin_close(w); return; }
	if (k==KEY_ESC) { cancel_page(); return; }
	if (page==CREATE || page==RENAME) {
		if (k==KEY_ENTER) commit_name();
		else vui_key(&ui,k,ch,mods);
		return;
	}
	if (page!=SONGS) return;
	if (mods&VW_CTRL) {
		if (k==KEY_O) browse();
		if (k==KEY_N) { add_after=-1; show(CREATE); }
	} else if (k==KEY_SPACE) toggle();
	else if (k==KEY_RIGHT) step(1,1);
	else if (k==KEY_LEFT) step(-1,1);
	else if (k>=KEY_1 && k<=KEY_5) rate(current,k-KEY_1+1);
	else if (k==KEY_0) rate(current,0);
}

static void scroll(struct vwin *w,int x,int y,int dy)
{
	(void)w; (void)x; (void)y;
	vui_scroll(&ui,dy);
}

static int split(int width)
{
	int left=width*53/100;
	return left>width-330?width-330:left;
}

static void pointer(struct vwin *w,int what,int x,int y,int button)
{
	int s=w->scale, W=w->w/s, H=w->h/s, x0=(split(W)+38)*s, x1=(W-38)*s;
	if (what==VW_PTR_DOWN && button==BTN_LEFT && duration && current>=0 &&
	    x>=x0-6*s && x<=x1+6*s && abs(y-(H-128)*s)<=13*s) dragging=1;
	if (dragging) {
		if (what==VW_PTR_LEAVE) { dragging=0; redraw(); return; }
		position=x<=x0?0:x>=x1?duration-1:(int64_t)((long double)duration*(x-x0)/(x1-x0));
		if (what==VW_PTR_UP) transport(current,position,playing);
		redraw();
		return;
	}
	vui_pointer(&ui,what,x,y,button);
}

#define SCL(n) ((n)*ui.s)
static struct vui_rect rect(int x,int y,int width,int h)
{
	return (struct vui_rect){SCL(x),SCL(y),SCL(width),SCL(h)};
}

static void text(int x,int y,int width,int height,const char *str,int size,uint32_t col,int center)
{
	int weight=size>=15?VK_SEMIBOLD:VK_REGULAR;
	int pad=center?(SCL(width)-vk_text_width(ui.font,weight,SCL(size),str))/2:0;
	vui_text(&ui,SCL(x)+(pad>0?pad:0),SCL(y),SCL(height),str,SCL(size),col,weight,SCL(width));
}

static int button(int x,int y,int width,const char *label,int kind)
{
	return vui_button(&ui,rect(x,y,width,34),label,kind,1);
}

static int row(int x,int y,int width,int height,int selected_row)
{
	return vui_row(&ui,rect(x,y,width,height),selected_row,SCL(9));
}

/* The stars are small ten-vertex outlines, filled in horizontal spans. */
static void star(float x,float y,float r,uint32_t col,int fill)
{
	float px[10],py[10];
	for (int i=0;i<10;i++) {
		float a=i*M_PI/5, d=(i&1)?r*.49f:r;
		px[i]=x+sin(a)*d;
		py[i]=y-cos(a)*d;
	}
	if (fill) for (int j=(int)(y-r);j<=y+r;j++) {
		float crossings[10];
		int n=0;
		for (int k=0;k<10;k++) {
			int l=(k+1)%10;
			if ((py[k]>j)==(py[l]>j)) continue;
			float t=px[k]+(px[l]-px[k])*(j-py[k])/(py[l]-py[k]);
			int i=n++;
			while (i && crossings[i-1]>t) { crossings[i]=crossings[i-1]; i--; }
			crossings[i]=t;
		}
		for (int k=0;k+1<n;k+=2)
			vk_rrect(ui.cv,crossings[k],j,crossings[k+1]-crossings[k],1,0,col);
	}
	for (int i=0;i<10;i++) vk_line(ui.cv,px[i],py[i],px[(i+1)%10],py[(i+1)%10],1.25f*ui.s,col);
}

static void stars(int id,int x,int y,int pitch)
{
	for (int n=1;n<=5;n++) {
		int value=lib.songs[id].rating;
		int yes=n<=value;
		if (row(x,y,pitch,32,0)) rate(id,n==value?0:n);
		star(SCL(x+pitch/2)-ui.ox,SCL(y+16)+ui.shy-ui.oy,SCL(pitch*.35f),yes?VK_RGB(0xf2c778):C_TEXT2,yes);
		x+=pitch;
	}
}

static void song_list(int width,int height)
{
	int name_width=width-(playlist<0?36:255);
	text(20,60,name_width,36,playlist<0?"All songs":lib.names[playlist],20,C_TEXT,0);
	if (playlist>=0) {
		if (button(width-235,61,54,"Add",0)) show(CHOOSE);
		if (button(width-174,61,78,"Rename",0)) show(RENAME);
		if (button(width-88,61,72,"Delete",0)) show(DELETE_LIST);
	}
	for (int i=0;i<=5;i++) {
		int x=16+(width-32)*i/6, size=(width-32)/6-3;
		if (row(x,106,size,34,rating==i)) { rating=i; offset=0; redraw(); }
		char label[2]={(char)('0'+i),0};
		text(x,106,size-(i?18:0),34,i?label:"All",14,i==rating?C_LIGHT:C_TEXT2,1);
		if (i) star(SCL(x+size/2+8),SCL(123),SCL(6),i==rating?C_LIGHT:C_TEXT2,i==rating);
	}
	nvisible=0;
	for (int i=0;i<lib.count;i++) if (matches(i)) visible[nvisible++]=i;
	if (!nvisible) {
		text(20,height/2-8,width-40,32,rating?"No songs with this rating":"Add music or drop a song here",16,C_TEXT,1);
		text(20,height/2+24,width-40,30,rating?"Choose All to see every rating":"WAV    FLAC    MP3    Opus",13,C_TEXT2,1);
		return;
	}
	vui_scroll_begin(&ui,rect(12,154,width-24,height-198),SCL(nvisible*54),&offset);
	for (int j=offset/SCL(54);j<nvisible && SCL(54*j)<offset+SCL(height-140);j++) {
		int y=154+j*54, i=visible[j];
		struct song *s=&lib.songs[i];
		if (row(14,y,width-178,50,current==i)) {
			if (i==current) toggle(); else transport(i,0,1);
		}
		text(25,y+1,width-198,26,s->title,15,i==current?C_LIGHT:C_TEXT,0);
		const char *ext=strrchr(s->path,'.')+1;
		text(25,y+25,width-198,22,i==current&&playing?"Playing":ext,12,C_TEXT2,0);
		stars(i,width-158,y+9,22);
		if (vui_kebab(&ui,rect(width-46,y+8,32,34),0)) { selected=i; show(MEMBERSHIP); }
	}
	vui_scroll_end(&ui);
}

static void panel(int width,int height)
{
	if (page==SONGS) { song_list(width,height); return; }
	if (button(width-100,62,82,page==MEMBERSHIP || page==CHOOSE?"Done":"Back",0)) { cancel_page(); return; }
	if (page==CHOOSE) {
		text(20,62,width-126,34,"Songs in playlist",18,C_TEXT,0);
		if (!lib.count) text(20,112,width-40,40,"Use Add music to import songs first.",14,C_TEXT2,0);
		vui_scroll_begin(&ui,rect(14,112,width-28,height-156),SCL(lib.count*46),&offset);
		for (int i=offset/SCL(46);i<lib.count && SCL(i*46)<offset+SCL(height-110);i++) {
			int y=112+46*i;
			uint64_t bit=UINT64_C(1)<<playlist;
			int on=!!(lib.songs[i].lists&bit);
			if (row(16,y,width-32,42,on)) { lib.songs[i].lists^=bit; save(); }
			text(26,y,width-122,42,lib.songs[i].title,14,C_TEXT,0);
			text(width-95,y,70,42,on?"Remove":"Add",13,C_LIGHT,1);
		}
		vui_scroll_end(&ui);
		return;
	}
	if (page==CREATE || page==RENAME) {
		text(20,62,width-128,34,page==CREATE?"New playlist":"Rename playlist",18,C_TEXT,0);
		vui_field(&ui,rect(20,122,width-40,42),entry,sizeof entry,0,"Playlist name");
		if (button(20,182,138,page==CREATE?"Create":"Save",1)) commit_name();
		return;
	}
	if (page==DELETE_LIST) {
		text(20,62,width-130,34,"Delete playlist?",18,C_TEXT,0);
		text(20,115,width-40,30,lib.names[playlist],16,C_TEXT,0);
		text(20,149,width-40,32,"All songs stay in your library.",14,C_TEXT2,0);
		if (button(20,201,146,"Delete playlist",2)) { playlist_remove(&lib,playlist); view(-1); save(); }
		return;
	}
	int importing=page==IMPORT, member=page==MEMBERSHIP;
	text(20,62,width-130,34,importing?"Downloads":member?"Song options":"Playlists",18,C_TEXT,0);
	int top=161;
	if (importing) {
		if (file_count>0 && button(20,110,122,"Add all",1)) { add_files(-1); return; }
		if (file_count<=0) text(20,120,width-40,44,"No supported music in Downloads.",14,C_TEXT2,0);
	} else {
		if (member) {
			text(20,106,width-36,30,lib.songs[selected].title,15,C_TEXT,0);
			if (button(20,146,155,"Remove from library",0)) {
				if (current==selected) transport(-1,0,0);
				else if (current>selected) current--;
				library_remove(&lib,selected); show(SONGS); save(); return;
			}
			top=240;
		} else if (button(20,110,104,"All songs",0)) { view(-1); return; }
		if (button(member?20:136,top-51,146,"+ New playlist",1)) {
			add_after=member?selected:-1;
			show(CREATE); return;
		}
	}
	int total=importing?file_count:lib.nlists;
	if (total<=0) return;
	vui_scroll_begin(&ui,rect(14,top,width-28,height-top-46),SCL(total*46),&offset);
	for (int i=offset/SCL(46);i<total && SCL(i*46)<offset+SCL(height-top);i++) {
		int y=top+i*46;
		int on=member && (lib.songs[selected].lists&(UINT64_C(1)<<i));
		if (row(16,y,width-32,42,on || (page==PLAYLISTS && playlist==i))) {
			if (importing) add_files(i);
			else if (member) { lib.songs[selected].lists^=UINT64_C(1)<<i; save(); }
			else view(i);
			break;
		}
		text(26,y,width-122,42,importing?files[i]->d_name:lib.names[i],14,C_TEXT,0);
		text(width-95,y,70,42,importing?"Add":member?(on?"Remove":"Add"):"Open",13,C_LIGHT,1);
	}
	vui_scroll_end(&ui);
}

/* Cache the vinyl grooves and directional reflection. Only the label, edge
 * marks and tonearm move with the transport. */
static void vinyl(int x,int y,int radius,double angle,double fraction)
{
	static int size;
	static uint32_t *pixels;
	int r=SCL(radius),cx=SCL(x),cy=SCL(y);
	if (r<10 || cx-r<0 || cy-r<0 || cx+r>=ui.cv->w || cy+r>=ui.cv->h) return;
	if (size!=r) {
		free(pixels);
		pixels=calloc((size_t)4*r*r,sizeof *pixels);
		if (!pixels) { size=0; return; }
		size=r;
		for (int j=-r;j<r;j++) for (int i=-r;i<r;i++) {
			double d=hypot(i,j);
			if (d>=r || d<.30*r) continue;
			double shine=(i*.48-j*.877)/d;
			double gloss=pow(fabs(shine),12);
			double groove=cos(d*2.55/ui.s);
			int v=18+gloss*39+groove*(4+gloss*6);
			if (d>.96*r || d<.38*r || fmod(d/r,.145)<.009) v=12+gloss*17;
			if (d>r-1.5*ui.s) v=52;
			pixels[(j+r)*2*r+i+r]=VK_RGB((v<<16)|((v+2)<<8)|(v+6));
		}
	}
	vk_circle(ui.cv,cx,cy+SCL(5),r+SCL(2),VK_RGB(0x101114));
	for (int j=-r;j<r;j++) {
		uint32_t *line=vk_row(ui.cv,cy+j)+cx-r, *src=pixels+(j+r)*2*r;
		for (int i=0;i<2*r;i++) if (src[i]) line[i]=src[i];
	}
	vk_circle(ui.cv,cx,cy,.319*r,C_ACCENT);
	vk_circle(ui.cv,cx,cy,.294*r,C_LIGHT);
	vk_circle(ui.cv,cx,cy,.288*r,C_ACCENT);
	double c=cos(angle),s=sin(angle);
	for (int k=-4;k<=4;k++) {
		double u=k*r*.031, v=-.16*r,h=(.018+.04*fabs(cos(.8*k)))*r;
		vk_line(ui.cv,cx+c*u-s*(v-h),cy+s*u+c*(v-h),cx+c*u-s*(v+h),cy+s*u+c*(v+h),r*.014,C_TEXT);
	}
	vk_circle(ui.cv,cx-.18*r*s,cy+.18*r*c,.027*r,C_LIGHT);
	vk_circle(ui.cv,cx,cy,.049*r,VK_RGB(0x1a1b20));
	vk_circle(ui.cv,cx,cy,.024*r,VK_RGB(0xc7cbd0));
	for (int k=0;k<3;k++) {
		double a=angle+k*.048;
		vk_circle(ui.cv,cx+.939*r*cos(a),cy+.939*r*sin(a),1.25*ui.s,C_LIGHT);
	}
	float pivot=cx+.87*r, top=cy-.86*r;
	double theta=current<0?0:.31+.31*fraction;
	float joint=pivot-1.08*r*sin(theta), base=top+1.08*r*cos(theta);
	vk_circle(ui.cv,pivot,top,.115*r,C_BORDER);
	vk_circle(ui.cv,pivot,top,.081*r,C_BG);
	vk_line(ui.cv,pivot,top,joint,base,r*.038,VK_RGB(0xa8afb9));
	vk_line(ui.cv,joint,base,joint-.105*r,base+.094*r,r*.038,VK_RGB(0xa8afb9));
	vk_line(ui.cv,joint-.09*r,base+.08*r,joint-.18*r,base+.16*r,r*.077,C_LIGHT);
}

static void clock_text(int x,int y,int64_t us)
{
	char buf[32];
	long long sec=us/1000000;
	snprintf(buf,sizeof buf,"%lld:%02lld",sec/60,sec%60);
	text(x,y,60,24,buf,12,C_TEXT2,1);
}

static void triangle(int x,int y,int dir,int radius,uint32_t color)
{
	for (int i=0;i<2*radius*ui.s;i++) {
		float half=SCL(radius)-i*.5f;
		vk_line(ui.cv,SCL(x)+dir*(i-SCL(radius)),SCL(y)-half,
		        SCL(x)+dir*(i-SCL(radius)),SCL(y)+half,1.4,color);
	}
}

static void deck(int left,int w,int h)
{
	int width=w-left, cx=left+width/2, r=(width-84)/2;
	if (r>(h-326)/2) r=(h-326)/2;
	if (r>230) r=230;
	double progress=duration>0?(double)position/duration:0;
	if (progress>1) progress=1;
	double angle=vwin_look(ui.win)->anim==LOOK_ANIM_OFF?0:position*(M_PI/900000.);
	vk_soft_rect(ui.cv,SCL(left+6),SCL(58),SCL(width-20),SCL(h-76),SCL(20),C_PANEL);
	vinyl(cx,(h-194)/2,r,angle,progress);
	text(left+25,h-242,width-50,36,current>=0?lib.songs[current].title:"Nothing playing",19,C_TEXT,1);
	if (current>=0) stars(current,cx-75,h-200,30);
	else text(left+26,h-200,width-52,32,"Choose a song to start",14,C_TEXT2,1);
	int y=h-128, start=left+38, length=width-76;
	int played=length*progress;
	vk_rrect(ui.cv,SCL(start),SCL(y-2),SCL(length),SCL(4),SCL(2),C_BORDER);
	if (played) vk_rrect(ui.cv,SCL(start),SCL(y-2),SCL(played),SCL(4),SCL(2),C_LIGHT);
	vk_circle(ui.cv,SCL(start+played),SCL(y),SCL(6),C_TEXT);
	clock_text(start-12,y-35,position);
	clock_text(w-86,y-35,duration);
	y=h-73;
	for (int dir=-1;dir<=1;dir+=2) {
		int x=cx+dir*79;
		if (row(x-23,y-22,46,44,0)) step(dir,1);
		triangle(x-dir*2,y,dir,7,C_TEXT);
		vk_line(ui.cv,SCL(x+dir*7),SCL(y-7),SCL(x+dir*7),SCL(y+7),SCL(3),C_TEXT);
	}
	if (row(cx-29,y-29,58,58,0)) toggle();
	vk_circle(ui.cv,SCL(cx),SCL(y),SCL(29),C_ACCENT);
	if (playing) {
		for (int i=-1;i<=1;i+=2)
			vk_line(ui.cv,SCL(cx+i*5),SCL(y-8),SCL(cx+i*5),SCL(y+8),SCL(5),C_TEXT);
	} else triangle(cx+3,y,1,10,C_TEXT);
}

static void draw(struct vwin *w,struct vk_canvas *cv)
{
	(void)w;
	vui_begin(&ui,cv);
	int width=cv->w/ui.s,height=cv->h/ui.s,left=split(width);
	vk_fill(cv,C_BG);
	vui_top_row(&ui,rect(0,0,width,LOOK_TOP));
	text(LOOK_DOTS_W+6,0,115,LOOK_TOP,"V-Music",16,C_TEXT,0);
	if (button(width-346,7,88,"Library",0)) view(-1);
	if (button(width-250,7,102,"Playlists",0)) show(PLAYLISTS);
	if (button(width-140,7,124,"+ Add music",1)) browse();
	panel(left,height);
	deck(left,width,height);
	char status[128];
	snprintf(status,sizeof status,"%d song%s    ·    %d playlist%s",nvisible,nvisible==1?"":"s",lib.nlists,lib.nlists==1?"":"s");
	text(20,height-41,left-36,30,dirty?"Changes not saved. Check app storage.":notice[0]?notice:
	     page==SONGS?status:"",13,dirty?C_DANGER:C_TEXT2,0);
	vui_end(&ui);
}

/* Files can start a second process in our sandbox. Pass its path to the
 * existing window so there is only one library writer and one playback queue. */
static void incoming(struct vwin *w,int fd,void *data)
{
	(void)w; (void)data;
	char path[PATH_MAX];
	ssize_t n=recv(fd,path,sizeof path,MSG_TRUNC);
	if (n>0 && n<(ssize_t)sizeof path) {
		path[n]=0;
		view(-1);
		if (import_path(path,1)) save();
	}
}

static int instance(const char *home,const char *file)
{
	struct sockaddr_un addr={.sun_family=AF_UNIX};
	if (snprintf(addr.sun_path,sizeof addr.sun_path,"%s/.vmusic.sock",home)>=(int)sizeof addr.sun_path) return -1;
	char lock[160];
	snprintf(lock,sizeof lock,"%s/.vmusic.lock",home);
	int holder=open(lock,O_CREAT|O_CLOEXEC|O_RDWR|O_NOFOLLOW,0600);
	int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
	if (fd<0 || holder<0) return -1;
	if (flock(holder,LOCK_EX|LOCK_NB)) {
		if (file && sendto(fd,file,strlen(file),0,(struct sockaddr *)&addr,sizeof addr)<0) return -1;
		exit(0);
	}
	struct stat st;
	if (!lstat(addr.sun_path,&st) && S_ISSOCK(st.st_mode)) unlink(addr.sun_path);
	if (bind(fd,(struct sockaddr *)&addr,sizeof addr)<0) return -1;
	return fd;
}

int main(int argc,char **argv)
{
	static const struct vwin_ops ops={.draw=draw,.pointer=pointer,.scroll=scroll,.key=key,.drop=drop};
	const char *home=getenv("HOME");
	if (!home || !*home) return 1;
	umask(0077);
	int fd=instance(home,argc>1?argv[1]:NULL);
	if (fd<0 || pipe(events)) return 1;
	struct vwin *w=vwin_create("V-Music","vmusic",960,624,740,510,&ops,NULL);
	if (!w || vwin_watch_fd(w,events[0],update,NULL) || vwin_watch_fd(w,fd,incoming,NULL)) return 1;
	vui_init(&ui,w);
	ui.caret_still=1;
	writable=library_open(&lib,home);
	dirty=!writable;
	if (argc>1) { if (import_path(argv[1],1)) save(); }
	else if (lib.count) transport(0,0,0);
	vwin_run(w);
	if (active) { audio.stop=1; pthread_join(thread,NULL); }
	if (dirty && writable) library_save(&lib);
	vwin_destroy(w);
	return 0;
}
