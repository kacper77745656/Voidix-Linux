static void cover(int id,int x,int y,int size)
{
	int d=SCL(size),left=VX(&ui,SCL(x)),top=VY(&ui,SCL(y));
	struct vk_image *im=artwork(id,d);
	if (!im) {
		vk_rrect(ui.cv,left,top,d,d,d/8,C_TILE);
		const unsigned char *p=(const unsigned char *)(id<0?"V Music":lib.songs[id].title);
		char initials[10]={0};
		int n=0;
		for (int i=0;i<2 && *p;i++) {
			while (*p==' ' || *p=='-' || *p=='_') p++;
			if (!*p) break;
			initials[n++]=*p>='a' && *p<='z'?*p-32:*p;
			p++;
			while ((*p&192)==128 && n<8) initials[n++]=*p++;
			while (*p && *p!=' ' && *p!='-' && *p!='_') p++;
		}
		text(x,y,size,size,initials,size/3,C_LIGHT,1);
		return;
	}
	int r=d/8<SCL(12)?d/8:SCL(12);                     /* round corners, their edges blended with what is there */
	for (int j=0;j<d;j++) {
		if (top+j<vk_top(ui.cv) || top+j>=vk_bottom(ui.cv)) continue;
		int k=j<d-1-j?j:d-1-j;
		double cut=k<r?r-sqrt((double)r*r-(r-.5-k)*(r-.5-k)):0;
		int in=cut,part=255*(1-cut+in),from=in+1,to=d-in-1;
		uint32_t *line=vk_row(ui.cv,top+j);
		const uint32_t *pix=im->pix+(size_t)j*d;
		if (left+in>=0 && left+in<ui.cv->w) line[left+in]=vk_blend(line[left+in],pix[in],part);
		if (left+to>=0 && left+to<ui.cv->w) line[left+to]=vk_blend(line[left+to],pix[to],part);
		if (left+from<0) from=-left;
		if (left+to>ui.cv->w) to=ui.cv->w-left;
		if (to>from) memcpy(line+left+from,pix+from,(size_t)(to-from)*4);
	}
}

/* What moves by itself while a song plays, where the last whole picture has it (moving, at the end of this file). */
static struct {
	int ready,starting,line,mini;
	int record_x,record_y,radius;                /* the record; radius 0: not shown */
	int beat,list_x,list_w,list_h;               /* the bars beside the song that plays: its row's top; 0: not shown */
	int wave_x,wave_y,wave_step;                 /* the spectrum; step 0: not shown */
	int played,second,wave[24];                  /* what the player and the spectrum show */
	uint32_t under[28*4*24*4];                   /* the row behind the bars */
} motion;

/* The bars beside a song, in its row at `y` of the list, over the row's own pixels (keep: these are taken from the
   picture first). */
static void beat(int y,int keep)
{
	int x0=SCL(12),y0=VY(&ui,SCL(y+13)),w=SCL(28),h=SCL(24);
	if (ui.s<=4) for (int j=0;j<h;j++) {
		if (y0+j<0 || y0+j>=ui.cv->h || x0+w>ui.cv->w) continue;
		uint32_t *line=vk_row(ui.cv,y0+j)+x0;
		if (keep) memcpy(motion.under+j*w,line,w*4);
		else memcpy(line,motion.under+j*w,w*4);
	}
	for (int k=0;k<4;k++) {
		int height=13+8*sin(position*1.7e-5+k*2.);
		vk_rrect(ui.cv,SCL(13+7*k),VY(&ui,SCL(y+36-height)),SCL(4),SCL(height),ui.s,C_LIGHT);
	}
}

/* The library, at the left down to the player (bottom). */
static void sidebar(int bottom)
{
	static const int icons[]={VK_ICON_NOTE,VK_ICON_DISC,VK_ICON_PERSON,VK_ICON_TAG,VK_ICON_DOWNLOAD,VK_ICON_STAR,VK_ICON_CLOCK,VK_ICON_LEVELS};
	int foot=bottom-2*VUI_SIDE_STEP-6,y=VUI_SIDE_TOP;
	vui_side(&ui,SCL(bottom));
	vui_scroll_begin(&ui,rect(0,y,LOOK_SIDEBAR,foot-y-5),SCL(8*VUI_SIDE_STEP+8+VUI_SIDE_TITLE+(lib.nlists?lib.nlists:1)*VUI_SIDE_STEP),&side_scroll);
	for (int i=0;i<8;i++,y+=VUI_SIDE_STEP) {
		if (vui_side_row(&ui,SCL(y),icons[i],categories[i],NULL,category==i && playlist<0 && page==SONGS)) {
			view(-1); category=i;
			sort_by=i==ADDED?3:i==RECENT?6:0;
		}
	}
	y+=8;
	vui_side_title(&ui,SCL(y),"Playlists");
	if (vui_icon(&ui,rect(LOOK_SIDEBAR-44,y,30,30),VK_ICON_PLUS,1)) { add_after=-1; show(CREATE); }
	y+=VUI_SIDE_TITLE;
	if (!lib.nlists) text(24,y,170,30,"None yet",13,C_OFF,0);
	for (int i=0;i<lib.nlists;i++,y+=VUI_SIDE_STEP)
		if (vui_side_row(&ui,SCL(y),VK_ICON_LIST,lib.names[i],NULL,playlist==i && page==SONGS)) view(i);
	vui_scroll_end(&ui);
	vk_rrect(ui.cv,SCL(20),SCL(foot-3),SCL(LOOK_SIDEBAR-40),1,0,C_LINE);
	if (vui_side_row(&ui,SCL(foot+1),VK_ICON_PLUS,"Add music",NULL,page==IMPORT && !picking)) browse();
	if (vui_side_row(&ui,SCL(foot+1+VUI_SIDE_STEP),VK_ICON_SETTINGS,"Settings",NULL,page==SETTINGS)) show(SETTINGS);
}

static void song_menu(int id)
{
	selected=id;
	menu_x=ui.mx/ui.s; menu_y=ui.my/ui.s;
	popup=1; redraw();
}

static int compare_group(const void *left,const void *right)
{
	int order=strcasecmp(group_name(*(const int *)left),group_name(*(const int *)right));
	return order?order:compare(left,right);
}

/* The tools, the names of the columns and the songs, one under the other (logical px). */
enum { TOOLS_Y=52, HEADS_Y=96, LIST_Y=126 };
static int choice_x;                             /* where the list of choices opens: under its tool */
static const char *const sorts[]={"Title","Artist","Album","Date added","Rating","Plays","Last played"};

static void head(int x,int w,const char *name,int center)
{
	int pad=center?(SCL(w)-vk_text_width(ui.font,VK_SEMIBOLD,SCL(12),name))/2:0;
	vui_text(&ui,SCL(x)+pad,SCL(HEADS_Y),SCL(28),name,SCL(12),C_TEXT2,VK_SEMIBOLD,SCL(w));
}

static void rating_name(char *out,size_t size,int least)
{
	if (!least) snprintf(out,size,"All ratings");
	else snprintf(out,size,least==5?"5 stars":least==1?"1 star or more":"%d stars or more",least);
}

static void song_list(int x,int w,int bottom)
{
	static int last=-1;
	static uint32_t clicked;
	int at=SCL(x+5),from=at,compact=w<660;
	char label[64];
	snprintf(label,sizeof label,"Sort: %s",sorts[sort_by]);
	if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_LEVELS,label,1,compact)) { popup=2; choice_x=from/ui.s; redraw(); }
	from=at;
	rating_name(label,sizeof label,rating);
	if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_STAR,label,1,compact)) { popup=3; choice_x=from/ui.s; redraw(); }
	if (playlist>=0) {
		vui_tool_gap(&ui,&at,SCL(TOOLS_Y));
		if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_PLUS,"Add songs",1,compact)) show(CHOOSE);
		if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_RENAME,"Rename",1,compact)) show(RENAME);
		if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_TRASH,"Delete",1,compact)) show(DELETE_LIST);
	}
	vui_divider(&ui,SCL(x-7),SCL(HEADS_Y-2),SCL(w+13));
	collect();
	if (!nvisible) {
		text(x,200,w,36,lib.count?"No matching songs":"Your library is empty",17,C_TEXT,1);
		if (!lib.count) {
			text(x,232,w,26,"Drop a song or a folder here, or",13,C_TEXT2,1);
			if (button(x+w/2-65,268,130,"Add music",1)) browse();
		}
		return;
	}
	if (category>=ALBUMS && category<=GENRES && group<0) {
		static int groups[TRACKS];
		int count=0,cols=w/150,cell=w/cols,top=HEADS_Y+6;
		memcpy(groups,visible,nvisible*sizeof *groups);
		qsort(groups,nvisible,sizeof *groups,compare_group);
		for (int i=0;i<nvisible;i++)
			if (!count || strcasecmp(group_name(groups[count-1]),group_name(groups[i]))) groups[count++]=groups[i];
		qsort(groups,count,sizeof *groups,compare);
		vui_scroll_begin(&ui,rect(x,top,w,bottom-top),SCL(((count+cols-1)/cols)*(cell+24)),&offset);
		for (int i=0;i<count;i++) {
			int l=x+i%cols*cell,y=top+i/cols*(cell+24);
			if (SCL(y+cell+24)<offset+SCL(top) || SCL(y)>=offset+SCL(bottom)) continue;
			if (row(l,y,cell-6,cell+18,0)) { group=groups[i]; offset=0; redraw(); }
			cover(groups[i],l+8,y+8,cell-22);
			text(l+8,y+cell-12,cell-22,26,group_name(groups[i]),14,C_TEXT,0);
		}
		vui_scroll_end(&ui);
		return;
	}
	int under=w<620,rated=w>=400;                   /* narrow: the artist goes under the title, very narrow: no stars */
	int length=x+w-(rated?160:62),unit=under?length-x-62:(w-216)/3;
	head(x+54,unit,"Title",0);
	if (!under) {
		head(x+54+unit,unit,"Artist",0);
		head(x+54+2*unit,unit,"Album",0);
	}
	head(length,60,"Time",0);
	if (rated) head(x+w-94,85,"Rating",1);
	vui_divider(&ui,SCL(x-7),SCL(LIST_Y-2),SCL(w+13));
	vui_scroll_begin(&ui,rect(x,LIST_Y,w,bottom-LIST_Y),SCL(nvisible*52),&offset);
	for (int j=offset/SCL(52);j<nvisible && SCL(j*52)<offset+SCL(bottom-LIST_Y);j++) {
		int i=visible[j],y=LIST_Y+j*52;
		struct song *s=&lib.songs[i];
		int over=vui_over(&ui,rect(x,y,w,50));
		if (row(x,y,w,50,0)) {
			selected=i;
			if (last==i && ui.win->ev_time-clicked<420) { play_list(i); transport(i,0,1); last=-1; }
			else { last=i; clicked=ui.win->ev_time; }
			redraw();
		}
		if (ui.rclick && over) song_menu(i);
		int chosen=selected==i || (selected<0 && current==i);
		if (chosen || over) vk_soft_rect(ui.cv,0,VY(&ui,SCL(y)),SCL(w),SCL(50),SCL(10),chosen?C_HOVER:C_TILE);
		if (playing && !rendering && current==i) {
			motion.beat=y; motion.list_x=x; motion.list_w=w; motion.list_h=bottom-LIST_Y;
			beat(y,1);
		} else cover(i,x+7,y+7,36);
		text(x+54,y,unit-8,under?30:50,s->title,15,current==i?C_LIGHT:C_TEXT,0);
		if (under) text(x+54,y+24,unit-8,22,s->artist,13,C_TEXT2,0);
		else {
			text(x+54+unit,y,unit-8,50,s->artist,14,C_TEXT2,0);
			text(x+54+2*unit,y,unit-8,50,s->album,14,C_TEXT2,0);
		}
		clock_text(length,y+13,s->duration);
		if (rated) stars(i,x+w-94,y+9,17,over);
	}
	vui_scroll_end(&ui);
}

static void remove_song(void)
{
	if (current==selected) transport(-1,0,0);
	else if (current>selected) current--;
	int n=0;
	for (int i=0;i<queued;i++) if (queue[i]!=selected)
		queue[n++]=queue[i]-(queue[i]>selected);
	queued=n;
	order_count=0; cursor=-1;
	library_remove(&lib,selected);
	group=selected=-1;
	reset_covers();
	save();
}

static void menu(int w,int h)
{
	int choices=popup>=2,rows=popup==2?7:6;
	int x=choices?choice_x:menu_x,y=choices?TOOLS_Y+40:menu_y,width=choices?190:232,height=12+rows*VUI_MENU_ROW+(choices?0:9);
	if (x>w-width-8) x=w-width-8;
	if (y>h-height-8) y=h-height-8;
	struct vui_rect area=rect(x,y,width,height);
	vui_popup(&ui,area);
	if ((ui.press || ui.rclick) && !vui_over(&ui,area)) { popup=0; redraw(); return; }
	y+=6;
	if (choices) {
		for (int i=0;i<rows;i++,y+=VUI_MENU_ROW) {
			char filter[40];
			rating_name(filter,sizeof filter,i);
			if (!vui_popup_row(&ui,rect(x+6,y,width-12,VUI_MENU_ROW),VK_ICON_NONE,popup==2?sorts[i]:filter,popup==2?sort_by==i:rating==i,1)) continue;
			*(popup==2?&sort_by:&rating)=i;
			offset=popup=0; redraw();
			return;
		}
		return;
	}
	static const struct { const char *label; int icon; } items[]={{"Play next",VK_ICON_NEXT},{"Add to queue",VK_ICON_LIST},{"Add to a playlist",VK_ICON_PLUS},
		{"Edit info",VK_ICON_RENAME},{"Show in folder",VK_ICON_FOLDER},{"Remove from library",VK_ICON_TRASH}};
	for (int i=0;i<6;i++,y+=VUI_MENU_ROW) {
		if (i==5) { vui_divider(&ui,SCL(x+12),SCL(y+4),SCL(width-24)); y+=9; }
		if (!vui_popup_row(&ui,rect(x+6,y,width-12,VUI_MENU_ROW),items[i].icon,items[i].label,-1,1)) continue;
		struct song *s=&lib.songs[selected];
		popup=0;
		if (i<=1) {
			queue_scroll=0;
			if (queued==TRACKS) { say("Queue full"); return; }
			if (!i) memmove(queue+1,queue,queued*sizeof *queue);
			queue[i?queued:0]=selected;
			queued++;
			say("Added to queue");
		} else if (i==2) show(MEMBERSHIP);
		else if (i==3) {
			strcpy(edit_title,s->title); strcpy(edit_artist,strcmp(s->artist,"Unknown artist")?s->artist:"");
			strcpy(edit_album,strcmp(s->album,"Unknown album")?s->album:"");
			snprintf(edit_cover,sizeof edit_cover,"%s",s->cover?s->cover:"");
			show(INFO);
		} else if (i==4) show_folder(s->path);
		else remove_song();
		redraw(); return;
	}
}

static void queue_panel(int x,int w,int bottom)
{
	text(x,51,w-155,32,"Up next",18,C_TEXT,0);
	if (button(x+w-134,52,82,"Clear",0)) { queued=0; redraw(); }
	if (!order_count && current>=0) play_list(current);
	char source[340];
	snprintf(source,sizeof source,"Playing from: %s",origin);
	text(x,85,w,24,source,13,C_TEXT2,0);
	int total=queued+order_count-cursor-1;
	if (!total) text(x,118,w,36,"End of list",14,C_TEXT2,0);
	vui_scroll_begin(&ui,rect(x,112,w,bottom-112),SCL(total*44),&queue_scroll);
	for (int i=queue_scroll/SCL(44);i<total && SCL(i*44)<queue_scroll+SCL(bottom-112);i++) {
		int y=112+i*44,id=i<queued?queue[i]:play_order[cursor+1+i-queued];
		row(x,y,w,42,i==queue_drag);
		if (i<queued && ui.press && vui_over(&ui,rect(x,y,w,42))) queue_drag=i;
		if (i<queued) text(x+8,y,32,42,"=",16,C_LIGHT,0);
		else cover(id,x+4,y+6,30);
		text(x+44,y,w-48,42,lib.songs[id].title,14,i<queued?C_LIGHT:C_TEXT,0);
	}
	vui_scroll_end(&ui);
	if (queue_drag>=0 && !ui.down) {
		int at=(ui.my+queue_scroll-SCL(112))/SCL(44);
		if (vui_over(&ui,rect(x,112,w,bottom-112)) && at>=0 && at<queued && queue_drag<queued && ui.click) {
			int id=queue[queue_drag];
			if (at<queue_drag) memmove(queue+at+1,queue+at,(queue_drag-at)*sizeof *queue);
			else memmove(queue+queue_drag,queue+queue_drag+1,(at-queue_drag)*sizeof *queue);
			queue[at]=id;
		}
		queue_drag=-1; redraw();
	}
}

static int transport_icon(int x,int y,int direction)
{
	int hit=row(x-22,y-22,44,44,0);
	int s=ui.s,cx=SCL(x),cy=SCL(y);
	uint32_t color=C_TEXT;
	if (!direction) vk_circle(ui.cv,cx,cy,21*s,C_ACCENT);
	if (!direction && playing) {
		for (int i=-1;i<=1;i+=2) vk_line(ui.cv,cx+i*4*s,cy-7*s,cx+i*4*s,cy+7*s,4*s,color);
	} else {
		int sign=direction?direction:1;
		for (int i=-8*s;i<=8*s;i++) {
			int length=1+(8*s-abs(i))*1.6;
			vk_rrect(ui.cv,cx+(sign>0?-5*s:5*s-length),cy+i,length,1,0,color);
		}
		if (direction) vk_line(ui.cv,cx+sign*9*s,cy-7*s,cx+sign*9*s,cy+7*s,2*s,color);
	}
	return hit;
}

enum { RANDOMIZE=100, REPEAT_MODE };
static int tool_icon(int x,int y,int kind,int on,int badge,const char *tip)
{
	int hit=row(x-20,y-20,40,40,0);
	int s=ui.s,cx=SCL(x),cy=SCL(y);
	uint32_t color=on?C_LIGHT:C_TEXT2;
	if (on) vk_rrect(ui.cv,cx-19*s,cy-19*s,38*s,38*s,9*s,C_HOVER);
#define LINE(a,b,c,d) vk_line(ui.cv,cx+(a)*s,cy+(b)*s,cx+(c)*s,cy+(d)*s,2*s,color)
	if (kind==QUEUE) {
		for (int i=-6;i<=6;i+=6) {
			vk_circle(ui.cv,cx-9*s,cy+i*s,1.5*s,color);
			LINE(-4,i,9,i);
		}
	} else if (kind==EQUALIZER) {
		for (int i=-1;i<=1;i++) {
			LINE(i*7,-9,i*7,9);
			vk_circle(ui.cv,cx+i*7*s,cy+(i?3:-4)*s,3*s,color);
		}
	} else if (kind==SPEED) {
		for (int i=0;i<24;i++) {
			double a=2.7+i*.17;
			LINE(10*cos(a),10*sin(a)+3,10*cos(a+.17),10*sin(a+.17)+3);
		}
		LINE(0,3,5,-3);
		vk_circle(ui.cv,cx,cy+3*s,2*s,color);
	} else for (int i=-1;i<=1;i+=2) {
		if (kind==RANDOMIZE) {
			LINE(-10,-6*i,-6,-6*i); LINE(-6,-6*i,5,6*i); LINE(5,6*i,10,6*i);
			LINE(7,6*i-3,10,6*i); LINE(7,6*i+3,10,6*i);
		} else {
			LINE(-9*i,-6*i,8*i,-6*i); LINE(-9*i,-6*i,-9*i,i);
			LINE(5*i,-9*i,8*i,-6*i); LINE(5*i,-3*i,8*i,-6*i);
		}
	}
#undef LINE
	if (kind==REPEAT_MODE && repeat==2) {
		vk_circle(ui.cv,cx+9*s,cy+7*s,7*s,C_LIGHT);
		text(x+2,y,14,14,"1",11,C_BG,1);
	} else if (badge) vk_circle(ui.cv,cx+13*s,cy-13*s,3*s,C_LIGHT);
	if (vui_over(&ui,rect(x-20,y-20,40,40))) {
		int width=vk_text_width(ui.font,400,SCL(13),tip)/s+32;
		int left=fmin(x-width/2,ui.win->w/s-width-10);
		vk_rrect(ui.cv,SCL(left),SCL(y-65),SCL(width),SCL(30),SCL(6),C_TILE);
		text(left,y-65,width,30,tip,13,C_TEXT,1);
	}
	return hit;
}

static void open_drawer(int kind)
{
	if (page!=NOW && page!=SONGS) show(SONGS);
	drawer=drawer==kind?0:kind;
	tools_scroll=0;
	queue_drag=-1;
	held=last_control=NULL;
	vui_focus(&ui,-1);
	redraw();
}

/* The time played and the bar that shows it. */
static void timeline(int w,int y)
{
	clock_text(183,y+60,position);
	clock_text(w-243,y+60,duration);
	int span=w-492;
	int played=motion.played=duration?fmin(SCL(span),SCL(span)*(double)position/duration):0;
	motion.second=position/1000000;
	vui_track(&ui,SCL(246),SCL(y+72),SCL(span),played,dragging);
	if (duration && loop_a>=0) {
		int a=246+span*fmin(1,(double)loop_a/duration);
		int b=246+span*fmin(1,(double)loop_b/duration);
		if (b>a) vk_rrect(ui.cv,SCL(a),SCL(y+66),SCL(b-a),SCL(12),SCL(2),C_ACCENT);
		for (int i=0;i<1+(b>a);i++) {
			int x=i?b:a;
			vk_rrect(ui.cv,SCL(x-1),SCL(y+63),SCL(2),SCL(18),0,C_TEXT);
			text(x-9,y+79,18,16,i?"B":"A",11,C_LIGHT,1);
		}
		vk_circle(ui.cv,SCL(246)+played,SCL(y+72),SCL(7),C_TEXT);
	}
}

static void waves(void)
{
	for (int i=0;i<24;i++) {
		int level=motion.wave[i]=spectrum[i];
		vk_rrect(ui.cv,SCL(motion.wave_x+i*motion.wave_step),SCL(motion.wave_y-level),SCL(motion.wave_step-4),
		         SCL(level),SCL(2),C_LIGHT);
	}
}

/* small: only the song and its three buttons (a very narrow or low window). */
static void player(int w,int h,int small)
{
	int y=h-96,mid=w/2,near=w<850?50:61,far=w<850?108:138;
	int name=small?w-316:fmin(136,mid-far-118);
	vk_rrect(ui.cv,0,SCL(y),SCL(w),SCL(96),0,C_PANEL);
	if (row(12,y+14,68,68,0) && !small) show(page==NOW?SONGS:NOW);
	cover(current,14,y+16,64);
	struct song *s=current>=0?&lib.songs[current]:NULL;
	text(90,y+17,name,28,s?s->title:"V-Music",15,C_TEXT,0);
	text(90,y+46,name,24,s?s->artist:"",13,C_TEXT2,0);
	if (small) mid=w-124;
	if (transport_icon(mid-near,y+30,-1)) step(-1,1);
	if (transport_icon(mid,y+30,0)) toggle();
	if (transport_icon(mid+near,y+30,1)) step(1,1);
	if (small) return;
	if (tool_icon(mid-far,y+30,RANDOMIZE,shuffle,0,"Shuffle")) {
		shuffle^=1; play_list(current); redraw();
	}
	if (tool_icon(mid+far,y+30,REPEAT_MODE,repeat,0,repeat==2?"Repeat one":repeat?"Repeat all":"Repeat off")) {
		repeat=(repeat+1)%3; redraw();
	}
	timeline(w,y);
	int bands=0;
	for (int i=0;i<3;i++) bands+=knobs.tone[i]!=0;
	for (int i=0;i<10;i++) bands+=knobs.gain[i]!=0;
	for (int i=0;i<knobs.count;i++) bands+=knobs.peaks[i].gain!=0;
	int eq=bands || knobs.preamp;
	int fx=speed!=100 || (!tape && pitch) || knobs.wet || knobs.bass || knobs.width!=100 || knobs.mono;
	char response[96]="Equalizer",effects[196]="Speed, pitch & effects",shift[40];
	if (eq || knobs.bypass) snprintf(response,sizeof response,"EQ%s • preamp %+d dB • %d adjusted bands",
		knobs.bypass?" bypassed":"",knobs.preamp,bands);
	snprintf(shift,sizeof shift,"%+d st",pitch);
	if (fx) snprintf(effects,sizeof effects,"%.2fx, %s%s%s%s%s%s%s",speed*.01,tape?"Vinyl":shift,
		quality && !tape?", VoidEngine":!tape?", Normal":"",quality && formants && pitch && !tape?", formants":"",
		knobs.wet?", reverb":"",knobs.bass?", bass":"",knobs.width!=100?", width":"",knobs.mono?", mono":"");
	if (tool_icon(w-183,y+30,QUEUE,drawer==QUEUE,queued,"Queue")) open_drawer(QUEUE);
	if (tool_icon(w-113,y+30,EQUALIZER,drawer==EQUALIZER,eq,response)) open_drawer(EQUALIZER);
	if (tool_icon(w-52,y+30,SPEED,drawer==SPEED,fx,effects)) open_drawer(SPEED);
	vk_icon(ui.cv,volume?VK_ICON_VOLUME:VK_ICON_VOLUME_MUTE,SCL(w-167),SCL(y+61),SCL(18),C_TEXT2);
	if (vui_slider(&ui,rect(w-138,y+54,116,32),&volume,100)) change_volume();
}

static void info_page(int x,int w)
{
	char *values[]={edit_title,edit_artist,edit_album,edit_cover};
	size_t caps[]={sizeof edit_title,sizeof edit_artist,sizeof edit_album,sizeof edit_cover};
	const char *names[]={"Title","Artist","Album","Cover"};
	for (int i=0;i<4;i++) {
		text(x,68+i*52,90,38,names[i],14,C_TEXT2,0);
		vui_field(&ui,rect(x+90,68+i*52,w-90-(i==3?152:0),38),values[i],caps[i],0,i==3?"A PNG or JPEG picture":names[i]);
	}
	struct song *s=&lib.songs[selected];
	if (button(x+w-140,226,140,"Pick a cover",0)) { picking=1; browse(); return; }
	char details[192];
	snprintf(details,sizeof details,"Year %d     Track %d     %s",s->year,s->track,s->genre);
	text(x+90,278,w-90,28,details,13,C_TEXT2,0);
	text(x+90,304,w-90,24,"Saving changes the audio file. Without a picture its own cover stays.",13,C_TEXT2,0);
	if (button(x+90,344,140,"Save to file",1)) {
		for (int i=0;i<4;i++) if (strpbrk(values[i],"\r\n\t")) { say("Use single-line values."); return; }
		if (!edit_title[0]) { say("Enter a title."); return; }
		if (!save_tags(s,edit_title,edit_artist,edit_album,edit_cover)) {
			say("File unchanged. Check write access, format, free space and cover image."); return;
		}
		free(s->cover); s->cover=NULL; s->edited=s->tagged=0;
		inspect_song(s,0);
		reset_covers(); save(); show(SONGS); say("File tags saved.");
	}
}

static int opened;                              /* the library is shown in a narrow window, which hides it at first */

/* The strip of the library's pages: the search, the switch for the library at the left, a way back and the page's name. */
static void strip(int width,int room)
{
	static const char *const names[]={[CREATE]="New playlist",[RENAME]="Rename playlist",[MEMBERSHIP]="Add to a playlist",
		[DELETE_LIST]="Delete playlist",[IMPORT]="Add music",[CHOOSE]="Add songs",[SETTINGS]="Settings",[INFO]="Edit info"};
	int left=264,end=width-10,find=width<700?150:240;
	int list=page==SONGS || page==NOW;            /* (Now playing needs a wider window: the list stands in for it) */
	if (list) {
		char before[sizeof search];
		strcpy(before,search);
		vui_search(&ui,rect(width-find-12,8,find,32),search,sizeof search,"Search",find<240?NULL:"Ctrl+F");
		if (strcmp(before,search)) offset=0;
		end-=find+12;
	}
	if (vui_icon(&ui,rect(224,8,32,32),VK_ICON_SIDE,1)) {
		if (room<690 && drawer) drawer=collapsed=0;
		else if (room<690) opened^=1;
		else collapsed^=1;
		redraw();
	}
	if (!list || group>=0) {
		if (vui_icon(&ui,rect(260,8,32,32),VK_ICON_BACK,1)) {
			if (list) { group=-1; offset=0; redraw(); }
			else cancel_page();
			list=page==SONGS || page==NOW;
		}
		left+=36;
	}
	if (end-left>40) text(left,0,end-left,LOOK_TOP,!list?picking?"Pick a cover":names[page]:group>=0?group_name(group):playlist>=0?lib.names[playlist]:categories[category],15,C_TEXT,0);
}

static void draw(struct vwin *w,struct vk_canvas *cv)
{
	vui_begin(&ui,cv);
	int width=w->w/ui.s,height=w->h/ui.s,bottom=height-120;
	/* mini: only the player, there is no room above it. small: too narrow for all of the player's buttons. */
	int mini=height<340,small=mini || width<640,record=page==NOW && !small,side=0;
	if (record) {
		glow_set(cv->w,SCL(height-96));
		glow_box(cv,0,0,0,0,cv->w,cv->h);
	} else vk_fill(cv,C_BG);
	cover_picture++;
	motion.radius=motion.beat=motion.wave_step=0;
	motion.starting=rendering;
	motion.line=lyric_now();
	motion.mini=small;
	motion.ready=!cv->clip_on;
	int click=ui.click,press=ui.press,down=ui.down,rclick=ui.rclick,overlay=popup;
	if (overlay) ui.click=ui.press=ui.down=ui.rclick=0;
	if (record) vui_title(&ui,"V-Music",0);          /* over the cover's colours */
	else vui_header(&ui,"V-Music",0);
	if (!record) { spectrum_on=0; vinyl_clock.ready=0; }
	if (!ui.down) held=NULL;
	if (record) {
		static int visual;
		int room=width-(drawer?380:0);
		if (vui_icon(&ui,rect(224,8,32,32),VK_ICON_BACK,1)) { show(SONGS); vui_end(&ui); return; }
		text(264,0,200,LOOK_TOP,"Now playing",15,C_TEXT,0);
		if (switch_control(width-179,10,"Visualizer",&visual,1)) redraw();
		spectrum_on=visual;
		int space=drawer?room:width/2;
		int radius=fmin(space*.38,(bottom-136)/2);
		motion.record_x=space/2; motion.record_y=66+radius; motion.radius=radius;
		draw_vinyl(space/2,66+radius,radius,1);
		if (!drawer) queue_panel(space,width-space-24,bottom-(visual?60:0));
		if (visual && playing) {
			motion.wave_step=((drawer?space:width-space)-26)/24;
			motion.wave_x=drawer?12:space;
			motion.wave_y=bottom;
			waves();
		}
		lyrics(space,bottom-(visual && drawer?52:0));
	} else if (!mini) {
		strip(width,width-(drawer?380:0));
		int room=width-(drawer?380:0);
		if (room>=690) opened=0;
		side=(room<690?!opened:collapsed)?0:LOOK_SIDEBAR;
		if (side) sidebar(height-96);
		int x=side+8;
		if (room-x<180) ;                        /* no room beside the library or the drawer */
		else if (page==SONGS || page==NOW) song_list(x,room-x-6,bottom);
		else {
			int w=fmin(room-side-56,720);
			x=side+(room-side-w)/2;
			if (page==INFO) info_page(x,w);
			else if (page==SETTINGS) tools_page(x,w,bottom);
			else panel(x,w,bottom);
		}
	}
	if (!mini) {
		if (drawer) {
			int x=width-380;
			vk_rrect(cv,SCL(x),SCL(48),SCL(380),SCL(height-144),0,C_PANEL);
			vk_rrect(cv,SCL(x),SCL(48),1,SCL(height-144),0,C_LINE);
			if (drawer==QUEUE) queue_panel(x+16,348,bottom);
			else drawer_tools(x+16,bottom);
			if (vui_icon(&ui,rect(width-48,56,32,32),VK_ICON_CLOSE,1)) open_drawer(drawer);
		}
		text(side+20,bottom,width-side-40,24,dirty?"Changes not saved. Check storage.":rendering?"Starting playback...":notice,12,dirty?C_DANGER:C_TEXT2,0);
	}
	player(width,height,small);
	if (overlay) {
		ui.click=click; ui.press=press; ui.down=down; ui.rclick=rclick;
		if (mini) popup=0;
		else menu(width-(drawer && popup>=2?380:0),height);
	}
	vui_end(&ui);
}

/* A picture of only what moves by itself while a song plays: the record or the bars beside the song, the spectrum and
   the time played. The rest of the window stays as draw() left it. */
static int moving(struct vwin *w,struct vk_canvas *cv)
{
	int width=w->w/ui.s,y=w->h/ui.s-96;
	if (!motion.ready || popup || dragging || ui.down || ui.click || ui.press || ui.rclick || ui.nkeys || ui.scroll ||
	    ui.recoil.peak || rendering!=motion.starting || lyric_now()!=motion.line) return 0;
	ui.cv=cv;
	if (motion.radius) draw_vinyl(motion.record_x,motion.record_y,motion.radius,0);
	if (motion.beat) {
		vui_scroll_part(&ui,rect(motion.list_x,LIST_Y,motion.list_w,motion.list_h),0,cv->h,offset);
		beat(motion.beat,0);
		vui_scroll_end(&ui);
		int top=SCL(motion.beat+13)-offset,end=top+SCL(24);
		if (top<SCL(LIST_Y)) top=SCL(LIST_Y);
		if (end>SCL(LIST_Y+motion.list_h)) end=SCL(LIST_Y+motion.list_h);
		vwin_touched_box(w,SCL(motion.list_x+12),top,SCL(28),end-top);
	}
	int same=1;
	for (int i=0;i<24;i++) same&=motion.wave[i]==spectrum[i];
	if (motion.wave_step && !same) {
		glow_box(cv,0,0,SCL(motion.wave_x),SCL(motion.wave_y-48),SCL(motion.wave_x+24*motion.wave_step),SCL(motion.wave_y));
		waves();
		vwin_touched_box(w,SCL(motion.wave_x),SCL(motion.wave_y-48),SCL(24*motion.wave_step),SCL(48));
	}
	int span=SCL(width-492),played=duration?fmin(span,span*(double)position/duration):0;
	if (!motion.mini && (played!=motion.played || position/1000000!=motion.second)) {
		vk_rrect(cv,SCL(183),SCL(y+59),SCL(width-366),SCL(37),0,C_PANEL);
		timeline(width,y);
		vwin_touched_box(w,SCL(183),SCL(y+59),SCL(width-366),SCL(37));
	}
	return 1;
}
