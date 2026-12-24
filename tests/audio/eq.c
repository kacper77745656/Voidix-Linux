/* The equalizer of V-Music, tested in the app's own code: every one of the 31 sliders gives the level it shows, changes while
   a song plays do not click, settings files of every form load or are refused, and what it all costs. Under 10 s.
   Build the app first (tools/voidix/bd.sh plain vapps/vmusic), then run tests/audio/eq.sh. */
#define main vmusic_main
#include "../../desktop/vapps/music.c"
#undef main
#include <time.h>

static int failed;
static void check(int ok,const char *what,double value)
{
	printf("%s %s (%.4g)\n",ok?"ok  ":"FAIL",what,value);
	failed+=!ok;
}

static double level_at(const struct biquad *b,double hz,int rate)
{
	double w=2*M_PI*hz/rate,db=0;
	for (int k=0;k<MAX_FILTERS;k++) if (b[k].on) db+=10*log10(passed(b+k,cos(w),sin(w)));
	return db;
}

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);
	return t.tv_sec+t.tv_nsec*1e-9;
}

static double worst(const struct controls *c,int rate)
{
	struct biquad b[MAX_FILTERS];
	double most=0;
	filters(b,c,rate);
	for (int i=0;i<THIRDS;i++) if (thirds[i]*2<rate) most=fmax(most,fabs(level_at(b,thirds[i],rate)-c->fine[i]*.1));
	return most;
}

static void sliders(void)
{
	static const int rates[]={22050,32000,44100,48000,88200,96000,192000};
	double one=0,all=0,random=0,ripple=0,slope=0;
	for (int r=0;r<7;r++) {
		struct controls c={0};
		for (int i=0;i<THIRDS;i++) for (int s=-120;s<=120;s+=240) { c.fine[i]=s; one=fmax(one,worst(&c,rates[r])); c.fine[i]=0; }
		for (int s=-120;s<=120;s+=60) {
			for (int i=0;i<THIRDS;i++) c.fine[i]=s;
			all=fmax(all,worst(&c,rates[r]));
			struct biquad b[MAX_FILTERS];
			filters(b,&c,rates[r]);
			double last=0;
			for (int i=0;i<THIRDS;i++) if (thirds[i]*2<rates[r]) last=thirds[i];
			for (double hz=25;hz<16000 && hz<last;hz*=1.01) ripple=fmax(ripple,fabs(level_at(b,hz,rates[r])-s*.1)*(abs(s)==60));
		}
		for (int i=0;i<THIRDS;i++) c.fine[i]=120-8*i;
		slope=fmax(slope,worst(&c,rates[r]));
		for (int n=0;n<200;n++) {
			for (int i=0;i<THIRDS;i++) c.fine[i]=rand()%121-60;
			random=fmax(random,worst(&c,rates[r]));
		}
	}
	check(one<.05,"one slider at 12 dB: largest error at any centre, dB",one);
	check(all<.05,"all sliders together: largest error, dB",all);
	check(slope<.05,"a slope over all sliders: largest error, dB",slope);
	check(random<.1,"random within 6 dB, 1400 settings: largest error, dB",random);
	check(ripple<.3,"all at 6 dB: ripple between the centres, dB",ripple);
}

/* The level of a tone after the real processing, against what the graph shows. */
static void tones(void)
{
	double most=0;
	knobs=(struct controls){.width=100,.volume=100,.preamp=-73,.count=PEAKS,.tone={25,-10,30}};
	for (int i=0;i<THIRDS;i++) knobs.fine[i]=rand()%121-60;
	for (int i=0;i<10;i++) knobs.gain[i]=rand()%41-20;
	for (int i=0;i<PEAKS;i++) knobs.peaks[i]=(struct peak){30+i*i*40,rand()%61-30,5+i*3};
	live=knobs;
	for (int i=0;i<THIRDS;i++) {
		static double x[96000*2];
		engine=(struct engine){.rate=48000,.channels=2};
		double w=2*M_PI*thirds[i]/48000,re=0,im=0;
		for (int j=0;j<96000;j++) x[2*j]=x[2*j+1]=.05*sin(w*j);
		for (int j=0;j<96000;j+=960) process_block(x+2*j,960);
		for (int j=48000;j<96000;j++) { re+=x[2*j]*cos(w*j); im+=x[2*j]*sin(w*j); }       /* whole periods in a second */
		struct biquad b[MAX_FILTERS];
		filters(b,&knobs,48000);
		most=fmax(most,fabs(20*log10(hypot(re,im)/24000/.05)-level_at(b,thirds[i],48000)+7.3));
	}
	check(most<.02,"31 tones through all 64 bands and the preamp: largest error, dB",most);
}

/* A deep tone has nothing sharp in it, so the fourth difference shows a click. `sudden` switches without the glide. */
static double sharpest(int sudden)
{
	double x[1024*2],d[5]={0},most=0;
	engine=(struct engine){.rate=48000,.channels=2};
	knobs=(struct controls){.width=100,.volume=100};
	live=knobs;
	srand(7);
	for (int block=0,at=0;block<600;block++) {
		static const int sizes[]={1024,480,37,960,1};
		int n=sizes[block%5];
		if (block%7==3) {
			int i=rand()%(THIRDS+10+4);
			if (i<THIRDS) knobs.fine[i]=rand()%241-120;
			else if (i<THIRDS+10) knobs.gain[i-THIRDS]=rand()%121-60;
			else if (i==THIRDS+10) knobs.bypass^=1;
			else if (i==THIRDS+11) knobs.preamp=rand()%121-120;
			else if (i==THIRDS+12) { knobs.count=1+rand()%PEAKS; knobs.peaks[knobs.count-1]=(struct peak){60,rand()%121-60,10}; }
			else knobs.tone[0]=rand()%121-60;
			live=knobs;
		}
		for (int j=0;j<n;j++,at++) x[2*j]=x[2*j+1]=.05*sin(2*M_PI*60*at/48000);
		process_block(x,n);
		if (sudden) engine.glide=0;
		for (int j=0;j<n;j++) {
			double v=x[2*j];
			for (int k=0;k<5;k++) { double was=d[k]; d[k]=v; v-=was; }
			if (at>5000) most=fmax(most,fabs(d[4]));
		}
	}
	return most;
}

static int load_text(const char *path,const char *text)
{
	FILE *f=fopen(path,"w");
	fputs(text,f);
	fclose(f);
	return load_eq(path);
}

static void settings(const char *dir)
{
	char path[PATH_MAX];
	snprintf(path,sizeof path,"%s/settings",dir);
	snprintf(lib.path,sizeof lib.path,"%s/lib",dir);
	knobs=(struct controls){.width=80,.volume=70};
	int ok=load_text(path,"1\n2\n3\n4\n5\n6\n7\n8\n9\n-12\n-6\n") && knobs.gain[0]==10 && knobs.gain[9]==-120 && knobs.preamp==-60;
	check(ok && knobs.width==80 && knobs.volume==70,"the oldest file: ten bands and the preamp",ok);
	ok=load_text(path,"0 0 0 0 0 0 0 0 0 0 -6 0 2 35 6 8 4284 2 25") && knobs.count==2 && knobs.peaks[1].gain==20 && knobs.peaks[1].q==25;
	check(ok,"an older file with parametric bands",ok);
	ok=load_text(path,"0 0 0 0 0 0 0 0 0 0 -6 1 1 35 6 8 3 -4 5") && knobs.tone[1]==-40 && knobs.bypass==1 && knobs.peaks[0].hz==35;
	check(ok,"the last older file, with the Simple levels",ok);

	for (int i=0;i<THIRDS;i++) knobs.fine[i]=i*7-105;
	for (int i=0;i<10;i++) knobs.gain[i]=11*i-50;
	knobs.preamp=-33; knobs.tone[2]=-119; knobs.count=PEAKS;
	for (int i=0;i<PEAKS;i++) knobs.peaks[i]=(struct peak){20+i*1000,i*6-57,1+i*6};
	struct controls all=knobs;
	save_eq(path);
	memset(&knobs,0,sizeof knobs);
	knobs.width=80; knobs.volume=70;
	ok=load_eq(path) && !memcmp(&all,&knobs,sizeof all);
	check(ok,"every value of all 64 bands comes back",ok);

	static const char *const bad[]={"","V-Music EQ 2\n","V-Music EQ 3\n0\n","1 2 3","0 0 0 0 0 0 0 0 0 0 0 0","0 0 0 0 0 0 0 0 0 13 0",
		"0 0 0 0 0 0 0 0 0 0 0 0 9","0 0 0 0 0 0 0 0 0 0 0 0 1 5 0 10","0 0 0 0 0 0 0 0 0 0 0 0 1 50 0 0","0 0 0 0 0 0 0 0 0 0 0 2 0",
		"0 0 0 0 0 0 0 0 0 0 0 0 -1","0 0 0 0 0 0 0 0 0 0 x","99999999999 0 0 0 0 0 0 0 0 0 0"};
	int refused=0,most=sizeof bad/sizeof *bad;
	for (int i=0;i<most;i++) refused+=!load_text(path,bad[i]) && !memcmp(&all,&knobs,sizeof all);
	check(refused==most,"broken files refused, settings untouched",refused);
	char text[2048];
	int right=0;
	for (int cut=0;cut<3;cut++) {       /* one number short, one too many, a level too high */
		strcpy(text,eq_head);
		for (int i=0;i<EQ_FIXED+(cut==0?-1:cut==1);i++) strcat(text,cut==2 && i==20?"121\n":"0\n");
		right+=!load_text(path,text) && !memcmp(&all,&knobs,sizeof all);
	}
	check(right==3,"broken files of the new form refused",right);
}

static void cost(void)
{
	static double x[1024*2];
	double start=now();
	struct biquad b[MAX_FILTERS];
	knobs=(struct controls){.width=100,.volume=100,.count=PEAKS,.tone={10,10,10}};
	for (int i=0;i<PEAKS;i++) knobs.peaks[i]=(struct peak){100+i*100,10,10};
	for (int i=0;i<10;i++) knobs.gain[i]=10;
	for (int i=0;i<THIRDS;i++) knobs.fine[i]=i-15?i-15:1;
	live=knobs;
	for (int i=0;i<200;i++) filters(b,&knobs,48000);
	check((now()-start)/200<.002,"one change of a slider, ms",(now()-start)/200*1e3);
	engine=(struct engine){.rate=48000,.channels=2};
	start=now();
	for (int i=0;i<48000*5/1024;i++) { for (int j=0;j<2048;j++) x[j]=.01*(j%7); process_block(x,1024); }
	check((now()-start)/5<.05,"all 64 bands at 48 kHz, % of a core",(now()-start)/5*100);
	knobs=(struct controls){.width=100,.volume=100}; live=knobs;
	engine=(struct engine){.rate=48000,.channels=2};
	double y[4]={.1,-.2,.3,-.4},z[4]={.1,-.2,.3,-.4};
	process_block(y,2);
	check(!memcmp(y,z,sizeof y),"flat leaves the samples alone",0);
}

int main(int argc,char **argv)
{
	static long long nothing[8192];                    /* say() marks the window for drawing */
	static struct vwin window={.priv=(void *)nothing};
	ui.win=&window;
	setvbuf(stdout,NULL,_IOLBF,0);
	sliders();
	tones();
	double glide=sharpest(0),sudden=sharpest(1);
	check(glide<1e-5,"85 changes during a tone: sharpest edge",glide);
	check(sudden>10*glide,"the same without the glide is caught by this test",sudden);
	settings(argc>1?argv[1]:"/tmp");
	cost();
	return failed!=0;
}
