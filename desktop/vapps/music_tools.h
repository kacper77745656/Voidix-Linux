enum { SIMPLE_EQ, TEN_EQ, FINE_EQ, PARAMETRIC_EQ };
static int eq_view;
static int *held,*last_control;
static uint32_t last_press;
static int press_x,press_y;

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

static int stepped(int x,int y,int w,const char *name,int *value,int min,int max,int step,int neutral,int enabled)
{
	struct vui_rect r=rect(x+116,y,w-116,32);
	text(x,y,116,32,name,13,enabled?C_TEXT:C_OFF,0);
	if (!enabled) {
		vk_rrect(ui.cv,VX(&ui,r.x)+SCL(8),VY(&ui,r.y)+SCL(14),r.w-SCL(16),SCL(4),SCL(2),C_BORDER);
		return 0;
	}
	int state=grab(value,r,neutral),v=(*value-min)/step;
	int changed=vui_slider(&ui,r,&v,(max-min)/step);
	if (state<0) ui.active=-1;
	if (state>0) {
		int track=r.w-SCL(16);
		int next=min+step*lround(fmin(1,fmax(0,(ui.mx-r.x-SCL(8))/(double)track))*((max-min)/step));
		changed=next!=*value;
		*value=next;
	}
	return state<0 || (state>0 && changed);
}

static int slider(int x,int y,int w,const char *name,int *value,int min,int max,int neutral,int enabled)
{
	return stepped(x,y,w,name,value,min,max,1,neutral,enabled);
}

static int switch_control(int x,int y,const char *label,int *on,int enabled)
{
	text(x,y,118,28,label,13,enabled?C_TEXT:C_OFF,0);
	if (!vui_toggle(&ui,SCL(x+119),SCL(y+2),*on,enabled)) return 0;
	*on^=1; redraw(); return 1;
}

/* Replace a settings file as a whole: a first line if there is one, then a number per line. */
static int store(const char *path,const char *head,const int *values,int n)
{
	char temp[PATH_MAX+48];
	snprintf(temp,sizeof temp,"%s.XXXXXX",path);
	int fd=mkstemp(temp),ok=fd>=0;
	if (ok && head) ok=dprintf(fd,"%s",head)>0;
	for (int i=0;i<n && ok;i++) ok=dprintf(fd,"%d\n",values[i])>0;
	if (fd>=0) {
		if (fsync(fd) || !ok) ok=0;
		if (close(fd) || !ok || rename(temp,path)) { unlink(temp); ok=0; }
	}
	say(ok?"Settings saved.":"Could not save settings.");
	return ok;
}

/* The numbers of a settings file, or -1 if there is anything else in it. */
static int numbers(FILE *f,int *values,int most)
{
	int n=0,got=0;
	while (n<most && (got=fscanf(f,"%d",values+n))==1) n++;
	return n<most && got==EOF && !ferror(f) ? n : -1;
}

static const char eq_head[]="V-Music EQ 2\n";
enum { EQ_FIXED=6+10+FINE };                    /* the numbers before the parametric bands */

/* Tenths of a dB since the 16 bands (2026-12-24). Files without the first line are older: whole dB, up to eight parametric
   bands, perhaps no Simple levels at the end, and the oldest hold just ten bands and the preamp. */
static int load_eq(const char *path)
{
	FILE *f=fopen(path,"r");
	if (!f) return 0;
	char line[32]="";
	int v[EQ_FIXED+3*PEAKS+1]={0},*peak=NULL,n;
	struct controls c=knobs;
	c.bypass=c.count=0;
	memset(c.tone,0,sizeof c.tone); memset(c.gain,0,sizeof c.gain);
	memset(c.fine,0,sizeof c.fine); memset(c.peaks,0,sizeof c.peaks);
	int current_form=fgets(line,sizeof line,f) && !strcmp(line,eq_head);
	if (!current_form) rewind(f);
	n=numbers(f,v,sizeof v/sizeof *v);
	fclose(f);
	int scale=current_form?1:10,ok;
	if (current_form) {
		c.count=v[EQ_FIXED-1];
		ok=c.count>=0 && c.count<=PEAKS && n==EQ_FIXED+3*c.count;
		c.preamp=v[0]; c.bypass=v[1];
		memcpy(c.tone,v+2,sizeof c.tone); memcpy(c.gain,v+5,sizeof c.gain); memcpy(c.fine,v+15,sizeof c.fine);
		peak=v+EQ_FIXED;
	} else {
		c.count=n>12?v[12]:0;
		ok=n==11 || (n>12 && c.count>=0 && c.count<=8 && (n==13+3*c.count || n==16+3*c.count));
		memcpy(c.gain,v,sizeof c.gain); c.preamp=v[10]; c.bypass=n>11?v[11]:0;
		peak=v+13;
		if (ok && n==16+3*c.count) memcpy(c.tone,peak+3*c.count,sizeof c.tone);
	}
	if (!ok || c.bypass<0 || c.bypass>1) return 0;
	for (int i=0;i<c.count;i++) {
		c.peaks[i]=(struct peak){peak[3*i],peak[3*i+1],peak[3*i+2]};
		if (c.peaks[i].hz<20 || c.peaks[i].hz>20000 || c.peaks[i].q<1 || c.peaks[i].q>120) return 0;
	}
	int *levels[14+FINE+PEAKS],k=0;
	levels[k++]=&c.preamp;
	for (int i=0;i<3;i++) levels[k++]=c.tone+i;
	for (int i=0;i<10;i++) levels[k++]=c.gain+i;
	for (int i=0;i<FINE;i++) levels[k++]=c.fine+i;
	for (int i=0;i<c.count;i++) levels[k++]=&c.peaks[i].gain;
	while (k--) {
		if (*levels[k]<-120/scale || *levels[k]>120/scale) return 0;
		*levels[k]*=scale;
	}
	knobs=c;
	return 1;
}

static void save_eq(const char *path)
{
	int v[EQ_FIXED+3*PEAKS];
	v[0]=knobs.preamp; v[1]=knobs.bypass;
	memcpy(v+2,knobs.tone,sizeof knobs.tone); memcpy(v+5,knobs.gain,sizeof knobs.gain); memcpy(v+15,knobs.fine,sizeof knobs.fine);
	v[EQ_FIXED-1]=knobs.count;
	for (int i=0;i<knobs.count;i++) {
		int *p=v+EQ_FIXED+3*i;
		p[0]=knobs.peaks[i].hz; p[1]=knobs.peaks[i].gain; p[2]=knobs.peaks[i].q;
	}
	store(path,eq_head,v,EQ_FIXED+3*knobs.count);
}

static int own_settings(int eq,int load)
{
	char path[PATH_MAX+32];
	snprintf(path,sizeof path,"%s.%s",lib.path,eq?"eq":"speed");
	static const struct { int *value,min,max; } fields[]={{&speed,50,200},{&pitch,-12,12},{&tape,0,1},{&knobs.wet,0,100},
		{&knobs.room,0,100},{&knobs.bass,0,12},{&knobs.width,0,200},{&knobs.mono,0,1},{&quality,0,1},{&formants,0,1}};
	enum { FIELDS=sizeof fields/sizeof *fields };
	int v[FIELDS+1];
	if (load) {
		int ok;
		if (eq) ok=load_eq(path);
		else {
			FILE *f=fopen(path,"r");
			ok=f && numbers(f,v,FIELDS+1)==FIELDS;
			if (f) fclose(f);
			for (int i=0;i<FIELDS && ok;i++) ok=v[i]>=fields[i].min && v[i]<=fields[i].max;
			for (int i=0;i<FIELDS && ok;i++) *fields[i].value=v[i];
		}
		say(ok?"Settings loaded.":"No valid saved settings for this panel.");
		return ok;
	}
	if (eq) save_eq(path);
	else {
		for (int i=0;i<FIELDS;i++) v[i]=*fields[i].value;
		store(path,NULL,v,FIELDS);
	}
	return 0;
}

/* How the window was left: the volume, the order and the playback settings, and with `song` the song, its place and the
   album of one's own it played from. */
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
		ok&=dprintf(fd,"%lld\n%s\n%s\n",current<0?0LL:(long long)position,current<0?"":lib.songs[current].path,
			current<0 || current_own<0?"":albums[current_own].name)>0;      /* (older versions leave the last line alone) */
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
		int id=*line?library_find(&lib,line):-1,album=-1;
		if (id>=0 && fgets(line,sizeof line,f)) {
			line[strcspn(line,"\n")]=0;
			for (int i=0;i<nalbums;i++) if (!strcmp(albums[i].name,line) && track_of(i,id)) album=i;
		}
		if (id>=0) transport(item_of(id,album),at<lib.songs[id].duration?at:0,0);
	}
	fclose(f);
	change_volume();
}

/* An upright slider for a level. Among the 16 bands it is narrower and shows no level; the row below has it for the `chosen` one. */
static int vertical(int x,int y,int *value,const char *name,int narrow,int chosen)
{
	int old=*value;
	int state=grab(value,narrow?rect(x-9,y-8,18,136):rect(x-13,y-8,26,136),0);
	if (state>0) *value=5*lround(2*fmax(-12,fmin(12,12-(ui.my-ui.shy-SCL(y))/(5.*ui.s))));
	if (old!=*value) change_volume();
	int cx=VX(&ui,SCL(x)),cy=VY(&ui,SCL(y+60)),half=2,level=cy-lround(*value*.5*ui.s);
	vk_rrect(ui.cv,cx-SCL(half),cy-SCL(60),SCL(2*half),SCL(120),SCL(half),chosen?C_BORDER:C_TILE);
	vk_line(ui.cv,cx-SCL(3*half),cy,cx+SCL(3*half),cy,ui.s,C_BORDER);
	if (*value) vk_line(ui.cv,cx,cy,cx,level,SCL(2*half),C_LIGHT);
	vk_circle(ui.cv,cx,level,SCL(narrow?6:7),state || chosen?C_LIGHT:C_TEXT);
	if (narrow) {
		if (*name) text(x-18,y+130,36,18,name,11,C_TEXT2,1);
		return state;
	}
	char db[16];
	snprintf(db,sizeof db,"%g",*value*.1);
	text(x-15,y+130,30,18,db,strlen(db)>4?10:12,C_TEXT,1);
	text(x-15,y+148,30,18,name,11,C_TEXT2,1);
	return state;
}

static int frequency_x(int hz)
{
	return lround(278*log(hz/20.)/log(1000.));
}

/* A value between two small buttons; the wheel over it does the same, a step a notch. Returns the steps to take. */
static struct { struct vui_rect area; int turned; } steppers[3];
static int stepper(int which,int x,int y,int w,const char *value)
{
	struct vui_rect r=rect(x,y,w,30);
	int steps=steppers[which].turned;
	steppers[which].area=r; steppers[which].turned=0;
	vk_rrect(ui.cv,VX(&ui,r.x),VY(&ui,r.y),r.w,r.h,SCL(8),C_FIELD);
	if (vui_icon(&ui,rect(x+1,y+1,24,28),VK_ICON_MINUS,1)) steps--;
	if (vui_icon(&ui,rect(x+w-25,y+1,24,28),VK_ICON_PLUS,1)) steps++;
	text(x+25,y,w-50,30,value,12,C_TEXT,1);
	return steps;
}

static void step_level(int *level,int steps)
{
	if (!steps) return;
	*level=fmax(-120,fmin(120,*level+steps));
	change_volume();
}

static void hz_text(char *out,size_t size,int hz)
{
	if (hz<1000) snprintf(out,size,"%d Hz",hz);
	else snprintf(out,size,"%g kHz",hz*.001);
}

static int chosen_ten=5,chosen_fine=8,chosen_peak;       /* the band the buttons change; -1 is the preamp */

/* The graph of everything together, over the frequencies its sliders stand under. */
static void response(int x,int start,int mid)
{
	static const char *const labels[]={"31","63","125","250","500","1k","2k","4k","8k","16k"};
	int left=VX(&ui,SCL(start)),top=VY(&ui,SCL(mid));
	vk_rrect(ui.cv,left,top-SCL(74),SCL(278),SCL(148),SCL(6),C_FIELD);
	for (int i=-1;i<=1;i++) {
		int y=top+SCL(i*60);
		vk_line(ui.cv,left,y,left+SCL(278),y,ui.s,i?C_TILE:C_BORDER);
		text(x,mid+i*60-10,50,20,i<0?"+12 dB":i?"-12 dB":"0 dB",11,C_TEXT2,0);
	}
	for (int i=0;i<10;i++) {
		int dx=frequency_x(frequencies[i]);
		vk_line(ui.cv,left+SCL(dx),top-SCL(74),left+SCL(dx),top+SCL(74),ui.s,C_TILE);
		if (!(i%2) || i==9) text(start+dx-15,mid+75,30,20,labels[i],11,C_TEXT2,1);
	}
	text(x,mid+75,44,20,"Hz",11,C_TEXT2,0);
	/* The curve is worked out when a knob moves, not with every picture. */
	static double curve[279];
	static struct controls drawn;
	static int drawn_rate;
	if (drawn_rate!=sample_rate || memcmp(&drawn,&knobs,sizeof drawn)) {
		struct biquad bands[MAX_FILTERS];
		filters(bands,&knobs,sample_rate);
		for (int i=0;i<=278;i++) {
			double w=2*M_PI*20*pow(1000.,i/278.)/sample_rate,c=cos(w),s=sin(w);
			curve[i]=knobs.bypass?0:knobs.preamp*.1;
			for (int k=0;k<MAX_FILTERS;k++) if (bands[k].on) curve[i]+=10*log10(passed(bands+k,c,s));
		}
		drawn=knobs; drawn_rate=sample_rate;
	}
	double last=0;
	for (int i=0;i<=278;i++) {
		double line=top-ui.s*fmax(-73,fmin(73,curve[i]*5));
		if (i) vk_line(ui.cv,left+SCL(i-1),last,left+SCL(i),line,SCL(2),C_LIGHT);
		last=line;
	}
}

/* Ten or 16 sliders, and below them the exact level of the one used last. */
static void graphic(int x,int start,int fine)
{
	static const char *const labels[]={"31","63","125","250","500","1k","2k","4k","8k","16k"};
	static const char *const every_other[]={"20","","50","","125","","315","","800","","2k","","5k","","12.5k",""};
	int *chosen=fine?&chosen_fine:&chosen_ten,*levels=fine?knobs.fine:knobs.gain;
	if (vertical(x+18,364,&knobs.preamp,"Pre",0,*chosen<0)) *chosen=-1;
	for (int i=0;i<(fine?FINE:10);i++)
		if (vertical(start+frequency_x(fine?centres[i]:frequencies[i]),364,levels+i,fine?every_other[i]:labels[i],fine,i==*chosen)) *chosen=i;
	int y=fine?524:544,*level=*chosen<0?&knobs.preamp:levels+*chosen;
	char name[24]="Preamp",db[24];
	if (*chosen>=0) hz_text(name,sizeof name,fine?centres[*chosen]:frequencies[*chosen]);
	snprintf(db,sizeof db,"%+g dB",*level*.1);
	text(start,y,100,30,name,14,C_TEXT,0);
	step_level(level,stepper(0,start+138,y,140,db));
}

static void parametric(int x,int start,int mid)
{
	if (knobs.count<PEAKS && button(start,356,120,"+ Add band",0)) {
		chosen_peak=knobs.count++;
		knobs.peaks[chosen_peak]=(struct peak){1000,0,10};
		change_volume();
	}
	text(start+125,356,166,34,"Drag • scroll for Q",12,C_TEXT2,0);
	if (!knobs.count) { memset(steppers,0,sizeof steppers); return; }
	if (chosen_peak>=knobs.count) chosen_peak=knobs.count-1;
	/* Of dots on top of each other one is taken: the chosen one, or else the one drawn last. */
	int taken=-1;
	for (int i=0;i<knobs.count && ui.press;i++) {
		int dx=frequency_x(knobs.peaks[i].hz),dy=-lround(knobs.peaks[i].gain*.5);
		if (taken!=chosen_peak && vui_over(&ui,rect(start+dx-10,mid+dy-10,20,20))) taken=i;
	}
	if (taken>=0) chosen_peak=taken;
	for (int i=0;i<knobs.count;i++) {
		struct peak *p=knobs.peaks+i,old=*p;
		int dx=frequency_x(p->hz),dy=-lround(p->gain*.5),moved=abs(ui.mx-press_x)+abs(ui.my-press_y)>SCL(2);
		int state=i==taken || held==&p->gain?grab(&p->gain,rect(start+dx-10,mid+dy-10,20,20),0):0;
		if (i==taken && state>0) { press_x=ui.mx; press_y=ui.my; moved=0; }
		if (state>0 && moved) {                       /* a click alone chooses, and leaves the exact values as they are */
			double ratio=(ui.mx/(double)ui.s-start)/278.;
			p->hz=lround(20*pow(1000.,fmin(1,fmax(0,ratio))));
			p->gain=5*lround(2*fmax(-12,fmin(12,(SCL(mid)+ui.shy-ui.my)/(5.*ui.s))));
			press_x=press_y=-9999;
		}
		if (old.hz!=p->hz || old.gain!=p->gain) change_volume();
	}
	for (int k=0;k<=knobs.count;k++) {                 /* the chosen one on top */
		int i=k<knobs.count?k:chosen_peak;
		float cx=VX(&ui,SCL(start+frequency_x(knobs.peaks[i].hz))),cy=VY(&ui,SCL(mid-lround(knobs.peaks[i].gain*.5)));
		if (k<knobs.count && i==chosen_peak) continue;
		vk_circle(ui.cv,cx,cy,SCL(i==chosen_peak?8:6),i==chosen_peak?C_TEXT:C_TEXT2);
		vk_circle(ui.cv,cx,cy,SCL(i==chosen_peak?5:3),C_ACCENT);
	}
	struct peak *p=knobs.peaks+chosen_peak;
	char hz[24],value[80];
	hz_text(hz,sizeof hz,p->hz);
	int steps=stepper(0,x,400,124,hz);
	if (steps) {                                        /* about one percent, a sixth of a semitone */
		p->hz=fmax(20,fmin(20000,steps<0?fmin(p->hz-1,lround(p->hz*pow(1.01,steps))):fmax(p->hz+1,lround(p->hz*pow(1.01,steps)))));
		change_volume();
	}
	snprintf(value,sizeof value,"%+g dB",p->gain*.1);
	step_level(&p->gain,stepper(1,x+130,400,116,value));
	snprintf(value,sizeof value,"Q %g",p->q*.1);
	steps=stepper(2,x+252,400,94,value);
	if (steps) { p->q=fmax(1,fmin(120,p->q+steps)); change_volume(); }
	for (int i=0;i<knobs.count;i++) {
		p=knobs.peaks+i;
		int y=442+34*i;
		if (row(x,y,346,32,i==chosen_peak) && i!=chosen_peak) { chosen_peak=i; redraw(); }
		hz_text(hz,sizeof hz,p->hz);
		text(x+12,y,100,32,hz,13,C_TEXT,0);
		snprintf(value,sizeof value,"%+g dB",p->gain*.1);
		text(x+130,y,80,32,value,13,C_TEXT,0);
		snprintf(value,sizeof value,"Q %g",p->q*.1);
		text(x+225,y,70,32,value,13,C_TEXT2,0);
		if (vui_icon(&ui,rect(x+314,y+2,28,28),VK_ICON_TRASH,1)) {
			memmove(p,p+1,(--knobs.count-i)*sizeof *p);
			if (chosen_peak>i || (chosen_peak==knobs.count && chosen_peak)) chosen_peak--;
			held=last_control=NULL;
			change_volume(); redraw(); break;
		}
	}
}

static void equalizer(int x)
{
	static const char *views[]={"Simple","10 bands","16 bands","Parametric"};
	int view=vui_choice(&ui,rect(x,100,346,34),views,4,eq_view,1,C_TILE);
	if (view>=0) { eq_view=view; tools_scroll=0; memset(steppers,0,sizeof steppers); redraw(); }
	if (switch_control(x,140,"Bypass EQ",&knobs.bypass,1)) change_volume();
	if (eq_view==SIMPLE_EQ) {
		static const char *names[]={"Bass","Mid","Treble","Preamp"};
		for (int i=0;i<4;i++) {
			int *value=i<3?knobs.tone+i:&knobs.preamp;
			char label[48];
			snprintf(label,sizeof label,"%s  %+g dB",names[i],*value*.1);
			if (stepped(x,185+i*45,346,label,value,-120,120,5,0,1)) change_volume();
		}
		return;
	}
	int start=x+55,mid=253;
	response(x,start,mid);
	if (eq_view==PARAMETRIC_EQ) parametric(x,start,mid);
	else graphic(x,start,eq_view==FINE_EQ);
}

/* The wheel over a dot changes how wide it is, over a stepper its value, and anywhere else it scrolls. */
static void wheel_levels(int x,int bottom,int card)
{
	static int rest;
	if (!ui.scroll || eq_view==SIMPLE_EQ || ui.my<SCL(96) || ui.my>=SCL(bottom)) return;
	int dot=-1,on=-1,my=ui.my+tools_scroll-SCL(card);
	for (int i=0;i<knobs.count && eq_view==PARAMETRIC_EQ;i++) {
		struct peak *p=knobs.peaks+i;
		int dx=ui.mx-SCL(x+55+frequency_x(p->hz)),dy=my-SCL(253-(int)lround(p->gain*.5));
		if (dot!=chosen_peak && abs(dx)<=SCL(11) && abs(dy)<=SCL(11)) dot=i;
	}
	for (int i=0;i<3;i++) {
		struct vui_rect r=steppers[i].area;
		if (r.w && ui.mx>=r.x && ui.mx<r.x+r.w && my>=r.y && my<r.y+r.h) on=i;
	}
	if (dot<0 && on<0) { rest=0; return; }
	rest-=ui.scroll; ui.scroll=0;
	int steps=rest/(10*ui.s);
	rest-=steps*10*ui.s;
	if (!steps) return;
	if (dot<0) { steppers[on].turned+=steps; return; }
	chosen_peak=dot;
	knobs.peaks[dot].q=fmax(1,fmin(120,knobs.peaks[dot].q+steps));
	change_volume();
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
	if (changed && playing) transport(now_item(),position,1);
}

/* The song plays from an album of one's own, where it can have a sound of its own: whose sound the panel changes. */
enum { CARD=54 };
static void sound_card(int x)
{
	struct track *t=track_of(current_own,current);
	int on=own_sound!=NULL;
	char label[160];
	vk_rrect(ui.cv,VX(&ui,SCL(x)),VY(&ui,SCL(98)),SCL(346),SCL(46),SCL(8),C_TILE);
	text(x+12,100,266,24,on?"Sound of this song only":"Your normal sound",14,on?C_LIGHT:C_TEXT,0);
	snprintf(label,sizeof label,on?"In %s":"Turn on for its own in %s",albums[current_own].name);
	text(x+12,120,270,20,label,12,C_TEXT2,0);
	if (!vui_toggle(&ui,SCL(x+290),SCL(109),on,1)) return;
	if (on) { t->sound->on=0; albums_changed=1; }
	else if (t->sound) { t->sound->on=1; albums_changed=1; }
	else {                                          /* it begins as it sounds now */
		struct sound now=sound_now();
		set_sound(t,&now);
	}
	held=last_control=NULL;
	album_done(current_own);
}

static void drawer_tools(int x,int bottom)
{
	int eq=drawer==EQUALIZER,card=track_of(current_own,current)?CARD:0;
	if (eq) wheel_levels(x,bottom,card);
	int changed=0;
	if (button(x,55,84,"Reset",0)) {
		if (eq) {
			knobs.preamp=knobs.count=knobs.bypass=0;
			memset(knobs.gain,0,sizeof knobs.gain);
			memset(knobs.tone,0,sizeof knobs.tone);
			memset(knobs.fine,0,sizeof knobs.fine);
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
		height=eq_view==SIMPLE_EQ?270:eq_view==TEN_EQ?490:eq_view==FINE_EQ?470:360+knobs.count*34;
	}
	vui_scroll_begin(&ui,rect(x-8,96,362,bottom-96),SCL(height+card),&tools_scroll);
	if (card) sound_card(x);
	ui.shy+=SCL(card);
	if (eq) equalizer(x);
	else speed_page(x,changed);
	vui_scroll_end(&ui);
	keep_sound();
}

static void sleep_due(struct vwin *w)
{
	(void)w;
	deadline=0;
	hear();
	if (playing) toggle();
	say("Sleep timer finished");
}

static void drop_songs(const char *gone);
static void album_done(int album);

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
	vui_scroll_begin(&ui,rect(x-8,y,w+16,bottom-y),SCL(604),&tools_scroll);
	vui_section(&ui,SCL(x),SCL(y),SCL(w),"Playback");
	y+=VUI_SECTION;
	vui_card(&ui,rect(x,y,w,124));
	char fade[40]="Crossfade   off";
	if (crossfade) snprintf(fade,sizeof fade,"Crossfade   %d s",crossfade);
	if (slider(x+16,y+14,w-32,fade,&crossfade,0,12,0,1) && playing) transport(now_item(),position,1);
	vui_divider(&ui,SCL(x+16),SCL(y+60),SCL(w-32));
	text(x+16,y+70,w-90,24,"Even volume",15,C_TEXT,0);
	text(x+16,y+93,w-90,20,"All songs about as loud. Those without ReplayGain are measured once.",13,C_TEXT2,0);
	if (vui_toggle(&ui,SCL(x+w-60),SCL(y+80),knobs.normalize,1)) {
		knobs.normalize^=1; change_volume();
		weigh_next=0;
		weigh_more();
	}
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
	y+=90;
	vui_section(&ui,SCL(x),SCL(y),SCL(w),"Listening history");
	y+=VUI_SECTION;
	vui_card(&ui,rect(x,y,w,66));
	text(x+16,y,w-210,66,clearing?"Times played and Recently played go as well.":"Kept on this computer only.",14,C_TEXT,0);
	if (button(x+w-176,y+16,160,clearing?"Delete all of it":"Delete history",clearing?2:0)) {
		if (clearing) forget_history();
		clearing^=1; redraw();
	}
	vui_scroll_end(&ui);
}
