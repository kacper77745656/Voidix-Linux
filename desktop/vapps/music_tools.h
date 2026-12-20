static int advanced,preset;
static const char *presets[]={"Flat","Bass boost","Treble boost","Vocal","Rock","Pop","Hip-hop","Electronic","Lofi","Loudness"};
static const int levels[][10]={
	{0},{7,6,4,2,0,0,0,0,0,0},{0,0,0,0,0,0,2,4,6,7},
	{-4,-3,-2,0,2,4,4,2,0,-1},{5,4,2,-1,-2,0,2,4,4,3},
	{0,2,3,4,3,0,-1,1,2,3},{6,5,2,3,-1,-2,1,0,3,4},
	{5,4,1,0,-2,2,0,2,4,5},{-3,1,3,2,0,-1,-3,-6,-9,-12},
	{7,5,3,1,0,-1,0,2,4,6}
};

static int slider(int x,int y,int w,const char *name,int *value,int min,int max)
{
	char label[80];
	int v=*value-min;
	int changed=vui_slider(&ui,rect(x+155,y,w-165,34),&v,max-min);
	if (changed) *value=v+min;
	snprintf(label,sizeof label,"%s   %d",name,*value);
	text(x,y,150,34,label,14,C_TEXT,0);
	return changed;
}

static void custom_eq(int load)
{
	char path[PATH_MAX+32];
	snprintf(path,sizeof path,"%s.eq",lib.path);
	if (load) {
		FILE *f=fopen(path,"r");
		int values[11],ok=!!f;
		for (int i=0;i<11 && ok;i++) ok=fscanf(f,"%d",values+i)==1 && values[i]>=-12 && values[i]<=12;
		if (f) fclose(f);
		if (!ok) { say("Save a custom graphic preset first."); return; }
		memcpy(knobs.gain,values,sizeof knobs.gain);
		knobs.preamp=values[10];
		preset=-1;
		change_volume();
	} else {
		char temp[PATH_MAX+48];
		snprintf(temp,sizeof temp,"%s.XXXXXX",path);
		int fd=mkstemp(temp);
		if (fd<0) { say("Could not save EQ."); return; }
		int ok=1;
		for (int i=0;i<10;i++) if (dprintf(fd,"%d ",knobs.gain[i])<0) ok=0;
		if (dprintf(fd,"%d\n",knobs.preamp)<0 || fsync(fd)) ok=0;
		if (close(fd) || !ok || rename(temp,path)) { unlink(temp); say("Could not save EQ."); }
		else say("Custom graphic EQ saved.");
	}
}

static void response(int x,int y,int width)
{
	struct biquad bands[19];
	int rate=sample_rate;
	int count=filters(bands,&knobs,rate);
	int top=VY(&ui,SCL(y)),left=VX(&ui,SCL(x));
	vk_rrect(ui.cv,left,top,SCL(width),SCL(100),SCL(8),VK_RGB(0x152740));
	vk_rrect(ui.cv,left,top+SCL(50),SCL(width),1,0,C_BORDER);
	double last=0;
	for (int i=0;i<=width;i++) {
		double w=2*M_PI*20*pow(1000.,(double)i/width)/rate;
		double gain=knobs.bypass?0:knobs.preamp;
		for (int k=0;k<count;k++) {
			struct biquad b=bands[k];
			double a=hypot((b.b0+b.b2)*cos(w)+b.b1,(b.b0-b.b2)*sin(w));
			double d=hypot((1+b.a2)*cos(w)+b.b1,(1-b.a2)*sin(w));
			gain+=20*log10(a/d);
		}
		double line=top+SCL(50)-ui.s*fmax(-49,fmin(49,gain*2.5));
		if (i) vk_line(ui.cv,left+SCL(i-1),last,left+SCL(i),line,SCL(2),VK_RGB(0x76c8ff));
		last=line;
	}
}

static void equalizer(int w)
{
	if (button(28,112,130,knobs.bypass?"Enable EQ":"Bypass EQ",knobs.bypass)) {
		knobs.bypass^=1; change_volume();
	}
	if (button(168,112,140,advanced?"Graphic":"Parametric",advanced)) {
		advanced^=1; redraw();
	}
	if (button(318,112,126,"Save custom",0)) custom_eq(0);
	if (button(454,112,126,"Load custom",0)) custom_eq(1);
	response(30,155,w-60);
	if (slider(30,262,w-60,"Preamp dB",&knobs.preamp,-12,12)) { preset=-1; change_volume(); }
	if (advanced) {
		if (knobs.count<8 && button(30,306,130,"+ Add band",0)) {
			knobs.peaks[knobs.count++]=(struct peak){1000,0,10}; change_volume();
		}
		int col=(w-124)/3;
		for (int i=0;i<knobs.count;i++) {
			int y=352+i*44;
			struct peak *p=knobs.peaks+i;
			int changed=slider(28,y,col,"Hz",&p->hz,20,20000);
			changed|=slider(28+col,y,col,"dB",&p->gain,-12,12);
			changed|=slider(28+col*2,y,col,"Q × 10",&p->q,1,120);
			if (button(w-92,y,72,"Delete",0)) {
				memmove(p,p+1,(--knobs.count-i)*sizeof *p); changed=1;
			}
			if (changed) change_volume();
		}
		return;
	}
	int col=(w-52)/5;
	for (int i=0;i<10;i++) {
		if (button(28+i%5*col,304+i/5*40,col-6,presets[i],preset==i)) {
			memcpy(knobs.gain,levels[i],sizeof knobs.gain);
			knobs.preamp=0; knobs.bypass=0; preset=i; change_volume();
		}
		char name[36];
		snprintf(name,sizeof name,"%d Hz",frequencies[i]);
		if (slider(30+(i/5)*(w/2-20),390+(i%5)*40,w/2-42,name,knobs.gain+i,-12,12)) {
			preset=-1; change_volume();
		}
	}
}

static void speed_page(int w)
{
	int changed=0;
	if (button(28,112,165,tape?"Vinyl":"Independent",tape)) { tape^=1; changed=1; }
	const char *names[]={"Slowed + reverb","Nightcore","0.75x","1.25x","Reset"};
	int speeds[]={80,125,75,125,100};
	for (int i=0;i<5;i++) if (button(28+i*156,158,150,names[i],0)) {
		speed=speeds[i]; pitch=0; tape=i<2; knobs.wet=i==0?24:0; changed=1;
	}
	changed|=slider(28,204,w-56,"Speed %",&speed,50,200);
	if (!tape) changed|=slider(28,246,w-56,"Semitones",&pitch,-12,12);
	else text(28,246,420,34,"Vinyl links pitch to playback speed.",14,C_TEXT2,0);
	int effects=slider(28,300,w-56,"Room size",&knobs.room,0,100);
	effects|=slider(28,342,w-56,"Reverb %",&knobs.wet,0,100);
	effects|=slider(28,384,w-56,"Bass dB",&knobs.bass,0,12);
	effects|=slider(28,426,w-56,"Stereo width %",&knobs.width,0,200);
	if (button(28,478,120,"Mono",knobs.mono)) { knobs.mono^=1; effects=1; }
	if (current>=0) {
		if (button(28,528,140,"Set A",loop_a>=0)) { loop_a=position; loop_b=-1; changed=1; }
		if (button(178,528,140,"Set B",loop_b>=0)) {
			if (loop_a>=0 && position>loop_a+100000) { loop_b=position; position=loop_a; changed=1; }
			else say("Set A first, then B at least 0.1 seconds later.");
		}
		if (button(328,528,140,"Clear loop",0)) { loop_a=loop_b=-1; changed=1; }
		if (loop_a>=0) clock_text(490,532,loop_a);
		if (loop_b>=0) clock_text(560,532,loop_b);
	}
	if (effects || changed) change_volume();
	if (changed && playing) transport(current,position,1);
}

static void sleep_due(struct vwin *w)
{
	(void)w;
	deadline=0;
	if (playing) toggle();
	say("Sleep timer finished");
}

static void tools_page(int w,int bottom)
{
	text(28,56,w-64,38,page==SETTINGS?"Settings":page==SPEED?"Speed, pitch and effects":"Equalizer",21,C_TEXT,0);
	vui_scroll_begin(&ui,rect(16,104,w-32,bottom-104),SCL(page==EQUALIZER && advanced?620:510),&tools_scroll);
	if (page==EQUALIZER) equalizer(w);
	else if (page==SPEED) speed_page(w);
	else {
		if (slider(28,116,w-56,"Crossfade sec",&crossfade,0,12) && playing) transport(current,position,1);
		if (button(28,166,186,"Track ReplayGain",knobs.normalize)) { knobs.normalize^=1; change_volume(); }
		text(226,166,w-260,34,"Uses track gain when available.",14,C_TEXT2,0);
		text(28,225,w-56,36,deadline?"Sleep timer active":"Sleep timer",16,C_TEXT,0);
		int minutes[]={15,30,45,60,0};
		for (int i=0;i<5;i++) {
			char label[24]="Off";
			if (minutes[i]) snprintf(label,sizeof label,"%d min",minutes[i]);
			if (button(28+i*106,270,100,label,0)) {
				deadline=minutes[i]?vwin_now_ms()+minutes[i]*60000:0;
				vwin_wake_at(ui.win,deadline); redraw();
			}
		}
		if (button(28,338,165,"+ Add music",0)) browse();
		if (lib.folders && button(206,338,190,"Stop watching folders",0)) {
			lib.folders=0; watch_folders(); save();
		}
	}
	vui_scroll_end(&ui);
}
