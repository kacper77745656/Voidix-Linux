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
	for (int j=0;j<d;j++) {
		if (top+j<0 || top+j>=ui.cv->h) continue;
		int from=left<0?-left:0,to=left+d>ui.cv->w?ui.cv->w-left:d;
		if (to>from) memcpy(vk_row(ui.cv,top+j)+left+from,im->pix+(size_t)j*d+from,(size_t)(to-from)*4);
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

static void library_icon(int kind,int y,uint32_t color)
{
	int x=VX(&ui,SCL(28)),cy=VY(&ui,SCL(y+15)),s=ui.s;
	if (kind==RATED) {
		for (int i=0;i<4;i++) vk_rrect(ui.cv,x+(i*4-7)*s,cy+(2-i*3)*s,3*s,(4+i*3)*s,s,color);
	} else if (kind==FAVOURITES) {
		star(x,cy,7*s,VK_RGB(0xf2c778),1);
	} else if (kind==ALBUMS) {
		vk_circle(ui.cv,x,cy,7*s,color);
		vk_circle(ui.cv,x,cy,3*s,C_PANEL);
	} else if (kind==ARTISTS) {
		vk_circle(ui.cv,x,cy-4*s,3*s,color);
		vk_rrect(ui.cv,x-6*s,cy+s,12*s,6*s,3*s,color);
	} else if (kind==RECENT) {
		vk_circle(ui.cv,x,cy,7*s,color);
		vk_circle(ui.cv,x,cy,5.5*s,C_PANEL);
		vk_line(ui.cv,x,cy-3*s,x,cy,1.5*s,color);
		vk_line(ui.cv,x,cy,x+3*s,cy+2*s,1.5*s,color);
	} else if (kind==ALL) {
		vk_circle(ui.cv,x-3*s,cy+4*s,3*s,color);
		vk_line(ui.cv,x-s,cy+4*s,x-s,cy-6*s,2*s,color);
		vk_line(ui.cv,x-s,cy-6*s,x+5*s,cy-7*s,2*s,color);
	} else vk_icon(ui.cv,kind==GENRES?VK_ICON_BAR:VK_ICON_DOWNLOAD,x-8*s,cy-8*s,16*s,color);
}

static void sidebar(int bottom)
{
	vk_rrect(ui.cv,0,SCL(48),SCL(188),SCL(bottom-48),0,C_PANEL);
	if (button(12,56,164,"+ Add music",1)) browse();
	int height=bottom-184;
	vui_scroll_begin(&ui,rect(8,98,172,height),SCL(318+(lib.nlists?lib.nlists:1)*32),&side_scroll);
	text(18,98,150,26,"LIBRARY",11,C_TEXT2,0);
	for (int i=0;i<8;i++) {
		int y=124+32*i;
		int on=category==i && playlist<0 && page==SONGS;
		if (row(10,y,164,31,on)) {
			view(-1); category=i;
			sort_by=i==ADDED?3:i==RECENT?6:0;
		}
		library_icon(i,y,on?C_LIGHT:C_TEXT2);
		text(46,y,125,31,categories[i],14,on?C_LIGHT:C_TEXT,0);
	}
	text(18,384,150,28,"PLAYLISTS",11,C_TEXT2,0);
	if (!lib.nlists) text(22,412,145,30,"No playlists yet",13,C_OFF,0);
	for (int i=0;i<lib.nlists;i++) {
		int y=412+i*32;
		if (row(10,y,164,31,playlist==i)) view(i);
		vk_icon(ui.cv,VK_ICON_BAR,VX(&ui,SCL(20)),VY(&ui,SCL(y+7)),SCL(16),C_TEXT2);
		text(46,y,125,31,lib.names[i],14,C_TEXT,0);
	}
	vui_scroll_end(&ui);
	if (button(12,bottom-80,164,"+ New playlist",0)) { add_after=-1; show(CREATE); }
	if (button(12,bottom-40,164,"Settings",0)) show(SETTINGS);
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

static void song_list(int x,int w,int bottom)
{
	static int last=-1;
	static uint32_t clicked;
	static const char *sorts[]={"Title","Artist","Album","Date added","Rating","Plays","Last played"};
	char title[260];
	snprintf(title,sizeof title,"%s",group>=0?group_name(group):playlist>=0?lib.names[playlist]:categories[category]);
	text(x,53,w-285,38,title,21,C_TEXT,0);
	if (group>=0 && button(x+w-95,54,95,"Back",0)) { group=-1; offset=0; redraw(); }
	if (playlist>=0) {
		if (button(x+w-254,54,70,"Add",0)) show(CHOOSE);
		if (button(x+w-178,54,86,"Rename",0)) show(RENAME);
		if (button(x+w-86,54,86,"Delete",0)) show(DELETE_LIST);
	}
	char before[sizeof search];
	strcpy(before,search);
	vui_field(&ui,rect(x,98,w-238,36),search,sizeof search,0,w<630?"Search":"Search title, artist or album");
	if (strcmp(before,search)) offset=0;
	char sort[64];
	snprintf(sort,sizeof sort,"Sort: %s",sorts[sort_by]);
	if (button(x+w-230,99,148,sort,0)) { popup=2; redraw(); }
	int arrow=SCL(x+w-94);
	vk_line(ui.cv,arrow-SCL(4),SCL(114),arrow,SCL(118),SCL(1.5),C_TEXT2);
	vk_line(ui.cv,arrow,SCL(118),arrow+SCL(4),SCL(114),SCL(1.5),C_TEXT2);
	if (button(x+w-76,99,76,"Filter",rating>0)) { popup=3; redraw(); }
	collect();
	if (!nvisible) {
		text(x,190,w,36,lib.count?"No matching songs":"Add music or drop a song here",17,C_TEXT2,1);
		return;
	}
	if (category>=ALBUMS && category<=GENRES && group<0) {
		static int groups[TRACKS];
		int count=0,cols=w/150,cell=w/cols;
		memcpy(groups,visible,nvisible*sizeof *groups);
		qsort(groups,nvisible,sizeof *groups,compare_group);
		for (int i=0;i<nvisible;i++)
			if (!count || strcasecmp(group_name(groups[count-1]),group_name(groups[i]))) groups[count++]=groups[i];
		qsort(groups,count,sizeof *groups,compare);
		vui_scroll_begin(&ui,rect(x,148,w,bottom-148),SCL(((count+cols-1)/cols)*(cell+24)),&offset);
		for (int i=0;i<count;i++) {
			int l=x+i%cols*cell,y=148+i/cols*(cell+24);
			if (SCL(y+cell+24)<offset+SCL(148) || SCL(y)>=offset+SCL(bottom)) continue;
			if (row(l,y,cell-6,cell+18,0)) { group=groups[i]; offset=0; redraw(); }
			cover(groups[i],l+8,y+8,cell-22);
			text(l+8,y+cell-12,cell-22,26,group_name(groups[i]),14,C_TEXT,0);
		}
		vui_scroll_end(&ui);
		return;
	}
	int unit=(w-216)/3;
	text(x+54,140,unit,30,"Title",12,C_TEXT2,0);
	text(x+54+unit,140,unit,30,"Artist",12,C_TEXT2,0);
	text(x+54+2*unit,140,unit,30,"Album",12,C_TEXT2,0);
	text(x+w-160,140,60,30,"Time",12,C_TEXT2,1);
	text(x+w-94,140,90,30,"Rating",12,C_TEXT2,1);
	vui_scroll_begin(&ui,rect(x,172,w,bottom-172),SCL(nvisible*52),&offset);
	for (int j=offset/SCL(52);j<nvisible && SCL(j*52)<offset+SCL(bottom-172);j++) {
		int i=visible[j],y=172+j*52;
		struct song *s=&lib.songs[i];
		if (row(x,y,w-98,50,0)) {
			selected=i;
			if (last==i && ui.win->ev_time-clicked<420) { play_list(i); transport(i,0,1); last=-1; }
			else { last=i; clicked=ui.win->ev_time; }
			redraw();
		}
		if (ui.rclick && vui_over(&ui,rect(x,y,w,50))) song_menu(i);
		if (selected==i || (selected<0 && current==i)) {
			int top=VY(&ui,SCL(y));
			vk_rrect(ui.cv,0,top,SCL(w),SCL(50),SCL(6),vk_blend(C_BG,C_TEXT,19));
			vk_rrect(ui.cv,0,top+SCL(6),SCL(3),SCL(38),ui.s,C_LIGHT);
		}
		if (playing && !rendering && current==i) {
			motion.beat=y; motion.list_x=x; motion.list_w=w; motion.list_h=bottom-172;
			beat(y,1);
		} else cover(i,x+7,y+7,36);
		text(x+54,y,unit-8,50,s->title,15,current==i?C_LIGHT:C_TEXT,0);
		text(x+54+unit,y,unit-8,50,s->artist,14,C_TEXT2,0);
		text(x+54+2*unit,y,unit-8,50,s->album,14,C_TEXT2,0);
		clock_text(x+w-160,y+13,s->duration);
		stars(i,x+w-94,y+9,17);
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
	int sort=popup>=2;
	int x=sort?w-(popup==2?248:188):menu_x,y=sort?136:menu_y;
	int width=sort?170:212,height=sort?(popup==2?276:238):236;
	if (x>w-width-8) x=w-width-8;
	if (y>h-height-8) y=h-height-8;
	struct vui_rect area=rect(x,y,width,height);
	vk_rrect_border(ui.cv,area.x,area.y,area.w,area.h,SCL(10),ui.s,C_PANEL,C_BORDER);
	if (ui.press && !vui_over(&ui,area)) { popup=0; redraw(); return; }
	if (sort) {
		const char *names[]={"Title","Artist","Album","Date added","Rating","Plays","Last played"};
		if (popup==2) for (int i=0;i<7;i++) if (button(x+8,y+9+i*37,154,names[i],sort_by==i)) {
			sort_by=i; offset=popup=0; redraw();
		}
		if (popup==3) for (int i=0;i<=5;i++) {
			char filter[40]="All ratings";
			if (i) snprintf(filter,sizeof filter,"%d stars or more",i);
			if (button(x+8,y+9+i*37,154,filter,rating==i)) { rating=i; offset=popup=0; redraw(); }
		}
		return;
	}
	const char *labels[]={"Play next","Add to queue","Add to playlist","Edit info","Show in folder","Remove from library"};
	for (int i=0;i<6;i++) if (button(x+8,y+8+i*37,196,labels[i],i==5?2:0)) {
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
	vk_rrect(ui.cv,SCL(246),SCL(y+70),SCL(span),SCL(4),SCL(2),C_BORDER);
	vk_rrect(ui.cv,SCL(246),SCL(y+70),played,SCL(4),SCL(2),C_LIGHT);
	vk_circle(ui.cv,SCL(246)+played,SCL(y+72),SCL(5),C_TEXT);
	if (duration && loop_a>=0) {
		int a=246+span*fmin(1,(double)loop_a/duration);
		int b=246+span*fmin(1,(double)loop_b/duration);
		if (b>a) vk_rrect(ui.cv,SCL(a),SCL(y+66),SCL(b-a),SCL(12),SCL(2),C_ACCENT);
		for (int i=0;i<1+(b>a);i++) {
			int x=i?b:a;
			vk_rrect(ui.cv,SCL(x-1),SCL(y+63),SCL(2),SCL(18),0,C_TEXT);
			text(x-9,y+79,18,16,i?"B":"A",11,C_LIGHT,1);
		}
		vk_circle(ui.cv,SCL(246)+played,SCL(y+72),SCL(5),C_TEXT);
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

static void player(int w,int h,int mini)
{
	int y=h-96,mid=w/2;
	vk_rrect(ui.cv,0,SCL(y),SCL(w),SCL(96),0,C_PANEL);
	if (row(12,y+14,68,68,0) && !mini) show(page==NOW?SONGS:NOW);
	cover(current,14,y+16,64);
	struct song *s=current>=0?&lib.songs[current]:NULL;
	text(90,y+17,mini?w-340:136,28,s?s->title:"V-Music",15,C_TEXT,0);
	text(90,y+46,mini?w-340:136,24,s?s->artist:"",13,C_TEXT2,0);
	if (mini) mid=w-124;
	if (transport_icon(mid-61,y+30,-1)) step(-1,1);
	if (transport_icon(mid,y+30,0)) toggle();
	if (transport_icon(mid+61,y+30,1)) step(1,1);
	if (mini) return;
	if (tool_icon(mid-138,y+30,RANDOMIZE,shuffle,0,"Shuffle")) {
		shuffle^=1; play_list(current); redraw();
	}
	if (tool_icon(mid+138,y+30,REPEAT_MODE,repeat,0,repeat==2?"Repeat one":repeat?"Repeat all":"Repeat off")) {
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

static void info_page(int w)
{
	char *values[]={edit_title,edit_artist,edit_album,edit_cover};
	size_t caps[]={sizeof edit_title,sizeof edit_artist,sizeof edit_album,sizeof edit_cover};
	const char *names[]={"Title","Artist","Album","Art path"};
	for (int i=0;i<4;i++) {
		text(32,90+i*52,100,38,names[i],14,C_TEXT2,0);
		vui_field(&ui,rect(132,90+i*52,w-164,38),values[i],caps[i],0,i==3?"Absolute PNG or JPEG path":names[i]);
	}
	struct song *s=&lib.songs[selected];
	if (button(132,308,154,"Pick cover",0)) { picking=1; browse(); return; }
	char details[192];
	snprintf(details,sizeof details,"Year %d     Track %d     %s",s->year,s->track,s->genre);
	text(300,308,w-330,34,details,14,C_TEXT2,0);
	text(132,354,w-164,28,"Saving updates the audio file. Leave art blank to keep its embedded cover.",14,C_TEXT2,0);
	if (button(132,394,156,"Save to file",1)) {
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

static void draw(struct vwin *w,struct vk_canvas *cv)
{
	vui_begin(&ui,cv);
	int width=w->w/ui.s,height=w->h/ui.s,bottom=height-120;
	int mini=width<850 || height<500;
	if (page==NOW && !mini) {
		glow_set(cv->w,SCL(height-96));
		glow_box(cv,0,0,0,0,cv->w,cv->h);
	} else vk_fill(cv,C_BG);
	cover_picture++;
	motion.radius=motion.beat=motion.wave_step=0;
	motion.starting=rendering;
	motion.line=lyric_now();
	motion.mini=mini;
	motion.ready=!cv->clip_on;
	int click=ui.click,press=ui.press,down=ui.down,rclick=ui.rclick,overlay=popup;
	if (overlay) ui.click=ui.press=ui.down=ui.rclick=0;
	vui_top_row(&ui,rect(0,0,width,LOOK_TOP));
	text(LOOK_DOTS_W+6,0,120,LOOK_TOP,"V-Music",16,C_TEXT,0);
	if (page!=NOW || mini) { spectrum_on=0; vinyl_clock.ready=0; }
	if (!ui.down) held=NULL;
	if (!mini) {
		int room=width-(drawer?380:0);
		if (page==SONGS) {
			if (row(188,7,42,34,0)) {
				if (room<650) { drawer=0; collapsed=0; room=width; }
				else collapsed^=1;
				redraw();
			}
			int hide=collapsed || room<650;
			vk_rrect_border(cv,SCL(198),SCL(16),SCL(21),SCL(16),SCL(4),SCL(1.5),0,C_TEXT2);
			vk_rrect(cv,SCL(204),SCL(17),SCL(1.5),SCL(14),0,hide?C_TEXT2:C_LIGHT);
			if (!hide) sidebar(bottom);
			int x=hide?22:208;
			song_list(x,room-x-18,bottom);
		} else if (page==NOW) {
			static int visual;
			text(192,7,148,34,"Now Playing",17,C_TEXT,0);
			if (switch_control(345,9,"Visualizer",&visual,1)) redraw();
			if (button(width-60,7,42,"X",0)) { show(SONGS); vui_end(&ui); return; }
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
		} else if (page==INFO || page==SETTINGS) {
			if (button(width-108,7,90,"Back",0)) show(SONGS);
			if (page==INFO) info_page(width);
			else tools_page(width,bottom);
		} else panel(width,bottom);
		if (drawer) {
			int x=width-380;
			vk_rrect(cv,SCL(x),SCL(48),SCL(380),SCL(height-144),0,C_PANEL);
			vk_rrect(cv,SCL(x),SCL(48),ui.s,SCL(height-144),0,C_BORDER);
			if (drawer==QUEUE) queue_panel(x+16,348,bottom);
			else drawer_tools(x+16,bottom);
			if (button(width-58,55,42,"X",0)) open_drawer(drawer);
		}
		text(20,bottom,width-40,24,dirty?"Changes not saved. Check storage.":rendering?"Starting playback...":notice,12,dirty?C_DANGER:C_TEXT2,0);
	}
	player(width,height,mini);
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
		vui_scroll_part(&ui,rect(motion.list_x,172,motion.list_w,motion.list_h),0,cv->h,offset);
		beat(motion.beat,0);
		vui_scroll_end(&ui);
		int top=SCL(motion.beat+13)-offset,end=top+SCL(24);
		if (top<SCL(172)) top=SCL(172);
		if (end>SCL(172+motion.list_h)) end=SCL(172+motion.list_h);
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
