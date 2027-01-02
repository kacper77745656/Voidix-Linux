/* The page about the listening history (music_history.h): how much in a week, a month, a year or ever, a column for each
 * day or month, and the songs by plays or one after the other. */
static void time_text(char *out,size_t size,int64_t ms)
{
	long long s=ms/1000;
	if (s<60) snprintf(out,size,"%lld s",s);
	else if (s<3600) snprintf(out,size,"%lld min",s/60);
	else if (s%3600<60) snprintf(out,size,"%lld h",s/3600);
	else snprintf(out,size,"%lld h %lld min",s/3600,s/60%60);
}

/* 1234567 as 1,234,567 */
static void count_text(char *out,size_t size,long long n)
{
	if (n<1000) snprintf(out,size,"%lld",n);
	else if (n<1000000) snprintf(out,size,"%lld,%03lld",n/1000,n%1000);
	else snprintf(out,size,"%lld,%03lld,%03lld",n/1000000,n/1000%1000,n%1000);
}

static void tenths(char *out,size_t size,double n)
{
	if (n>=100) count_text(out,size,llround(n));
	else snprintf(out,size,"%.1f",n);
}

static void bar_name(char *out,size_t size,int i,int whole)
{
	time_t at=sums.edge[i+1]-1;
	struct tm t;
	localtime_r(&at,&t);
	int months=sums.edge[i+1]-sums.edge[i]>10*86400,years=period==EVER && sums.edge[sums.bars]-sums.edge[sums.bars-1]>40*86400;
	strftime(out,size,years?"%Y":months?whole?"%B":"%b":whole?"%A %e %B":period==WEEK?"%a":"%e",&t);
	if (!whole) memmove(out,out+strspn(out," "),strlen(out+strspn(out," "))+1);
}

/* Ends at `right`. */
static void text_to(int right,int y,int height,const char *str,int size,uint32_t col)
{
	int wide=vk_text_width(ui.font,VK_REGULAR,SCL(size),str);
	vui_text(&ui,SCL(right)-wide,SCL(y),SCL(height),str,SCL(size),col,VK_REGULAR,wide+SCL(4));
}

/* One colour and a label on the highest column. The one under the pointer is told at the top right, `above` the columns. */
static void columns(int x,int y,int w,int h,int above)
{
	int cell=w/sums.bars,wide=fmin(40,cell-(cell>12?6:2)),over=-1,left=x+(w-cell*sums.bars)/2;
	char value[64],label[128],name[48];
	vk_rrect(ui.cv,VX(&ui,SCL(x)),VY(&ui,SCL(y+h)),SCL(w),1,0,C_BORDER);
	for (int i=0;i<sums.bars;i++) {
		int l=left+i*cell;
		row(l,y-22,cell,h+44,0);
		if (vui_over(&ui,rect(l,y-22,cell,h+44))) over=i;
		double part=sums.bar[sums.peak]?(double)sums.bar[i]/sums.bar[sums.peak]:0;
		int tall=sums.bar[i]?fmax(3,part*h):0,round=tall<8?1:4;
		uint32_t colour=over==i?C_TEXT:C_LIGHT;
		if (tall) {
			vk_rrect(ui.cv,VX(&ui,SCL(l)+SCL(cell-wide)/2),VY(&ui,SCL(y+h-tall)),SCL(wide),SCL(tall),SCL(round),colour);
			vk_rrect(ui.cv,VX(&ui,SCL(l)+SCL(cell-wide)/2),VY(&ui,SCL(y+h-tall+round)),SCL(wide),SCL(tall-round),0,colour);
		}
		if (period==MONTH && i%7) continue;
		bar_name(name,sizeof name,i,0);
		text(l-12,y+h+3,cell+24,20,name,12,C_TEXT2,1);
	}
	if (!sums.bar[sums.peak]) return;
	if (over>=0) {
		if (sums.bar[over]) time_text(value,sizeof value,sums.bar[over]);
		else strcpy(value,"nothing");
		bar_name(name,sizeof name,over,1);
		snprintf(label,sizeof label,"%s: %s",name,value);
		text_to(x+w,above,24,label,13,C_TEXT);
	}
	time_text(value,sizeof value,sums.bar[sums.peak]);
	int wide_label=vk_text_width(ui.font,VK_REGULAR,SCL(12),value)/ui.s+8,at=left+sums.peak*cell+cell/2-wide_label/2;
	text(fmax(x,fmin(at,x+w-wide_label)),y-20,wide_label,18,value,12,C_TEXT,1);
}

/* Plays these songs of the page from `id` on. */
static void play_these(int id)
{
	int n=history_view?sums.nrows:sums.ntop;
	static char in[TRACKS];
	memset(in,0,sizeof in);
	source_count=0;
	for (int i=0;i<n;i++) {
		if (history_view && sums.rows[i]<0) continue;
		int song=library_find(&lib,known[history_view?heard[sums.rows[i]].who:sums.top[i].who].path);
		if (song<0 || in[song]) continue;
		in[song]=1;
		source[source_count++]=song;
	}
	strcpy(origin,history_view?"History":"Most played");
	arrange(id);
	transport(id,0,1);
}

static void open_menu(int kind);
static void cover(int id,int x,int y,int size);

static void listening_page(int x,int w,int bottom)
{
	static const char *const periods[]={"Week","Month","Year","All time"},*const views[]={"Most played","History"};
	static const char *const units[]={"minutes","hours","days","plays","songs"};
	enum { TOP=56, HEAD=378, ROW=50 };
	static int last_id=-1;
	static uint32_t clicked;
	add_up();
	int count=history_view?sums.nrows:sums.ntop;
	vui_scroll_begin(&ui,rect(x-8,TOP,w+16,bottom-TOP),SCL(HEAD+(count?count:1)*ROW+8),&offset);
	int y=TOP+4,choice=vui_choice(&ui,rect(x,y,fmin(330,w-(period==EVER?0:190)),34),periods,4,period,1,C_TILE);
	if (choice>=0) { period=choice; periods_back=offset=0; redraw(); }
	if (period!=EVER) {
		if (vui_icon(&ui,rect(x+w-184,y+1,30,32),VK_ICON_LEFT,sums.first && sums.edge[0]>sums.first)) { periods_back++; redraw(); }
		text(x+w-154,y,124,34,sums.name,13,C_TEXT,1);
		if (vui_icon(&ui,rect(x+w-30,y+1,30,32),VK_ICON_RIGHT,periods_back>0)) { periods_back--; redraw(); }
	}
	y+=48;
	vui_card(&ui,rect(x,y,w,82));
	char number[5][32],line[160],note[96];
	double minutes=sums.ms/60000.;
	count_text(number[0],32,llround(minutes)); tenths(number[1],32,minutes/60); tenths(number[2],32,minutes/1440);
	count_text(number[3],32,sums.plays); count_text(number[4],32,sums.songs);
	for (int i=0;i<5;i++) {
		int cell=w/5;
		text(x+i*cell,y+14,cell,32,number[i],22,C_TEXT,1);
		text(x+i*cell,y+46,cell,22,units[i],13,C_TEXT2,1);
	}
	y+=94;
	vui_card(&ui,rect(x,y,w,176));
	const char *const was[]={"The week before","The month before","The year before"};
	*line=0;
	if (period==EVER) {
		time_t at=sums.first;
		struct tm t;
		localtime_r(&at,&t);
		strftime(note,sizeof note,"%e %B %Y",&t);
		if (sums.first) snprintf(line,sizeof line,"Time is counted since %s",note+strspn(note," "));
	} else if (sums.before) {
		time_text(note,sizeof note,sums.before);
		snprintf(line,sizeof line,"%s: %s",was[period],note);
	}
	text(x+16,y+8,w-32,24,line,13,C_TEXT2,0);
	columns(x+16,y+58,w-32,88,y+8);
	y+=188;
	choice=vui_choice(&ui,rect(x,y,240,34),views,2,history_view,1,C_TILE);
	if (choice>=0) { history_view=choice; offset=0; redraw(); }
	y=TOP+HEAD;
	if (!count) text(x,y,w,40,sums.first?"Nothing in this time.":"Songs show up here once you have listened to them.",14,C_TEXT2,0);
	int from=(offset-SCL(HEAD))/SCL(ROW);
	for (int i=from<0?0:from;i<count && SCL(HEAD+i*ROW)<offset+SCL(bottom-TOP);i++) {
		int top=y+i*ROW,entry=history_view?sums.rows[i]:0;
		struct tm t;
		if (entry<0) {
			time_t at=heard[-1-entry].at,today=time(NULL);
			localtime_r(&today,&t);
			int64_t start=day_from(t,0,0),day=day_from(t,0,-1);
			localtime_r(&at,&t);
			if (at>=start) strcpy(note,"Today");
			else if (at>=day) strcpy(note,"Yesterday");
			else strftime(note,sizeof note,"%A %e %B %Y",&t);
			vui_text(&ui,SCL(x),SCL(top+14),SCL(30),note,SCL(14),C_TEXT2,VK_SEMIBOLD,SCL(w));
			continue;
		}
		const struct heard *h=history_view?heard+entry:NULL;
		const struct known *k=known+(h?h->who:sums.top[i].who);
		int id=library_find(&lib,k->path),over=vui_over(&ui,rect(x-6,top,w+12,ROW-2)),end=x+w-(h?64:170);
		if (row(x-6,top,w+12,ROW-2,0) && id>=0) {
			if (last_id==id && ui.win->ev_time-clicked<420) { play_these(id); last_id=-1; }
			else { last_id=id; clicked=ui.win->ev_time; }
		}
		if (ui.rclick && over && id>=0) { picked[0]=selected=id; npicked=1; picked_own=-1; open_menu(1); }
		if (h) {
			time_t at=h->at;
			localtime_r(&at,&t);
			strftime(note,sizeof note,"%H:%M",&t);
		} else snprintf(note,sizeof note,"%d",i+1);
		text(x,top,44,ROW-2,note,13,C_TEXT2,!h);
		if (id>=0) cover(id,x+50,top+6,36);
		else vk_rrect(ui.cv,VX(&ui,SCL(x+50)),VY(&ui,SCL(top+6)),SCL(36),SCL(36),SCL(5),C_TILE);
		text(x+98,top+3,end-x-106,24,id>=0?lib.songs[id].title:k->title,15,id>=0 && id==current?C_LIGHT:C_TEXT,0);
		text(x+98,top+24,end-x-106,20,id>=0?lib.songs[id].artist:k->artist,13,C_TEXT2,0);
		if (!h) {
			snprintf(note,sizeof note,sums.top[i].plays==1?"1 play":"%d plays",sums.top[i].plays);
			text_to(x+w-94,top,ROW-2,note,14,C_TEXT);
		}
		time_text(note,sizeof note,h?h->ms:sums.top[i].ms);
		if (h || sums.top[i].ms) text_to(x+w-4,top,ROW-2,note,13,C_TEXT2);
	}
	vui_scroll_end(&ui);
}
