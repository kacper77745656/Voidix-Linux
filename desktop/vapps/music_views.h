static void cover(int id,int x,int y,int size)
{
	int d=SCL(size),left=VX(&ui,SCL(x)),top=VY(&ui,SCL(y));
	struct vk_image *im=artwork(id);
	if (!im) {
		vk_rrect(ui.cv,left,top,d,d,d/8,VK_RGB(0x243755));
		vk_circle(ui.cv,left+d*.5,top+d*.5,d*.35,VK_RGB(0x101b30));
		vk_circle(ui.cv,left+d*.5,top+d*.5,d*.13,VK_RGB(0x80b8ef));
		return;
	}
	for (int j=0;j<d;j++) {
		if (top+j<0 || top+j>=ui.cv->h) continue;
		uint32_t *line=vk_row(ui.cv,top+j);
		for (int i=0;i<d;i++) if (left+i>=0 && left+i<ui.cv->w)
			line[left+i]=im->pix[(j*im->h/d)*im->w+i*im->w/d];
	}
}

static void library_icon(int kind,int y,uint32_t color)
{
	int x=VX(&ui,SCL(28)),cy=VY(&ui,SCL(y+15)),s=ui.s;
	if (kind==FAVOURITES || kind==RATED) {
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
	vk_rrect(ui.cv,0,SCL(48),SCL(188),SCL(bottom-48),0,VK_RGB(0x162338));
	if (button(12,56,164,"+ Add music",1)) browse();
	int height=bottom-184;
	vui_scroll_begin(&ui,rect(8,98,172,height),SCL(318+lib.nlists*32),&side_scroll);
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
	vui_field(&ui,rect(x,98,w-182,36),search,sizeof search,0,"Search title, artist or album");
	if (strcmp(before,search)) offset=0;
	char sort[64];
	snprintf(sort,sizeof sort,"%s   ·   %s",sorts[sort_by],rating?"Filtered":"Sort / filter");
	if (button(x+w-174,99,174,sort,0)) { popup=2; redraw(); }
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
		if (selected==i || (selected<0 && current==i))
			vk_rrect(ui.cv,0,VY(&ui,SCL(y)),SCL(w),SCL(50),SCL(7),VK_RGB(0x233650));
		if (row(x,y,w-98,50,0)) {
			selected=i;
			if (last==i && ui.win->ev_time-clicked<420) { transport(i,0,1); last=-1; }
			else { last=i; clicked=ui.win->ev_time; }
			redraw();
		}
		if (ui.rclick && vui_over(&ui,rect(x,y,w,50))) song_menu(i);
		cover(i,x+7,y+7,36);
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
	order_count=0;
	library_remove(&lib,selected);
	group=selected=-1;
	reset_covers();
	save();
}

static void menu(int w,int h)
{
	int sort=popup==2;
	int x=sort?w-352:menu_x,y=sort?136:menu_y;
	int width=sort?334:212,height=sort?276:236;
	if (x>w-width-8) x=w-width-8;
	if (y>h-height-8) y=h-height-8;
	struct vui_rect area=rect(x,y,width,height);
	vk_rrect_border(ui.cv,area.x,area.y,area.w,area.h,SCL(10),ui.s,C_PANEL,C_BORDER);
	if (ui.press && !vui_over(&ui,area)) { popup=0; redraw(); return; }
	if (sort) {
		const char *names[]={"Title","Artist","Album","Date added","Rating","Plays","Last played"};
		for (int i=0;i<7;i++) if (button(x+8,y+9+i*37,154,names[i],sort_by==i)) {
			sort_by=i; offset=popup=0; redraw();
		}
		for (int i=0;i<=5;i++) {
			char filter[40]="All ratings";
			if (i) snprintf(filter,sizeof filter,"%d stars or more",i);
			if (button(x+170,y+9+i*37,154,filter,rating==i)) { rating=i; offset=popup=0; redraw(); }
		}
		return;
	}
	const char *labels[]={"Play next","Add to queue","Add to playlist","Edit info","Show in folder","Remove from library"};
	for (int i=0;i<6;i++) if (button(x+8,y+8+i*37,196,labels[i],i==5?2:0)) {
		struct song *s=&lib.songs[selected];
		popup=0;
		if (i<=1) {
			if (queued==TRACKS) { say("Queue full"); return; }
			if (!i) memmove(queue+1,queue,queued*sizeof *queue);
			queue[i?queued:0]=selected;
			queued++;
			say("Added to queue");
		} else if (i==2) show(MEMBERSHIP);
		else if (i==3) {
			strcpy(edit_title,s->title); strcpy(edit_artist,s->artist); strcpy(edit_album,s->album);
			snprintf(edit_cover,sizeof edit_cover,"%s",s->cover?s->cover:"");
			show(INFO);
		} else if (i==4) show_folder(s->path);
		else remove_song();
		redraw(); return;
	}
}

static void queue_panel(int x,int w,int bottom)
{
	text(x,65,w-100,36,"Up next",19,C_TEXT,0);
	if (button(x+w-88,65,88,"Clear",0)) { queued=0; redraw(); }
	if (!queued) text(x,118,w,36,"Queue is empty",14,C_TEXT2,0);
	vui_scroll_begin(&ui,rect(x,112,w,bottom-112),SCL(queued*44),&queue_scroll);
	for (int i=queue_scroll/SCL(44);i<queued && SCL(i*44)<queue_scroll+SCL(bottom-112);i++) {
		int y=112+i*44;
		row(x,y,w,42,i==queue_drag);
		if (ui.press && vui_over(&ui,rect(x,y,w,42))) queue_drag=i;
		text(x+8,y,32,42,"=",16,C_TEXT2,0);
		text(x+40,y,w-48,42,lib.songs[queue[i]].title,14,C_TEXT,0);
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
	uint32_t color=direction?C_TEXT:VK_RGB(0x102039);
	if (!direction) vk_circle(ui.cv,cx,cy,21*s,VK_RGB(0x94caff));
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

static void player(int w,int h,int mini)
{
	int y=h-96,mid=w/2;
	vk_rrect(ui.cv,0,SCL(y),SCL(w),SCL(96),0,VK_RGB(0x142239));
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
	if (button(mid-198,y+13,82,"Shuffle",shuffle)) { shuffle^=1; redraw(); }
	const char *modes[]={"Repeat","All","One"};
	if (button(mid+116,y+13,82,modes[repeat],repeat!=0)) { repeat=(repeat+1)%3; redraw(); }
	clock_text(183,y+60,position);
	clock_text(w-243,y+60,duration);
	int span=w-492;
	int played=duration?fmin(span,span*(double)position/duration):0;
	vk_rrect(ui.cv,SCL(246),SCL(y+70),SCL(span),SCL(4),SCL(2),C_BORDER);
	vk_rrect(ui.cv,SCL(246),SCL(y+70),SCL(played),SCL(4),SCL(2),C_LIGHT);
	vk_circle(ui.cv,SCL(246+played),SCL(y+72),SCL(5),C_TEXT);
	if (button(w-218,y+13,68,"Queue",page==QUEUE)) show(page==QUEUE?SONGS:QUEUE);
	if (button(w-148,y+13,42,"EQ",page==EQUALIZER)) show(page==EQUALIZER?SONGS:EQUALIZER);
	if (button(w-101,y+13,96,"Speed / pitch",page==SPEED)) show(page==SPEED?SONGS:SPEED);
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
	if (button(132,308,156,"Save to library",1)) {
		for (int i=0;i<4;i++) if (strpbrk(values[i],"\r\n\t")) { say("Use single-line values."); return; }
		if (!edit_title[0]) { say("Enter a title."); return; }
		if (*edit_cover) {
			struct vk_image *pic=file_cover(edit_cover);
			if (!pic) { say("Choose an accessible PNG or JPEG."); return; }
			vk_image_free(pic);
		}
		struct song *s=&lib.songs[selected];
		char *path=*edit_cover?strdup(edit_cover):NULL;
		if (*edit_cover && !path) { say("Out of memory."); return; }
		free(s->cover); s->cover=path;
		strcpy(s->title,edit_title); strcpy(s->artist,edit_artist); strcpy(s->album,edit_album);
		s->edited=1;
		reset_covers(); save(); show(SONGS);
	}
}

static void draw(struct vwin *w,struct vk_canvas *cv)
{
	vui_begin(&ui,cv);
	int width=w->w/ui.s,height=w->h/ui.s,bottom=height-120;
	int mini=width<850 || height<500;
	vk_fill(cv,VK_RGB(0x101a2b));
	int click=ui.click,press=ui.press,down=ui.down,rclick=ui.rclick,overlay=popup;
	if (overlay) ui.click=ui.press=ui.down=ui.rclick=0;
	vui_top_row(&ui,rect(0,0,width,LOOK_TOP));
	text(LOOK_DOTS_W+6,0,120,LOOK_TOP,"V-Music",16,C_TEXT,0);
	if (page!=NOW || mini) spectrum_on=0;
	if (!mini) {
		if (page==SONGS) {
			if (row(188,7,42,34,0)) { collapsed^=1; redraw(); }
			vk_rrect_border(cv,SCL(198),SCL(16),SCL(21),SCL(16),SCL(4),SCL(1.5),0,C_TEXT2);
			vk_rrect(cv,SCL(204),SCL(17),SCL(1.5),SCL(14),0,collapsed?C_TEXT2:C_LIGHT);
			if (!collapsed) sidebar(bottom);
			int x=collapsed?22:208;
			song_list(x,width-x-18,bottom);
		} else if (page==QUEUE || page==NOW || page==INFO || page==SETTINGS || page==EQUALIZER || page==SPEED) {
			if (button(width-108,7,90,"Back",0)) show(SONGS);
			if (page==QUEUE) queue_panel(24,width-48,bottom);
			else if (page==NOW) {
				static int visual;
				if (button(195,7,120,"Spectrum",visual)) { visual^=1; redraw(); }
				spectrum_on=visual;
				int radius=fmin(width/4-30,(bottom-136)/2);
				vinyl(width/4,66+radius,radius,position*3.49e-6,duration?(double)position/duration:0);
				queue_panel(width/2,width/2-24,bottom-(visual?60:0));
				if (visual && playing) {
					int size=(width/2-26)/24;
					for (int i=0;i<24;i++) {
						int level=spectrum[i];
						vk_rrect(ui.cv,SCL(width/2+i*size),SCL(bottom-level),SCL(size-4),
						         SCL(level),SCL(2),VK_RGB(0x68b7f6));
					}
				}
				lyrics(width/2,bottom);
			} else if (page==INFO) info_page(width);
			else tools_page(width,bottom);
		} else panel(width,bottom);
		text(20,bottom,width-40,24,dirty?"Changes not saved. Check storage.":notice,12,dirty?C_DANGER:C_TEXT2,0);
	}
	player(width,height,mini);
	if (overlay) {
		ui.click=click; ui.press=press; ui.down=down; ui.rclick=rclick;
		if (mini) popup=0;
		else menu(width,height);
	}
	vui_end(&ui);
}
