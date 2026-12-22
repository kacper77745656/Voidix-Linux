enum { SIMPLE_EQ, GRAPHIC_EQ, PARAMETRIC_EQ };
static int eq_view;
static int *held,*last_control;
static uint32_t last_press;

static int grab(int *value,struct vui_rect area,int neutral)
{
	if (!ui.down && held==value) held=NULL;
	if (ui.press && vui_over(&ui,area)) {
		uint32_t now=ui.win->ev_time;
		if (last_control==value && now-last_press<400) {
			held=last_control=NULL; *value=neutral; return -1;
		}
		last_press=now; last_control=held=value;
	}
	return held==value;
}

static int slider(int x,int y,int w,const char *name,int *value,int min,int max,int neutral,int enabled)
{
	struct vui_rect r=rect(x+116,y,w-116,32);
	text(x,y,116,32,name,13,enabled?C_TEXT:C_OFF,0);
	if (!enabled) {
		vk_rrect(ui.cv,VX(&ui,r.x)+SCL(8),VY(&ui,r.y)+SCL(14),r.w-SCL(16),SCL(4),SCL(2),C_BORDER);
		return 0;
	}
	int state=grab(value,r,neutral),v=*value-min;
	int changed=vui_slider(&ui,r,&v,max-min);
	if (state<0) ui.active=-1;
	if (state>0) {
		int track=r.w-SCL(16);
		int next=min+lround(fmin(1,fmax(0,(ui.mx-r.x-SCL(8))/(double)track))*(max-min));
		changed=next!=*value;
		*value=next;
	}
	return state<0 || (state>0 && changed);
}

static int switch_control(int x,int y,const char *label,int *on,int enabled)
{
	text(x,y,118,28,label,13,enabled?C_TEXT:C_OFF,0);
	if (!vui_toggle(&ui,SCL(x+119),SCL(y+2),*on,enabled)) return 0;
	*on^=1; redraw(); return 1;
}

/* The first eleven EQ numbers also read the original graphic-only file. */
static int own_settings(int eq,int load)
{
	char path[PATH_MAX+32],temp[PATH_MAX+48];
	snprintf(path,sizeof path,"%s.%s",lib.path,eq?"eq":"speed");
	int *fields[40],lo[37],hi[37],n=0,values[37];
#define FIELD(p,a,b) do { fields[n]=&(p); lo[n]=(a); hi[n++]=(b); } while (0)
	if (eq) {
		for (int i=0;i<10;i++) FIELD(knobs.gain[i],-12,12);
		FIELD(knobs.preamp,-12,12);
		FIELD(knobs.bypass,0,1);
		FIELD(knobs.count,0,8);
		for (int i=0;i<8;i++) {
			FIELD(knobs.peaks[i].hz,20,20000);
			FIELD(knobs.peaks[i].gain,-12,12);
			FIELD(knobs.peaks[i].q,1,120);
		}
	} else {
		FIELD(speed,50,200); FIELD(pitch,-12,12); FIELD(tape,0,1);
		FIELD(knobs.wet,0,100); FIELD(knobs.room,0,100); FIELD(knobs.bass,0,12);
		FIELD(knobs.width,0,200); FIELD(knobs.mono,0,1);
		FIELD(quality,0,1); FIELD(formants,0,1);
	}
#undef FIELD
	if (load) {
		FILE *f=fopen(path,"r");
		int ok=!!f;
		for (int i=0;i<n && ok;i++) {
			int got=fscanf(f,"%d",&values[i]);
			if (eq && i==11 && got==EOF) { values[11]=values[12]=0; n=13; break; }
			ok=got==1 && values[i]>=lo[i] && values[i]<=hi[i];
			if (eq && i==12 && ok) n=13+3*values[i];
		}
		int tone[3]={0};
		if (eq && ok) {
			for (int i=0;i<3;i++) {
				int got=fscanf(f,"%d",tone+i);
				if (!i && got==EOF) break; /* Older preset */
				if (got!=1 || tone[i]<-12 || tone[i]>12) { ok=0; break; }
			}
		}
		if (f) fclose(f);
		if (!ok) { say("No valid saved settings for this panel."); return 0; }
		for (int i=0;i<n;i++) *fields[i]=values[i];
		if (eq) memcpy(knobs.tone,tone,sizeof tone);
		say("Settings loaded."); return 1;
	}
	if (eq) {
		n=13+knobs.count*3;
		for (int i=0;i<3;i++) fields[n++]=knobs.tone+i;
	}
	snprintf(temp,sizeof temp,"%s.XXXXXX",path);
	int fd=mkstemp(temp),ok=fd>=0;
	for (int i=0;i<n && ok;i++) ok=dprintf(fd,"%d\n",*fields[i])>0;
	if (fd>=0) {
		if (fsync(fd) || !ok) ok=0;
		if (close(fd) || !ok || rename(temp,path)) { unlink(temp); ok=0; }
	}
	say(ok?"Settings saved.":"Could not save settings.");
	return 0;
}

/* How the window was left: the volume, the order and the playback settings, and with `song` the song and its place. */
static void own_state(int load,int song)
{
	char path[PATH_MAX+32],temp[PATH_MAX+48],line[PATH_MAX+2];
	int *fields[]={&volume,&shuffle,&repeat,&crossfade,&knobs.normalize};
	static const int most[]={100,1,2,12,1};
	snprintf(path,sizeof path,"%s.state",lib.path);
	if (!load) {
		snprintf(temp,sizeof temp,"%s.XXXXXX",path);
		int fd=writable?mkstemp(temp):-1;
		if (fd<0) return;
		int ok=1;
		for (int i=0;i<5;i++) ok&=dprintf(fd,"%d\n",*fields[i])>0;
		ok&=dprintf(fd,"%lld\n%s\n",current<0?0LL:(long long)position,current<0?"":lib.songs[current].path)>0;
		if (close(fd) || !ok || rename(temp,path)) unlink(temp);
		return;
	}
	FILE *f=fopen(path,"r");
	if (!f) return;
	int values[5],ok=1;
	long long at;
	for (int i=0;i<5 && ok;i++) ok=fscanf(f,"%d",values+i)==1 && values[i]>=0 && values[i]<=most[i];
	ok=ok && fscanf(f,"%lld\n",&at)==1 && at>=0;
	if (ok) for (int i=0;i<5;i++) *fields[i]=values[i];
	if (ok && song && fgets(line,sizeof line,f)) {
		line[strcspn(line,"\n")]=0;
		int id=*line?library_find(&lib,line):-1;
		if (id>=0) transport(id,at<lib.songs[id].duration?at:0,0);
	}
	fclose(f);
	change_volume();
}

static void vertical(int x,int y,int *value,const char *name)
{
	int old=*value;
	int state=grab(value,rect(x-13,y-8,26,136),0);
	if (state>0) *value=fmax(-12,fmin(12,round(12-(ui.my-ui.shy-SCL(y))/(5.*ui.s))));
	if (old!=*value) change_volume();
	int cx=VX(&ui,SCL(x)),cy=VY(&ui,SCL(y+60));
	vk_rrect(ui.cv,cx-SCL(2),cy-SCL(60),SCL(4),SCL(120),SCL(2),C_TILE);
	vk_line(ui.cv,cx-SCL(6),cy,cx+SCL(6),cy,ui.s,C_BORDER);
	if (*value) vk_line(ui.cv,cx,cy,cx,cy-SCL(*value*5),SCL(4),C_LIGHT);
	vk_circle(ui.cv,cx,cy-SCL(*value*5),SCL(7),state?C_LIGHT:C_TEXT);
	char db[16];
	snprintf(db,sizeof db,"%d",*value);
	text(x-14,y+130,28,18,db,12,C_TEXT,1);
	text(x-15,y+148,30,18,name,11,C_TEXT2,1);
}

static int frequency_x(int hz)
{
	return lround(278*log(hz/20.)/log(1000.));
}

static void equalizer(int x)
{
	static const char *views[]={"Simple","Graphic","Parametric"};
	int view=vui_choice(&ui,rect(x,100,346,34),views,3,eq_view,1,C_TILE);
	if (view>=0) { eq_view=view; tools_scroll=0; redraw(); }
	if (switch_control(x,140,"Bypass EQ",&knobs.bypass,1)) change_volume();
	if (eq_view==SIMPLE_EQ) {
		static const char *names[]={"Bass","Mid","Treble","Preamp"};
		for (int i=0;i<4;i++) {
			int *value=i<3?knobs.tone+i:&knobs.preamp;
			char label[48];
			snprintf(label,sizeof label,"%s  %+d dB",names[i],*value);
			if (slider(x,185+i*45,346,label,value,-12,12,0,1)) change_volume();
		}
		return;
	}
	int start=x+55,mid=253,left=VX(&ui,SCL(start)),top=VY(&ui,SCL(mid));
	const char *labels[]={"31","63","125","250","500","1k","2k","4k","8k","16k"};
	vk_rrect(ui.cv,left,top-SCL(74),SCL(278),SCL(148),SCL(6),C_FIELD);
	for (int i=-1;i<=1;i++) {
		int y=top+SCL(i*60);
		vk_line(ui.cv,left,y,left+SCL(278),y,ui.s,i?C_TILE:C_BORDER);
		text(x,mid+i*60-10,50,20,i<0?"+12 dB":i?"-12 dB":"0 dB",11,C_TEXT2,0);
	}
	for (int i=0;i<10;i++) {
		int dx=frequency_x(frequencies[i]);
		vk_line(ui.cv,left+SCL(dx),top-SCL(74),left+SCL(dx),top+SCL(74),ui.s,C_TILE);
		if (!(i%2) || i==9) text(start+dx-15,328,30,20,labels[i],11,C_TEXT2,1);
	}
	text(x,328,44,20,"Hz",11,C_TEXT2,0);
	struct biquad bands[MAX_FILTERS];
	int rate=sample_rate,count=filters(bands,&knobs,rate);
	double last=0;
	for (int i=0;i<=278;i++) {
		double w=2*M_PI*20*pow(1000.,i/278.)/rate;
		double gain=knobs.bypass?0:knobs.preamp;
		for (int k=0;k<count;k++) {
			struct biquad b=bands[k];
			double a=hypot((b.b0+b.b2)*cos(w)+b.b1,(b.b0-b.b2)*sin(w));
			double d=hypot((1+b.a2)*cos(w)+b.a1,(1-b.a2)*sin(w));
			gain+=20*log10(a/d);
		}
		double line=top-ui.s*fmax(-73,fmin(73,gain*5));
		if (i) vk_line(ui.cv,left+SCL(i-1),last,left+SCL(i),line,SCL(2),C_LIGHT);
		last=line;
	}
	vertical(x+18,364,&knobs.preamp,"Pre");
	if (eq_view==GRAPHIC_EQ) {
		for (int i=0;i<10;i++) vertical(start+frequency_x(frequencies[i]),364,knobs.gain+i,labels[i]);
		return;
	}
	if (knobs.count<8 && button(start,356,120,"+ Add band",0)) {
		knobs.peaks[knobs.count]=(struct peak){1000,0,10};
		knobs.count++; change_volume();
	}
	text(start+125,356,166,34,"Drag • scroll for Q",12,C_TEXT2,0);
	for (int i=0;i<knobs.count;i++) {
		struct peak *p=knobs.peaks+i;
		int dx=frequency_x(p->hz),dy=-5*p->gain;
		struct peak old=*p;
		int state=grab(&p->gain,rect(start+dx-10,mid+dy-10,20,20),0);
		if (state>0) {
			double ratio=(ui.mx/(double)ui.s-start)/278.;
			p->hz=lround(20*pow(1000.,fmin(1,fmax(0,ratio))));
			p->gain=fmax(-12,fmin(12,round((SCL(mid)+ui.shy-ui.my)/(5.*ui.s))));
		}
		if (old.hz!=p->hz || old.gain!=p->gain) change_volume();
		vk_circle(ui.cv,left+SCL(dx),top+SCL(dy),SCL(7),C_TEXT);
		vk_circle(ui.cv,left+SCL(dx),top+SCL(dy),SCL(4),C_ACCENT);
		char buf[80];
		snprintf(buf,sizeof buf,"%d Hz   %+d dB   Q %.1f",p->hz,p->gain,p->q*.1);
		text(start,400+40*i,205,34,buf,13,C_TEXT,0);
		if (button(x+267,400+40*i,78,"Delete",0)) {
			memmove(p,p+1,(--knobs.count-i)*sizeof *p); change_volume(); break;
		}
	}
}

static void ticks(int x,int y,int semitones)
{
	const char *names[]={"0.5x","0.75x","1x","1.25x","1.5x","2x"};
	int pos[]={0,25,50,75,100,150};
	const char *st[]={"-12","0","+12"};
	for (int i=0;i<(semitones?3:6);i++) {
		int xx=x+124+(semitones?i*107:pos[i]*214/150);
		vk_rrect(ui.cv,VX(&ui,SCL(xx)),VY(&ui,SCL(y)),ui.s,SCL(4),0,C_TEXT2);
		text(xx-17,y+4,34,15,semitones?st[i]:names[i],10,C_TEXT2,1);
	}
}

static void speed_page(int x,int changed)
{
	char buf[64];
	text(x,97,346,28,"Speed & pitch",15,C_LIGHT,0);
	static const char *const links[]={"Independent","Vinyl"};
	int link=vui_choice(&ui,rect(x,129,346,34),links,2,tape,1,C_TILE);
	if (link>=0 && link!=tape) { tape=link; changed=1; }
	snprintf(buf,sizeof buf,"Speed   %.2fx",speed*.01);
	changed|=slider(x,172,346,buf,&speed,50,200,100,1);
	ticks(x,201,0);
	if (!tape) {
		snprintf(buf,sizeof buf,"Pitch   %+d st",pitch);
		changed|=slider(x,224,346,buf,&pitch,-12,12,0,1);
		ticks(x,253,1);
	} else text(x,226,346,32,"Vinyl links pitch to speed.",13,C_TEXT2,0);
	if (switch_control(x,278,"VoidEngine",&quality,!tape) && (pitch || speed!=100)) changed=1;
	changed|=switch_control(x+182,278,"Keep formants",&formants,quality && !tape && pitch!=0);
	text(x,316,346,26,"Reverb",15,C_LIGHT,0);
	snprintf(buf,sizeof buf,"Mix   %d%%",knobs.wet);
	int effects=slider(x,344,346,buf,&knobs.wet,0,100,0,1);
	snprintf(buf,sizeof buf,"Room   %d%%",knobs.room);
	effects|=slider(x,378,346,buf,&knobs.room,0,100,45,knobs.wet);
	text(x,416,346,26,"Tone",15,C_LIGHT,0);
	snprintf(buf,sizeof buf,"Bass   %d dB",knobs.bass);
	effects|=slider(x,444,346,buf,&knobs.bass,0,12,0,1);
	text(x,484,346,26,"Stereo",15,C_LIGHT,0);
	snprintf(buf,sizeof buf,"Width   %d%%",knobs.width);
	effects|=slider(x,512,346,buf,&knobs.width,0,200,100,1);
	effects|=switch_control(x,550,knobs.mono?"Mono on":"Mono off",&knobs.mono,1);
	text(x,588,346,26,"Loop",15,C_LIGHT,0);
	if (current>=0) {
		if (button(x,620,92,"Set A",loop_a>=0)) { loop_a=position; loop_b=-1; changed=1; }
		if (button(x+98,620,92,"Set B",loop_b>=0)) {
			if (loop_a>=0 && position>loop_a+100000) { loop_b=position; position=loop_a; changed=1; }
			else say("Set A first, then B at least 0.1 seconds later.");
		}
		if (button(x+196,620,150,"Clear loop",0)) { loop_a=loop_b=-1; changed=1; }
		if (loop_a>=0) clock_text(x+15,658,loop_a);
		if (loop_b>=0) clock_text(x+113,658,loop_b);
	} else text(x,618,346,32,"Select a track to loop a section.",13,C_TEXT2,0);
	if (effects || changed) change_volume();
	if (changed && playing) transport(current,position,1);
}

static void drawer_tools(int x,int bottom)
{
	int eq=drawer==EQUALIZER;
	if (eq_view==PARAMETRIC_EQ && eq && ui.scroll && ui.my>=SCL(96) && ui.my<SCL(bottom)) {
		for (int i=0;i<knobs.count;i++) {
			struct peak *p=knobs.peaks+i;
			if (abs(ui.mx-SCL(x+55+frequency_x(p->hz)))>SCL(11) ||
			    abs(ui.my+tools_scroll-SCL(253-5*p->gain))>SCL(11)) continue;
			p->q=fmax(1,fmin(120,p->q+(ui.scroll>0?-1:1)));
			ui.scroll=0; change_volume(); break;
		}
	}
	int changed=0;
	if (button(x,55,84,"Reset",0)) {
		if (eq) {
			knobs.preamp=knobs.count=knobs.bypass=0;
			memset(knobs.gain,0,sizeof knobs.gain);
			memset(knobs.tone,0,sizeof knobs.tone);
		} else {
			speed=knobs.width=100; pitch=tape=quality=formants=0;
			knobs.bass=knobs.mono=knobs.wet=0; knobs.room=45;
			loop_a=loop_b=-1; changed=1;
		}
		change_volume();
	}
	if (button(x+90,55,98,"Save mine",0)) own_settings(eq,0);
	if (button(x+194,55,100,"Load mine",0) && own_settings(eq,1)) { changed=1; change_volume(); }
	int height=600;
	if (eq) {
		height=eq_view==SIMPLE_EQ?270:448;
		if (eq_view==PARAMETRIC_EQ && knobs.count>3) height=320+knobs.count*40;
	}
	vui_scroll_begin(&ui,rect(x-8,96,362,bottom-96),SCL(height),&tools_scroll);
	if (eq) equalizer(x);
	else speed_page(x,changed);
	vui_scroll_end(&ui);
}

static void sleep_due(struct vwin *w)
{
	(void)w;
	deadline=0;
	if (playing) toggle();
	say("Sleep timer finished");
}

static void drop_songs(const char *gone);

/* A folder that cannot be read, or a disk that is not there, is an error of another kind or the whole folder gone: the
   number is shown before anything is removed. */
static void find_missing(int remove)
{
	static char gone[TRACKS];
	struct stat st;
	missing=0;
	for (int i=0;i<lib.count;i++) missing+=gone[i]=lstat(lib.songs[i].path,&st) && (errno==ENOENT || errno==ENOTDIR);
	if (remove && missing) {
		char message[64];
		snprintf(message,sizeof message,missing==1?"Removed 1 song.":"Removed %d songs.",missing);
		drop_songs(gone);
		missing=0;
		say(message);
	}
	redraw();
}

static void tools_page(int x,int w,int bottom)
{
	static const char *const times[]={"Off","15 min","30 min","45 min","1 hour"};
	static const int minutes[]={0,15,30,45,60};
	static int timer;
	int y=60;
	vui_scroll_begin(&ui,rect(x-8,y,w+16,bottom-y),SCL(486),&tools_scroll);
	vui_section(&ui,SCL(x),SCL(y),SCL(w),"Playback");
	y+=VUI_SECTION;
	vui_card(&ui,rect(x,y,w,124));
	char fade[40]="Crossfade   off";
	if (crossfade) snprintf(fade,sizeof fade,"Crossfade   %d s",crossfade);
	if (slider(x+16,y+14,w-32,fade,&crossfade,0,12,0,1) && playing) transport(current,position,1);
	vui_divider(&ui,SCL(x+16),SCL(y+60),SCL(w-32));
	text(x+16,y+70,w-90,24,"Even volume",15,C_TEXT,0);
	text(x+16,y+93,w-90,20,"Uses the ReplayGain a song brings with it.",13,C_TEXT2,0);
	if (vui_toggle(&ui,SCL(x+w-60),SCL(y+80),knobs.normalize,1)) { knobs.normalize^=1; change_volume(); }
	y+=148;
	vui_section(&ui,SCL(x),SCL(y),SCL(w),"Sleep timer");
	y+=VUI_SECTION;
	vui_card(&ui,rect(x,y,w,66));
	int c=vui_choice(&ui,rect(x+16,y+16,w-32,34),times,5,deadline?timer:0,1,C_TILE);
	if (c>=0) {
		timer=c;
		deadline=c?vwin_now_ms()+minutes[c]*60000:0;
		vwin_wake_at(ui.win,deadline); redraw();
	}
	y+=90;
	vui_section(&ui,SCL(x),SCL(y),SCL(w),"Library");
	y+=VUI_SECTION;
	vui_card(&ui,rect(x,y,w,132));
	text(x+16,y,w-210,66,lib.folders?"New songs in watched folders are added by themselves.":"No watched folder",14,C_TEXT,0);
	if (lib.folders && button(x+w-176,y+16,160,"Stop watching",0)) {
		lib.folders=0; watch_folders(); save();
	}
	y+=66;
	vui_divider(&ui,SCL(x+16),SCL(y),SCL(w-32));
	char gone[96]="Songs whose files were moved or deleted";
	if (missing==0) strcpy(gone,"No song has lost its file.");
	else if (missing>0) snprintf(gone,sizeof gone,missing==1?"The file of 1 song is gone.":"The files of %d songs are gone.",missing);
	text(x+16,y,w-210,66,gone,14,C_TEXT,0);
	if (button(x+w-176,y+16,160,missing>0?"Remove from library":"Look for them",missing>0?2:0)) find_missing(missing>0);
	vui_scroll_end(&ui);
}
