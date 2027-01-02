static int covers_left;                          /* some covers come in the next picture */
static int levels[24];                           /* the spectrum in this picture */

static void cover(int id,int x,int y,int size)
{
	int d=SCL(size),left=VX(&ui,SCL(x)),top=VY(&ui,SCL(y));
	struct vk_image *im=artwork(id,d);
	if (!im) {
		vk_rrect(ui.cv,left,top,d,d,d/8,C_TILE);
		if (cover_waits) { covers_left=1; return; }
		const unsigned char *p=(const unsigned char *)(id<0?"V Music":id>=TRACKS?albums[id-TRACKS].name:lib.songs[id].title);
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
	struct vk_clip box={left,top,left+d,top+d},c;
	if (ui.cv->page && vk_note(ui.cv,vk_mix(0x636f7665,cover_number),box,(struct vk_clip){0},0)) return;
	for (int part=0;vk_next(ui.cv,&part,box,&c);) for (int y=c.y0;y<c.y1;y++) {
		int j=y-top,k=j<d-1-j?j:d-1-j;
		double cut=k<r?r-sqrt((double)r*r-(r-.5-k)*(r-.5-k)):0;
		int in=cut,rim=255*(1-cut+in),from=left+in+1,to=left+d-in-1;
		uint32_t *line=vk_row(ui.cv,y);
		const uint32_t *pix=im->pix+(size_t)j*d-left;
		if (from-1>=c.x0 && from-1<c.x1) line[from-1]=vk_blend(line[from-1],pix[from-1],rim);
		if (to>=c.x0 && to<c.x1) line[to]=vk_blend(line[to],pix[to],rim);
		if (from<c.x0) from=c.x0;
		if (to>c.x1) to=c.x1;
		if (to>from) memcpy(line+from,pix+from,(size_t)(to-from)*4);
	}
}

/* What moves by itself while a song plays, where the last whole picture has it (moving, at the end of this file). */
static struct {
	int ready,starting,line,mini;
	int record_x,record_y,radius;                /* the record; radius 0: not shown */
	int beat,list_x,list_w,list_h;               /* the bars beside the song that plays: its row's top; 0: not shown */
	int wave_x,wave_y,wave_step;                 /* the spectrum; step 0: not shown */
	int played,second,wave[24];                  /* what the player and the spectrum show */
	uint32_t ground;                             /* the row's colour behind the bars */
} motion;

/* The bars beside a song, in its row at `y` of the list. */
static void beat(int y)
{
	vk_rrect(ui.cv,SCL(12),VY(&ui,SCL(y+13)),SCL(28),SCL(24),0,motion.ground);
	for (int k=0;k<4;k++) {
		int height=13+8*sin(position*1.7e-5+k*2.);
		vk_rrect(ui.cv,SCL(13+7*k),VY(&ui,SCL(y+36-height)),SCL(4),SCL(height),ui.s,C_LIGHT);
	}
}

static void open_menu(int kind)
{
	menu_x=ui.mx/ui.s; menu_y=ui.my/ui.s;
	popup=kind; redraw();
}

/* The menu of a playlist, or of an album of one's own (the other is -1), at the pointer. */
static int menu_list,menu_own;
static void open_list_menu(int list,int album)
{
	menu_list=list; menu_own=album;
	open_menu(5);
}

/* The library, at the left down to the player (bottom). */
static void sidebar(int bottom)
{
	static const int icons[]={VK_ICON_NOTE,VK_ICON_DISC,VK_ICON_PERSON,VK_ICON_TAG,VK_ICON_DOWNLOAD,VK_ICON_STAR,VK_ICON_CLOCK,VK_ICON_LEVELS};
	int foot=bottom-2*VUI_SIDE_STEP-6,y=VUI_SIDE_TOP;
	vui_side(&ui,SCL(bottom));
	vui_scroll_begin(&ui,rect(0,y,LOOK_SIDEBAR,foot-y-5),SCL(9*VUI_SIDE_STEP+8+VUI_SIDE_TITLE+(lib.nlists?lib.nlists:1)*VUI_SIDE_STEP),&side_scroll);
	for (int i=0;i<8;i++,y+=VUI_SIDE_STEP) {
		if (vui_side_row(&ui,SCL(y),icons[i],categories[i],NULL,category==i && playlist<0 && page==SONGS)) {
			view(-1); category=i;
			sort_by=i==ADDED?3:i==RECENT?6:0;
		}
	}
	if (vui_side_row(&ui,SCL(y),VK_ICON_ACTIVITY,"Listening",NULL,page==LISTENING)) { periods_back=0; show(LISTENING); }
	y+=VUI_SIDE_STEP+8;
	vui_side_title(&ui,SCL(y),"Playlists");
	if (vui_icon(&ui,rect(LOOK_SIDEBAR-44,y,30,30),VK_ICON_PLUS,1)) { add_after=-1; naming_album=0; show(CREATE); }
	y+=VUI_SIDE_TITLE;
	if (!lib.nlists) text(24,y,170,30,"None yet",13,C_OFF,0);
	for (int i=0;i<lib.nlists;i++,y+=VUI_SIDE_STEP) {
		int over=vui_over(&ui,vui_side_rect(&ui,SCL(y))),target=carrying && over;
		if (vui_side_row(&ui,SCL(y),VK_ICON_LIST,lib.names[i],NULL,target || (playlist==i && page==SONGS)) && !carrying) view(i);
		if (ui.rclick && over && !carrying) open_list_menu(i,-1);
		if (target && ui.click) {
			char message[160];
			for (int k=0;k<npicked;k++) lib.songs[picked[k]].lists|=UINT64_C(1)<<i;
			if (npicked==1) snprintf(message,sizeof message,"Added to %s.",lib.names[i]);
			else snprintf(message,sizeof message,"Added %d songs to %s.",npicked,lib.names[i]);
			save(); say(message);
		}
	}
	vui_scroll_end(&ui);
	vk_rrect(ui.cv,SCL(20),SCL(foot-3),SCL(LOOK_SIDEBAR-40),1,0,C_LINE);
	if (vui_side_row(&ui,SCL(foot+1),VK_ICON_PLUS,"Add music",NULL,page==IMPORT && !picking)) browse();
	if (vui_side_row(&ui,SCL(foot+1+VUI_SIDE_STEP),VK_ICON_SETTINGS,"Settings",NULL,page==SETTINGS)) show(SETTINGS);
}

/* What the mouse does to a song of the list: a click chooses it, with Ctrl one more, with Shift all up to it. */
static void choose(int row)
{
	int id=visible[row],mods=ui.win->mods;
	if (mods&VW_SHIFT) go_to(row,1);
	else if (mods&VW_CTRL) { lib.songs[id].marked^=1; selected=anchor=id; }
	else mark_only(id);
	redraw();
}

/* An album has its songs in order, an artist the albums. */
static void open_group(int id)
{
	if (id>=TRACKS) { open_own(id-TRACKS); return; }
	group=id;
	sort_by=category==ALBUMS?BY_TRACK:category==ARTISTS?BY_ALBUM:BY_TITLE;
	backwards=offset=0;
	mark_only(-1);
	redraw();
}

static void close_group(void)
{
	group=own=-1; sort_by=BY_TITLE; backwards=offset=0;
	mark_only(-1);
	redraw();
}

/* The songs of a playlist or of an album of one's own are picked. */
static void pick_list(int list,int album)
{
	npicked=0; picked_own=album;
	if (album>=0) {
		for (int i=0;i<albums[album].count;i++) picked[npicked++]=albums[album].tracks[i].song;
		return;
	}
	int sorted=sort_by,back=backwards;
	for (int i=0;i<lib.count;i++) if (lib.songs[i].lists&(UINT64_C(1)<<list)) picked[npicked++]=i;
	sort_by=BY_TITLE; backwards=0;
	qsort(picked,npicked,sizeof *picked,compare);
	sort_by=sorted; backwards=back;
}

/* The songs of a group are picked in the order they have when it is open. */
static void pick_group(int id)
{
	if (id>=TRACKS) { pick_list(-1,id-TRACKS); return; }
	int sorted=sort_by,back=backwards,at=offset;
	open_group(id);
	collect();
	for (int i=0;i<nvisible;i++) lib.songs[visible[i]].marked=1;
	pick();
	close_group();
	sort_by=sorted; backwards=back; offset=at;
}

/* Plays the picked songs under this name. */
static void play_picked(const char *name)
{
	if (!npicked) { say("There is no song to play here."); return; }
	snprintf(origin,sizeof origin,"%s",name);
	source_count=npicked;
	for (int i=0;i<npicked;i++) source[i]=item_of(picked[i],picked_own);
	int item=source[shuffle?rand()%npicked:0];
	arrange(item); transport(item,0,1);
}

static void open_drawer(int kind);

/* Plays this song of the open album and shows the panel that changes its sound there. */
static void edit_sound(int song)
{
	struct track *t=track_of(own,song);
	if (!t) return;
	int item=item_of(song,own);
	if (t->sound && !t->sound->on) { t->sound->on=1; albums_changed=1; }
	if (now_item()!=item) { play_list(item); transport(item,0,1); }
	if (!t->sound) {                                /* it begins as it sounds now */
		struct sound now=sound_now();
		set_sound(t,&now);
	}
	album_done(own);
	if (drawer!=SPEED && drawer!=EQUALIZER) open_drawer(SPEED);
}

/* Shows the song that plays in its list. */
static void show_current(void)
{
	if (current<0) return;
	if (page!=SONGS) show(SONGS);
	if (own!=current_own && track_of(current_own,current)) open_own(current_own);
	int at=grid()?-1:row_of(current);
	if (at<0) { view(-1); at=row_of(current); }
	go_to(at,0);
	if (offset>0 || SCL(52*at)>=list_room) offset=SCL(52*at)-list_room/2;
}

/* The tools, the names of the columns and the songs, one under the other (logical px). */
enum { TOOLS_Y=52, HEADS_Y=96, LIST_Y=126 };
static int choice_x;                             /* where the list of choices opens: under its tool */
static const char *const sorts[]={"Title","Artist","Album","Date added","Rating","Plays","Last played","Track number","Length","Your order"};

static void sort_songs(int by)
{
	backwards=sort_by==by && !backwards;
	sort_by=by; offset=0;
	redraw();
}

/* The name of a column. A click sorts by it, another turns the order around. */
static void head(int x,int w,const char *name,int center,int by)
{
	int wide=vk_text_width(ui.font,VK_SEMIBOLD,SCL(12),name),pad=center?(SCL(w)-wide)/2:0;
	struct vui_rect r={SCL(x)+pad-SCL(6),SCL(HEADS_Y+2),wide+SCL(sort_by==by?26:12),SCL(24)};
	if (vui_row(&ui,r,0,SCL(6))) sort_songs(by);
	vui_text(&ui,SCL(x)+pad,SCL(HEADS_Y),SCL(28),name,SCL(12),sort_by==by?C_TEXT:C_TEXT2,VK_SEMIBOLD,SCL(w));
	if (sort_by==by) vk_icon(ui.cv,(by==BY_RATING)!=backwards?VK_ICON_DOWN:VK_ICON_UP,SCL(x)+pad+wide+SCL(3),SCL(HEADS_Y+8),SCL(12),C_TEXT);
}

static void rating_name(char *out,size_t size,int least)
{
	if (!least) snprintf(out,size,"All ratings");
	else snprintf(out,size,least==5?"5 stars":least==1?"1 star or more":"%d stars or more",least);
}

/* The signs of Play and Shuffle around (cx,cy), in pixels. */
static void play_sign(int cx,int cy,int half,uint32_t color)
{
	for (int i=-half;i<=half;i++) vk_rrect(ui.cv,cx-half*5/8,cy+i,1+(half-abs(i))*1.6,1,0,color);
}

static void shuffle_sign(float cx,float cy,float s,uint32_t color)
{
#define LINE(a,b,c,d) vk_line(ui.cv,cx+(a)*s,cy+(b)*s,cx+(c)*s,cy+(d)*s,2*s,color)
	for (int i=-1;i<=1;i+=2) {
		LINE(-10,-6*i,-6,-6*i); LINE(-6,-6*i,5,6*i); LINE(5,6*i,10,6*i);
		LINE(7,6*i-3,10,6*i); LINE(7,6*i+3,10,6*i);
	}
#undef LINE
}

/* A tool as vui_tool draws it, with one of these signs. */
static int play_tool(int *at,int mixed,int compact)
{
	const char *label=mixed?"Shuffle":"Play";
	int px=SCL(compact?13:14),pad=SCL(compact?6:10),space=compact?0:SCL(24);
	struct vui_rect r={*at,SCL(TOOLS_Y),vk_text_width(ui.font,VK_REGULAR,px,label)+2*pad+space,SCL(36)};
	int hit=vui_row(&ui,r,0,SCL(8)),cx=VX(&ui,r.x+pad+SCL(9)),cy=VY(&ui,r.y+SCL(18));
	if (space && mixed) shuffle_sign(cx,cy,.8f*ui.s,C_LIGHT);
	else if (space) play_sign(cx,cy,SCL(7),C_LIGHT);
	vui_text(&ui,r.x+pad+space,r.y,r.h,label,px,C_TEXT,VK_REGULAR,r.w);
	*at+=r.w+SCL(4);
	return hit;
}

static void song_list(int x,int w,int bottom)
{
	static int last=-1;
	static uint32_t clicked;
	int at=SCL(x+5),from,compact=w<660,list=playlist>=0 || own>=0;
	enum page here=page;
	char label[200];
	if (!grid()) {
		if (play_tool(&at,0,compact)) play_all(0);
		if (play_tool(&at,1,compact)) play_all(1);
		vui_tool_gap(&ui,&at,SCL(TOOLS_Y));
	} else if (category==ALBUMS) {
		if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_PLUS,"New album",1,compact)) { add_after=-1; naming_album=1; show(CREATE); }
		vui_tool_gap(&ui,&at,SCL(TOOLS_Y));
	}
	from=at;
	snprintf(label,sizeof label,"%s%s",w<520?"":"Sort: ",grid() && !sort_by?"Name":sorts[sort_by]);
	if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_LEVELS,label,1,compact)) { popup=2; choice_x=from/ui.s; redraw(); }
	from=at;
	rating_name(label,sizeof label,rating);
	if ((!list || rating || w>=430) && vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_STAR,label,1,compact)) { popup=3; choice_x=from/ui.s; redraw(); }
	if (list) {
		vui_tool_gap(&ui,&at,SCL(TOOLS_Y));
		if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_PLUS,"Add songs",1,compact)) show(CHOOSE);
		from=at;
		if (w<920) {                            /* no room for all of them */
			if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_DOWN,"More",1,compact)) {
				open_list_menu(playlist,own);
				menu_x=from/ui.s; menu_y=TOOLS_Y+40;
			}
		} else {
			if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_RENAME,"Rename",1,compact)) show(RENAME);
			if (own>=0 && vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_IMAGE,"Cover",1,compact)) { picking=ALBUM_PICTURE; browse(); }
			if (vui_tool(&ui,&at,SCL(TOOLS_Y),VK_ICON_TRASH,"Delete",1,compact)) show(DELETE_LIST);
		}
	}
	vui_divider(&ui,SCL(x-7),SCL(HEADS_Y-2),SCL(w+13));
	if (page!=here) return;                         /* a tool opened another page: its songs are not this list (one more picture comes) */
	collect();
	if (grid()?!ngroups:!nvisible) {
		int bare=lib.count && list && !rating && !*search;
		text(x,200,w,36,bare?"Nothing here yet":lib.count?"No matching songs":"Your library is empty",17,C_TEXT,1);
		if (bare && button(x+w/2-65,248,130,"Add songs",1)) show(CHOOSE);
		if (!lib.count) {
			text(x,232,w,26,"Drop a song or a folder here, or",13,C_TEXT2,1);
			if (button(x+w/2-65,268,130,"Add music",1)) browse();
		}
		return;
	}
	if (grid()) {
		int cols=w/150>0?w/150:1,cell=w/cols,tall=cell+42,top=HEADS_Y+6;
		vui_scroll_begin(&ui,rect(x,top,w,bottom-top),SCL((ngroups+cols-1)/cols*tall),&offset);
		for (int i=offset/SCL(tall)*cols;i<ngroups && SCL(i/cols*tall)<offset+SCL(bottom-top);i++) {
			int l=x+i%cols*cell,y=top+i/cols*tall,id=groups[i];
			struct vui_rect tile=rect(l,y,cell-6,cell+36);
			char note[200];
			int mine=id>=TRACKS,songs=mine?albums[id-TRACKS].count:group_size[id];
			if (mine) snprintf(note,sizeof note,songs==1?"Yours, 1 song":"Yours, %d songs",songs);
			else if (category==ALBUMS) snprintf(note,sizeof note,"%s",lib.songs[id].artist);
			else snprintf(note,sizeof note,songs==1?"1 song":"%d songs",songs);
			int open=vui_row(&ui,tile,0,SCL(9));
			cover(id,l+8,y+8,cell-22);
			text(l+8,y+cell-12,cell-22,24,group_name(id),14,C_TEXT,0);
			text(l+8,y+cell+9,cell-22,20,note,12,C_TEXT2,0);
			if (mine) {
				vk_circle(ui.cv,VX(&ui,SCL(l+24)),VY(&ui,SCL(y+24)),SCL(12),C_ACCENT);
				vk_icon(ui.cv,VK_ICON_PERSON,VX(&ui,SCL(l+17)),VY(&ui,SCL(y+17)),SCL(14),C_TEXT);
			}
			/* The button that plays it at once shows while the pointer is on the tile. */
			int over=vui_over(&ui,tile),bx=l+cell-54,by=y+cell-54,start=vui_row(&ui,rect(bx,by,36,36),0,SCL(18));
			if (over) {
				vk_circle(ui.cv,VX(&ui,SCL(bx+18)),VY(&ui,SCL(by+18)),SCL(18),C_ACCENT);
				play_sign(VX(&ui,SCL(bx+18)),VY(&ui,SCL(by+18)),SCL(7),C_TEXT);
			}
			if (ui.rclick && over) {
				if (mine) open_list_menu(-1,id-TRACKS);
				else { pick_group(id); open_menu(4); }
				break;
			}
			if (start) { pick_group(id); play_picked(group_name(id)); break; }
			if (open) { open_group(id); break; }
		}
		vui_scroll_end(&ui);
		return;
	}
	int under=w<620,rated=w>=400;                   /* narrow: the artist goes under the title, very narrow: no stars */
	int length=x+w-(rated?160:62),unit=under?length-x-62:(w-216)/3;
	list_room=SCL(bottom-LIST_Y);
	head(x+54,unit,"Title",0,BY_TITLE);
	if (!under) {
		head(x+54+unit,unit,"Artist",0,BY_ARTIST);
		if (own>=0) vui_text(&ui,SCL(x+54+2*unit),SCL(HEADS_Y),SCL(28),"Sound here",SCL(12),C_TEXT2,VK_SEMIBOLD,SCL(unit));
		else head(x+54+2*unit,unit,"Album",0,BY_ALBUM);
	}
	head(length,60,"Time",0,BY_LENGTH);
	if (rated) head(x+w-94,85,"Rating",1,BY_RATING);
	int none=1;
	for (int i=0;i<nvisible && none;i++) none=!lib.songs[visible[i]].marked;
	vui_divider(&ui,SCL(x-7),SCL(LIST_Y-2),SCL(w+13));
	vui_scroll_begin(&ui,rect(x,LIST_Y,w,bottom-LIST_Y),SCL(nvisible*52),&offset);
	for (int j=offset/SCL(52);j<nvisible && SCL(j*52)<offset+SCL(bottom-LIST_Y);j++) {
		int i=visible[j],y=LIST_Y+j*52;
		struct song *s=&lib.songs[i];
		int over=vui_over(&ui,rect(x,y,w,50));
		if (ui.press && over && ui.mx<SCL(x+w-(rated?94:0))) { carry=i; carry_x=ui.mx; carry_y=ui.my; }
		if (row(x,y,w,50,0) && !carrying) {
			int plain=!(ui.win->mods&(VW_CTRL|VW_SHIFT));
			choose(j);
			if (plain && last==i && ui.win->ev_time-clicked<420) { play_list(item_of(i,own)); transport(item_of(i,own),0,1); last=-1; }
			else { last=plain?i:-1; clicked=ui.win->ev_time; }
		}
		if (ui.rclick && over) {
			if (!s->marked) mark_only(i);
			selected=i;
			pick();
			open_menu(1);
		}
		int chosen=s->marked || (none && current==i);
		if (chosen || over) vk_soft_rect(ui.cv,0,VY(&ui,SCL(y)),SCL(w),SCL(50),SCL(10),chosen?C_HOVER:C_TILE);
		if (playing && !rendering && current==i) {
			motion.beat=y; motion.list_x=x; motion.list_w=w; motion.list_h=bottom-LIST_Y;
			motion.ground=chosen?C_HOVER:over?C_TILE:C_BG;
			beat(y);
		} else if (own<0 && category==ALBUMS && s->track) {          /* one album, one cover: its place is told instead */
			char number[16];
			snprintf(number,sizeof number,"%d",s->track%1000);
			text(x+7,y+7,36,36,number,14,C_TEXT2,1);
		} else cover(i,x+7,y+7,36);
		text(x+54,y,unit-8,under?30:50,s->title,15,current==i?C_LIGHT:C_TEXT,0);
		if (under) text(x+54,y+24,unit-8,22,s->artist,13,C_TEXT2,0);
		else {
			text(x+54+unit,y,unit-8,50,s->artist,14,C_TEXT2,0);
			if (own<0) text(x+54+2*unit,y,unit-8,50,s->album,14,C_TEXT2,0);
			else {
				struct track *t=track_of(own,i);
				int left=x+54+2*unit,hit=row(left-10,y+8,unit-6,34,0),over_it=vui_over(&ui,rect(left-10,y+8,unit-6,34));
				int set=t && t->sound && t->sound->on;
				if (set) sound_text(label,sizeof label,t->sound);
				else strcpy(label,over_it?"Edit sound":"Normal");
				text(left,y,unit-26,50,label,14,set?C_LIGHT:over_it?C_TEXT:C_OFF,0);
				if (hit && !carrying) { vui_scroll_end(&ui); edit_sound(i); return; }
			}
		}
		clock_text(length,y+13,s->duration);
		if (rated) stars(i,x+w-94,y+9,17,over);
	}
	/* In one's own order a song goes where it is let go. */
	if (carrying && own>=0 && sort_by==BY_OWN && !backwards && !rating && !*search && vui_over(&ui,rect(x,LIST_Y,w,bottom-LIST_Y))) {
		int slot=(ui.my-SCL(LIST_Y)+offset+SCL(26))/SCL(52);
		if (slot>nvisible) slot=nvisible;
		vk_rrect(ui.cv,VX(&ui,SCL(x+4)),VY(&ui,SCL(LIST_Y+52*slot-2)),SCL(w-8),SCL(2),SCL(1),C_LIGHT);
		if (ui.click) album_move(own,slot);
	}
	vui_scroll_end(&ui);
}

static int keep(int *items,int n,const int *now)
{
	int kept=0;
	for (int i=0;i<n;i++) if (now[song_of(items[i])]>=0) items[kept++]=item_of(now[song_of(items[i])],album_of(items[i]));
	return kept;
}

/* Takes songs out of the library (their files stay). What plays goes on unless it is one of them. */
static void drop_songs(const char *gone)
{
	static int now[TRACKS];
	int n=0,before=0;
	for (int i=0;i<lib.count;i++) now[i]=gone[i]?-1:n++;
	if (hearing.item>=0 && gone[song_of(hearing.item)]) {
		if (active && song_of(hearing.item)==current) hearing.seconds+=heard_now(0);
		settle();
	}
	if (current>=0 && gone[current]) transport(-1,0,0);
	else if (current>=0) current=now[current];
	if (hearing.item>=0) hearing.item=item_of(now[song_of(hearing.item)],album_of(hearing.item));
	for (int i=0;i<=cursor && i<order_count;i++) before+=gone[song_of(play_order[i])];
	cursor-=before;
	queued=keep(queue,queued,now);
	source_count=keep(source,source_count,now);
	order_count=keep(play_order,order_count,now);
	albums_renumber(now);
	library_drop(&lib,gone);
	memset(tried,0,sizeof tried);
	weigh_next=0;
	group=selected=anchor=carry=-1;
	npicked=carrying=0;
	if (reading>=0) reading=0;
	reset_covers();
	save();
	if (albums_changed) save_albums();
}

static void remove_picked(void)
{
	static char gone[TRACKS];
	char message[64];
	int n=npicked;
	memset(gone,0,sizeof gone);
	for (int i=0;i<n;i++) {
		if (!library_remember(&lib,picked[i])) { say("Not enough memory."); return; }
		gone[picked[i]]=1;
	}
	drop_songs(gone);
	snprintf(message,sizeof message,n==1?"Removed from the library. The file stays.":"Removed %d songs from the library. The files stay.",n);
	say(message);
}

/* Puts the picked songs at the front or the end of the queue. */
static void enqueue(int last)
{
	if (queued+npicked>TRACKS) { say("Queue full"); return; }
	if (!last) memmove(queue+npicked,queue,queued*sizeof *queue);
	for (int i=0;i<npicked;i++) queue[(last?queued:0)+i]=item_of(picked[i],picked_own);
	queued+=npicked;
	queue_scroll=0;
	char message[48];
	snprintf(message,sizeof message,npicked==1?"Added to queue":"Added %d songs to the queue",npicked);
	say(message);
}

/* A row of a menu. Play and Shuffle have their own signs. */
static int menu_row(int x,int y,int w,int icon,const char *label,int mixed,int enabled)
{
	if (icon!=VK_ICON_NONE) return vui_popup_row(&ui,rect(x,y,w,VUI_MENU_ROW),icon,label,-1,enabled);
	int hit=vui_row(&ui,rect(x,y,w,VUI_MENU_ROW),0,SCL(8));
	if (mixed) shuffle_sign(SCL(x+21),SCL(y+17),.8f*ui.s,C_TEXT);
	else play_sign(SCL(x+21),SCL(y+17),SCL(7),C_TEXT);
	vui_text(&ui,SCL(x+40),SCL(y),SCL(VUI_MENU_ROW),label,SCL(14),C_TEXT,VK_REGULAR,SCL(w-48));
	return hit;
}

static void menu(int w,int h)
{
	enum { PLAY, MIX, NEXT, LAST, SOUND, COPY, PASTE, MEMBERS, EDIT, FOLDER, LEAVE, REMOVE, NAME, PICTURE, DELETE };
	static const struct { const char *label; int icon; } items[]={{"Play",VK_ICON_NONE},{"Shuffle",VK_ICON_NONE},{"Play next",VK_ICON_NEXT},
		{"Add to queue",VK_ICON_LIST},{"Edit sound",VK_ICON_LEVELS},{"Copy sound",VK_ICON_COPY},{"Paste sound",VK_ICON_PASTE},
		{"Add to playlist or album",VK_ICON_PLUS},{"Edit info",VK_ICON_RENAME},{"Show in folder",VK_ICON_FOLDER},
		{"Remove from playlist",VK_ICON_MINUS},{"Remove from library",VK_ICON_TRASH},
		{"Rename",VK_ICON_RENAME},{"Choose cover",VK_ICON_IMAGE},{"Delete",VK_ICON_TRASH}};
	int choices=popup==2 || popup==3,listed=page==SONGS && playlist>=0,album=page==SONGS && own>=0;
	int what[12],rows=0,line=-1;                    /* the line is above this row */
#define ADD(i) (what[rows++]=(i))
	if (popup==2) rows=own>=0?10:9;
	else if (popup==3) rows=6;
	else if (popup==4) { ADD(PLAY); ADD(NEXT); ADD(LAST); ADD(MEMBERS); }
	else if (popup==5) {
		ADD(PLAY); ADD(MIX); ADD(LAST);
		line=rows;
		ADD(NAME);
		if (menu_own>=0) ADD(PICTURE);
		ADD(DELETE);
	} else {
		ADD(NEXT); ADD(LAST);
		if (album) { ADD(SOUND); ADD(COPY); ADD(PASTE); }
		ADD(MEMBERS); ADD(EDIT); ADD(FOLDER);
		line=rows;
		if (listed || album) ADD(LEAVE);
		ADD(REMOVE);
	}
#undef ADD
	int x=choices?choice_x:menu_x,y=choices?TOOLS_Y+40:menu_y,width=choices?190:240,height=12+rows*VUI_MENU_ROW+(line>=0?9:0);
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
			if (popup==2) sort_songs(i);
			else rating=i;
			offset=popup=0; redraw();
			return;
		}
		return;
	}
	struct track *one=popup==1 && album && npicked?track_of(own,picked[0]):NULL;
	for (int k=0;k<rows;k++) {
		int i=what[k],enabled=(npicked==1 || (i!=EDIT && i!=FOLDER && i!=SOUND && i!=COPY)) &&
			(i!=COPY || (one && one->sound)) && (i!=PASTE || has_copy);
		if (k==line) { vui_divider(&ui,SCL(x+12),SCL(y+4),SCL(width-24)); y+=9; }
		int hit=menu_row(x+6,y,width-12,items[i].icon,i==LEAVE && album?"Remove from album":items[i].label,i==MIX,popup==5 || enabled);
		y+=VUI_MENU_ROW;
		if (!hit || (popup!=5 && !npicked)) continue;
		if (popup==5) {
			popup=0;
			if (i==LAST) {
				pick_list(menu_list,menu_own);
				if (npicked) enqueue(1);
				else say("There is no song here.");
			} else {
				if (menu_own>=0 && (own!=menu_own || page!=SONGS)) open_own(menu_own);
				else if (menu_own<0 && (playlist!=menu_list || page!=SONGS)) view(menu_list);
				if (i==PLAY || i==MIX) play_all(i==MIX);
				else if (i==NAME) show(RENAME);
				else if (i==DELETE) show(DELETE_LIST);
				else { picking=ALBUM_PICTURE; browse(); }
			}
			redraw(); return;
		}
		struct song *s=&lib.songs[picked[0]];
		popup=0;
		if (i==PLAY) play_picked(group_name(picked[0]));
		else if (i==NEXT || i==LAST) enqueue(i==LAST);
		else if (i==SOUND) edit_sound(picked[0]);
		else if (i==COPY) { copied=*one->sound; has_copy=1; say("Sound copied. Paste it on other songs."); }
		else if (i==PASTE) {
			for (int j=0;j<npicked;j++) {
				struct track *t=track_of(own,picked[j]);
				if (t) set_sound(t,&copied);
			}
			album_done(own);
			say("Sound pasted.");
		} else if (i==MEMBERS) show(MEMBERSHIP);
		else if (i==EDIT) {
			selected=picked[0];
			strcpy(edit_title,s->title); strcpy(edit_artist,strcmp(s->artist,"Unknown artist")?s->artist:"");
			strcpy(edit_album,strcmp(s->album,"Unknown album")?s->album:"");
			snprintf(edit_cover,sizeof edit_cover,"%s",s->cover?s->cover:"");
			show(INFO);
		} else if (i==FOLDER) show_folder(s->path);
		else if (i==LEAVE) list_key(KEY_DELETE,0);
		else remove_picked();
		redraw(); return;
	}
}

static void queue_panel(int x,int w,int bottom)
{
	text(x,51,w-155,32,"Up next",18,C_TEXT,0);
	if (button(x+w-134,52,82,"Clear",0)) { queued=0; redraw(); }
	if (!order_count && current>=0) line_up();
	char from[340];
	snprintf(from,sizeof from,"Playing from: %s",origin);
	text(x,85,w,24,from,13,C_TEXT2,0);
	int total=queued+order_count-cursor-1,take=-1;
	enum { NOTHING, PLAY_IT, REMOVE_IT, MOVE_IT } act=NOTHING;
	if (!total) text(x,118,w,36,"End of list",14,C_TEXT2,0);
	vui_scroll_begin(&ui,rect(x,112,w,bottom-112),SCL(total*44),&queue_scroll);
	for (int i=queue_scroll/SCL(44);i<total && SCL(i*44)<queue_scroll+SCL(bottom-112);i++) {
		int y=112+i*44,id=song_of(i<queued?queue[i]:play_order[cursor+1+i-queued]),over=vui_over(&ui,rect(x,y,w,42));
		row(x,y,w,42,i==queue_drag);
		if (ui.press && over && ui.mx<SCL(x+w-38)) queue_drag=i;
		if (i<queued) text(x+8,y,32,42,"=",16,C_LIGHT,0);
		else cover(id,x+4,y+6,30);
		text(x+44,y,w-(over?86:48),42,lib.songs[id].title,14,i<queued?C_LIGHT:C_TEXT,0);
		if (row(x+w-36,y+6,30,30,0)) { take=i; act=REMOVE_IT; }
		if (over) vk_icon(ui.cv,VK_ICON_CLOSE,VX(&ui,SCL(x+w-29)),VY(&ui,SCL(y+13)),SCL(16),C_TEXT2);
	}
	vui_scroll_end(&ui);
	if (queue_drag>=0 && !ui.down) {
		int at=(ui.my+queue_scroll-SCL(112))/SCL(44);
		if (ui.click && queue_drag<total && vui_over(&ui,rect(x,112,w,bottom-112)) && at>=0 && at<total) {
			take=queue_drag;
			if (at==take) act=PLAY_IT;
			else if ((at<queued)==(take<queued)) act=MOVE_IT;        /* within the queue or within the list */
			if (act==MOVE_IT) {
				int *ids=take<queued?queue:play_order+cursor+1-queued,id=ids[take];
				if (at<take) memmove(ids+at+1,ids+at,(take-at)*sizeof *ids);
				else memmove(ids+take,ids+take+1,(at-take)*sizeof *ids);
				ids[at]=id;
			}
		}
		queue_drag=-1; redraw();
	}
	if (act==PLAY_IT || act==REMOVE_IT) {
		int id=take<queued?queue[take]:play_order[cursor+1+take-queued];
		if (take<queued) memmove(queue+take,queue+take+1,(--queued-take)*sizeof *queue);
		else if (act==PLAY_IT) cursor+=1+take-queued;
		else {
			int at=cursor+1+take-queued;
			memmove(play_order+at,play_order+at+1,(--order_count-at)*sizeof *play_order);
		}
		if (act==PLAY_IT) transport(id,0,1);
		redraw();
	}
	if (carrying && ui.click && vui_over(&ui,rect(x,48,w,bottom-48))) enqueue(1);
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
	} else if (kind==RANDOMIZE) shuffle_sign(cx,cy,s,color);
	else for (int i=-1;i<=1;i+=2) {
		LINE(-9*i,-6*i,8*i,-6*i); LINE(-9*i,-6*i,-9*i,i);
		LINE(5*i,-9*i,8*i,-6*i); LINE(5*i,-3*i,8*i,-6*i);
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
		int level=motion.wave[i]=levels[i];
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
	if (!small && s && row(84,y+15,name+8,57,0)) show_current();
	text(90,y+17,name,28,s?s->title:"V-Music",15,C_TEXT,0);
	text(90,y+46,name,24,s?s->artist:"",13,C_TEXT2,0);
	if (small) mid=w-124;
	if (transport_icon(mid-near,y+30,-1)) previous();
	if (transport_icon(mid,y+30,0)) toggle();
	if (transport_icon(mid+near,y+30,1)) step(1,1);
	if (small) return;
	if (tool_icon(mid-far,y+30,RANDOMIZE,shuffle,0,"Shuffle")) {
		shuffle^=1;
		if (source_count) arrange(now_item());       /* the list that plays, whatever is shown now */
		else line_up();
		redraw();
	}
	if (tool_icon(mid+far,y+30,REPEAT_MODE,repeat,0,repeat==2?"Repeat one":repeat?"Repeat all":"Repeat off")) {
		repeat=(repeat+1)%3; redraw();
	}
	timeline(w,y);
	int bands=adjusted(&knobs),eq=bands || knobs.preamp;
	int fx=speed!=100 || (!tape && pitch) || knobs.wet || knobs.bass || knobs.width!=100 || knobs.mono;
	char response[96]="Equalizer",effects[196]="Speed, pitch & effects",shift[40];
	if (eq || knobs.bypass) snprintf(response,sizeof response,"EQ%s • preamp %+g dB • %d adjusted bands",
		knobs.bypass?" bypassed":"",knobs.preamp*.1,bands);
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
	if (button(x+w-140,226,140,"Pick a cover",0)) { picking=SONG_PICTURE; browse(); return; }
	char details[192];
	int n=s->year?snprintf(details,sizeof details,"Year %d     ",s->year):0;
	if (s->track>=1000) n+=snprintf(details+n,sizeof details-n,"Disc %d     ",s->track/1000+1);
	if (s->track) n+=snprintf(details+n,sizeof details-n,"Track %d     ",s->track%1000);
	snprintf(details+n,sizeof details-n,"%s",s->genre);
	text(x+90,278,w-90,28,details,13,C_TEXT2,0);
	int project=music_project(s->path);          /* a V-Media song has no tags: the library keeps them */
	text(x+90,304,w-90,24,project?"V-Music keeps this for itself. The V-Media song stays as it is.":
	     "Saving changes the audio file. Without a picture its own cover stays.",13,C_TEXT2,0);
	if (button(x+90,344,140,project?"Save":"Save to file",1)) {
		for (int i=0;i<4;i++) if (strpbrk(values[i],"\r\n\t")) { say("Use single-line values."); return; }
		if (!edit_title[0]) { say("Enter a title."); return; }
		if (project) {
			struct vk_image *test=edit_cover[0]?file_cover(edit_cover,8):NULL;
			if (edit_cover[0] && !test) { say("Cannot read this picture. Choose a PNG or JPEG."); return; }
			if (test) vk_image_free(test);
			strcpy(s->title,edit_title);
			strcpy(s->artist,edit_artist[0]?edit_artist:"Unknown artist");
			strcpy(s->album,edit_album[0]?edit_album:"Unknown album");
			free(s->cover); s->cover=edit_cover[0]?strdup(edit_cover):NULL; s->edited=1;
			reset_covers(); save(); show(SONGS); say("Saved in V-Music.");
			return;
		}
		if (!save_tags(s,edit_title,edit_artist,edit_album,edit_cover)) {
			say("File unchanged. Check write access, format, free space and cover image."); return;
		}
		free(s->cover); s->cover=NULL; s->edited=s->tagged=0;
		read_tags(s);
		reset_covers(); save(); show(SONGS); say("File tags saved.");
	}
}

static int opened;                              /* the library is shown in a narrow window, which hides it at first */

/* The strip of the library's pages: the search, the switch for the library at the left, a way back and the page's name. */
static void strip(int width,int room)
{
	static const char *const names[]={[CREATE]="New playlist",[RENAME]="Rename playlist",[MEMBERSHIP]="Add to playlist or album",
		[DELETE_LIST]="Delete playlist",[LISTENING]="Listening",[IMPORT]="Add music",[CHOOSE]="Add songs",[SETTINGS]="Settings",[INFO]="Edit info"};
	int left=264,end=width-10,find=width<700?150:240;
	int list=page==SONGS || page==NOW;            /* (Now playing needs a wider window: the list stands in for it) */
	const char *name=names[page];
	if (picking) name="Pick a cover";
	else if (page==CREATE && naming_album) name="New album";
	else if (own>=0 && page==RENAME) name="Rename album";
	else if (own>=0 && page==DELETE_LIST) name="Delete album";
	if (list || page==CHOOSE) {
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
	if (!list || group>=0 || own>=0) {
		if (vui_icon(&ui,rect(260,8,32,32),VK_ICON_BACK,1)) {
			if (list) close_group();
			else cancel_page();
			list=page==SONGS || page==NOW;
		}
		left+=36;
	}
	if (end-left>40) text(left,0,end-left,LOOK_TOP,!list?name:own>=0?albums[own].name:group>=0?group_name(group):playlist>=0?lib.names[playlist]:categories[category],15,C_TEXT,0);
}

/* The drawing is run more than once for a picture (vwin_page): what goes on by itself is looked at once. */
static void new_picture(void)
{
	static long long last;
	if (last==vwin_picture_ms()) return;
	last=vwin_picture_ms();
	hear();
	for (int i=0;i<24;i++) levels[i]=spectrum[i];
	cover_picture++; cover_spent=0;
}

static void draw(struct vwin *w,struct vk_canvas *cv)
{
	new_picture();
	if (playing && active) engine.follow=goes_on();
	vui_begin(&ui,cv);
	int width=w->w/ui.s,height=w->h/ui.s,bottom=height-120;
	/* mini: only the player, there is no room above it. small: too narrow for all of the player's buttons. */
	int mini=height<340,small=mini || width<640,record=page==NOW && !small,side=0;
	if (record) {
		glow_set(cv->w,SCL(height-96));
		glow_box(cv,0,0,0,0,cv->w,cv->h);
	} else vk_fill(cv,C_BG);
	covers_left=0;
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
		if (vui_icon(&ui,rect(224,8,32,32),VK_ICON_BACK,1)) { show(SONGS); vui_end(&ui); return; }      /* (one more picture comes) */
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
			else if (page==LISTENING) listening_page(x,w,bottom);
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
		char status[256];
		snprintf(status,sizeof status,"%s",notice);
		if (reading>=0 && read_count) snprintf(status,sizeof status,"Reading tags: %d of %d songs",reading,lib.count);
		else if (!*notice && weighing && page==SETTINGS) strcpy(status,"Measuring how loud your songs are...");
		else if (!*notice && page==SONGS && nvisible) {
			long long minutes=(visible_time/1000000+30)/60;
			int n=snprintf(status,sizeof status,nvisible==1?"1 song":"%d songs",nvisible);
			if (minutes>=60) n+=snprintf(status+n,sizeof status-n,", %lld h",minutes/60);
			snprintf(status+n,sizeof status-n,"%s%lld min",minutes>=60?" ":", ",minutes%60);
		}
		text(side+20,bottom,width-side-40,24,dirty?"Changes not saved. Check storage.":rendering?"Starting playback...":status,12,dirty?C_DANGER:C_TEXT2,0);
	}
	player(width,height,small);
	if (overlay) {
		ui.click=click; ui.press=press; ui.down=down; ui.rclick=rclick;
		if (mini) popup=0;
		else menu(width-(drawer && (popup==2 || popup==3)?380:0),height);
	}
	if (carrying) {
		char what[32];
		snprintf(what,sizeof what,npicked==1?"1 song":"%d songs",npicked);
		int w=vk_text_width(ui.font,VK_REGULAR,SCL(13),what)+SCL(20);
		vk_rrect(cv,ui.mx+SCL(12),ui.my+SCL(8),w,SCL(28),SCL(8),C_ACCENT);
		vui_text(&ui,ui.mx+SCL(22),ui.my+SCL(8),SCL(28),what,SCL(13),C_TEXT,VK_REGULAR,w);
		if (!ui.down) { carrying=0; carry=-1; redraw(); }
	}
	vui_end(&ui);
	if (covers_left && !covers_asked) covers_asked=write(work[1],"",1)==1;
	seen();
}

/* A picture of only what moves by itself while a song plays: the record or the bars beside the song, the spectrum and
   the time played. The rest of the window stays as draw() left it. */
static int moving(struct vwin *w,struct vk_canvas *cv)
{
	int width=w->w/ui.s,y=w->h/ui.s-96;
	hear();
	if (!motion.ready || popup || dragging || ui.down || ui.click || ui.press || ui.rclick || ui.nkeys || ui.scroll ||
	    ui.recoil.peak || rendering!=motion.starting || lyric_now()!=motion.line) return 0;
	ui.cv=cv;
	if (motion.radius) draw_vinyl(motion.record_x,motion.record_y,motion.radius,0);
	if (motion.beat) {
		vui_scroll_part(&ui,rect(motion.list_x,LIST_Y,motion.list_w,motion.list_h),0,cv->h,offset);
		beat(motion.beat);
		vui_scroll_end(&ui);
		int top=SCL(motion.beat+13)-offset,end=top+SCL(24);
		if (top<SCL(LIST_Y)) top=SCL(LIST_Y);
		if (end>SCL(LIST_Y+motion.list_h)) end=SCL(LIST_Y+motion.list_h);
		vwin_touched_box(w,SCL(motion.list_x+12),top,SCL(28),end-top);
	}
	int same=1;
	for (int i=0;i<24;i++) { levels[i]=spectrum[i]; same&=motion.wave[i]==levels[i]; }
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
	seen();
	return 1;
}
