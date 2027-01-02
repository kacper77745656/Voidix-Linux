/* V-Music's listening history, the file of the albums of one's own, the measured loudness and how the sound goes over when a
   setting changes, in the app's own code. Under 10 s. Run it with tests/audio/eq.sh music (see there). */
#define main vmusic_main
#include "../../desktop/vapps/music.c"
#undef main

static int failed;
static void check(int ok,const char *what,double value)
{
	printf("%s %s (%.4g)\n",ok?"ok  ":"FAIL",what,value);
	failed+=!ok;
}

static void name_song(int i,const char *title)
{
	struct song *s=&lib.songs[i];
	char path[64];
	snprintf(path,sizeof path,"/music/%s.wav",title);
	s->path=strdup(path);
	strcpy(s->title,title); strcpy(s->artist,"Artist"); strcpy(s->album,"Album");
	s->duration=180000000;
}

/* ---- loudness ---- */

static double measured(int rate,int channels,double db,double hz,double seconds,double quiet_ends)
{
	struct meter m={0};
	double block[2048];
	int64_t all=(seconds+2*quiet_ends)*rate;
	for (int64_t at=0;at<all;at+=512) {
		for (int i=0;i<512;i++) {
			double t=(double)(at+i)/rate,level=t<quiet_ends || t>=quiet_ends+seconds?db-13:db;
			for (int c=0;c<channels;c++) block[i*channels+c]=pow(10,level/20)*sin(2*M_PI*hz*t);
		}
		meter_sound(&m,block,512,rate,channels);
	}
	double loud=meter_loudness(&m);
	free(m.blocks);
	return loud;
}

static void loudness(void)
{
	static const int rates[]={22050,44100,48000,96000,192000};
	double off=0;
	for (int r=0;r<5;r++) off=fmax(off,fabs(measured(rates[r],2,-23,1000,5,0)+23));
	check(off<.1,"a 1 kHz tone at -23 dBFS is -23 LUFS at 5 rates (EBU 3341, case 1): dB off",off);
	off=fabs(measured(48000,2,-23,1000,60,10)+23);
	check(off<.1,"quiet ends are left out (EBU 3341, case 3): dB off",off);
	off=fabs(measured(48000,1,-23,1000,5,0)-measured(48000,2,-23,1000,5,0));
	check(off<.01,"mono is as loud as the same in both channels: dB off",off);
	struct meter m={0};
	double none[2048]={0};
	for (int i=0;i<500;i++) meter_sound(&m,none,1024,48000,2);
	check(meter_gain(&m)>0 && meter_gain(&m)<.01,"silence is measured and left as it is",meter_gain(&m));
	m.peak=1;                                       /* quiet all through but for one full peak */
	for (int i=0;i<m.count;i++) m.blocks[i]=1e-4;
	check(fabs(meter_gain(&m)+EVEN_DB)<.01,"a quiet song with a loud peak is not pushed over it",meter_gain(&m));
	free(m.blocks);
}

/* ---- changes while a tone plays ---- */

/* The sharpest bend in a 200 Hz tone in the 85 ms after a change, as a multiple of the sharpest before and long after it. */
static double roughness(void (*change)(void))
{
	static double out[2*96000];
	double phase=0;
	close_output(0);
	engine.rate=48000; engine.channels=2; engine.factor=0;
	knobs=(struct controls){.width=100,.room=45,.bass=4};
	knobs.peaks[0]=(struct peak){1000,30,10}; knobs.count=1;
	current=0;
	lib.songs[0].gain=0;
	change_volume();
	for (int b=0;b<180;b++) {
		if (b==45) { change(); change_volume(); }
		for (int i=0;i<512;i++,phase+=2*M_PI*200/48000) { out[2*(b*512+i)]=.4*sin(phase); out[2*(b*512+i)+1]=.25*sin(phase+1); }
		process_block(out+2*b*512,512);
	}
	double steady=0,now=0;
	for (int i=12000;i<180*512;i++) {
		double bend=fabs(out[2*i]-2*out[2*i-2]+out[2*i-4]);
		if (i<45*512 || i>=130*512) steady=fmax(steady,bend);
		else if (i<45*512+4096) now=fmax(now,bend);
	}
	return now/steady;
}

static void louder(void) { lib.songs[0].gain=6; knobs.normalize=1; }
static void wet(void) { knobs.wet=60; }
static void narrow(void) { knobs.width=0; }
static void mono(void) { knobs.mono=1; }
static void everything(void) { knobs=(struct controls){.width=160,.room=80,.wet=30,.preamp=-60,.tone={60,0,-60}}; }

static void changes_of_sound(void)
{
	struct { void (*change)(void); const char *name; } all[]={{louder,"another song's gain"},{wet,"reverb on"},{narrow,"width 0"},
		{mono,"mono"},{everything,"all at once"}};
	char what[96];
	for (int i=0;i<5;i++) {
		double r=roughness(all[i].change);
		snprintf(what,sizeof what,"%s does not click: the curve bends at most this much more",all[i].name);
		check(r<1.5,what,r);
	}
	knobs=(struct controls){.width=100,.room=45};
	close_output(0);
}

/* ---- the history ---- */

static int64_t day(int year,int month,int day) { return mktime(&(struct tm){.tm_year=year-1900,.tm_mon=month-1,.tm_mday=day,.tm_isdst=-1}); }

static void periods(void)
{
	setenv("TZ","CET-1CEST,M3.5.0,M10.5.0/3",1);
	tzset();
	time_t now=day(2027,1,2)+50000;
	sums.first=day(2024,5,5);
	period=WEEK; periods_back=0;
	set_period(now);
	check(sums.bars==7 && sums.edge[0]==day(2026,12,28) && sums.edge[7]==day(2027,1,4),"a week runs from Monday to Sunday",sums.bars);
	periods_back=2;
	set_period(now);
	check(!strcmp(sums.name,"14 - 20 Dec 2026"),sums.name,0);
	periods_back=1;
	set_period(day(2027,1,6));
	check(!strcmp(sums.name,"Last week") && sums.edge[0]==day(2026,12,28),sums.name,0);
	periods_back=0;
	set_period(day(2027,3,28)+50000);                  /* the clocks change that Sunday: 23 hours */
	check(sums.edge[7]-sums.edge[6]==23*3600 && sums.edge[7]==day(2027,3,29),"a day of 23 hours",sums.edge[7]-sums.edge[6]);
	period=MONTH; periods_back=11;
	set_period(now);
	check(sums.bars==28 && sums.edge[0]==day(2026,2,1) && sums.edge[28]==day(2026,3,1) && !strcmp(sums.name,"February 2026"),sums.name,sums.bars);
	periods_back=1;
	set_period(day(2027,3,31));                        /* a month before the 31st there is none */
	check(sums.bars==28 && !strcmp(sums.name,"February 2027"),sums.name,sums.bars);
	period=YEAR; periods_back=1;
	set_period(now);
	check(sums.bars==12 && sums.edge[0]==day(2026,1,1) && sums.edge[12]==day(2027,1,1) && !strcmp(sums.name,"2026"),sums.name,sums.bars);
	period=EVER; periods_back=0;
	set_period(now);
	check(sums.bars==4 && sums.edge[0]==0 && sums.edge[1]==day(2025,1,1) && sums.edge[4]==day(2028,1,1),"all time has a column a year",sums.bars);
}

static void history(const char *folder)
{
	snprintf(lib.path,sizeof lib.path,"%s/library",folder);
	char path[PATH_MAX+32];
	history_path(path,sizeof path);
	static const char *const titles[]={"One","Two","Three"};
	for (int i=0;i<3;i++) name_song(i,titles[i]);
	lib.count=3; lib.indexed=0; writable=1;
	engine.tempo=1;
	time_t now=time(NULL);
	struct tm t;
	localtime_r(&now,&t);
	int64_t today=day_from(t,0,0);
	FILE *f=fopen(path,"w");
	fputs(history_head,f);
	fprintf(f,"%lld\t60000\t1\t/music/One.wav\tOne\tArtist\n",(long long)today);
	fprintf(f,"%lld\t120000\t1\t/music/One.wav\tOne\tArtist\n",(long long)today+1);
	fprintf(f,"%lld\t6000\t0\t/music/Two.wav\tTwo\tArtist\n",(long long)today+2);
	fprintf(f,"%lld\t3600000\t1\t/gone/Old.wav\tOld\tNobody\n",(long long)day_from(t,0,-400));
	fprintf(f,"nonsense\n\n-5\t1\t1\t/x\ty\tz\n%lld\t999999999999999999999\t1\t/x\ty\tz\n",(long long)today);
	fprintf(f,"%lld\t100000\t1\t/music/Thr",(long long)today+3);       /* the power went */
	fclose(f);
	period=WEEK; periods_back=0; history_view=0;
	add_up();
	check(nheard==4,"broken lines of the history are left out",nheard);
	check(sums.ms==186000 && sums.plays==2 && sums.songs==2,"this week: 186 s",sums.ms);
	check(sums.ntop==1 && !strcmp(known[sums.top[0].who].title,"One") && sums.top[0].plays==2,"a song heard for 6 s is no play",sums.ntop);
	check(sums.bar[(t.tm_wday+6)%7]==186000,"... on today's column",sums.bar[(t.tm_wday+6)%7]);
	lib.songs[2].plays=9;                              /* from before there was a history */
	period=EVER;
	add_up();
	check(sums.ms==3786000 && sums.plays==12 && sums.ntop==3 && sums.top[0].plays==9 && !strcmp(known[sums.top[2].who].title,"Old"),
	      "all time has the old plays and the songs that left",sums.plays);
	/* The song that is heard now is in it, and is there once when it is over. */
	period=WEEK;
	begin_listening(1);
	hearing.seconds=45;
	add_up();
	check(sums.ms==231000 && sums.plays==3 && nheard==4,"the song that plays counts already",sums.ms);
	settle();
	changes++;
	add_up();
	check(sums.ms==231000 && sums.plays==3 && nheard==5 && lib.songs[1].plays==1,"... and once it is over",sums.ms);
	begin_listening(0); hearing.seconds=3; settle();
	check(nheard==5,"skipped after 3 s: nothing is kept",nheard);
	begin_listening(0); hearing.seconds=29; settle();
	check(nheard==6 && !heard[5].counts && lib.songs[0].plays==0,"29 s of 3 minutes are time but no play",nheard);
	lib.songs[0].duration=20000000;
	begin_listening(0); hearing.seconds=10; settle();
	check(nheard==7 && heard[6].counts,"half of a short song is a play",nheard);
	history_view=1;
	add_up();
	int days=0;
	for (int i=0;i<sums.nrows;i++) days+=sums.rows[i]<0;
	check(sums.nrows==7 && days==1 && sums.rows[0]==-1-sums.rows[1],"the days are lines of their own in the history",sums.nrows);
	/* Read again from the file, the line the power cut is still the only one that is missing. */
	nheard=history_read=0; heard_changes++; history_view=0;
	add_up();
	check(nheard==7 && sums.ms==270000,"the file says the same",nheard);
	forget_history();
	add_up();
	check(access(path,F_OK) && !nheard && !sums.plays && !lib.songs[2].plays,"deleted",nheard);
}

/* A hundred thousand plays, ten years of six hours a day. */
static void big(void)
{
	nheard=0;
	time_t now=time(NULL);
	char path[64];
	for (int i=0;i<2000;i++) {
		snprintf(path,sizeof path,"/music/%d.wav",i);
		known_song(strdup(path),"T","A");
	}
	for (int i=0;i<100000;i++) hear_of(now-i*3000LL,200000,1,nknown-1-i%2000);
	double began=seconds();
	period=EVER; history_view=1; heard_changes++;
	add_up();
	check(seconds()-began<.25 && sums.plays==100000,"100,000 plays are added up in this many seconds",seconds()-began);
}

/* ---- the file of the albums ---- */

static int same(const struct sound *a,const struct sound *b)
{
	struct knob x[SOUND_KNOBS+3*PEAKS],y[SOUND_KNOBS+3*PEAKS];
	struct sound p=*a,q=*b;
	int n=knobs_of(&p,x),m=knobs_of(&q,y);
	n+=peaks_of(&p,x+n); m+=peaks_of(&q,y+m);
	if (n!=m) return 0;
	for (int i=0;i<n;i++) if (*x[i].at!=*y[i].at) return 0;
	return 1;
}

static void drop_albums(void)
{
	while (nalbums) { free(albums[nalbums-1].tracks); free(albums[nalbums-1].cover); albums[--nalbums]=(struct album){0}; }
}

static void albums_file(void)
{
	char path[PATH_MAX+32],whole[65536];
	struct sound made[3];
	for (int i=0;i<3;i++) {
		struct knob k[SOUND_KNOBS+3*PEAKS];
		made[i]=(struct sound){0};
		int n=knobs_of(&made[i],k);
		for (int j=0;j<n;j++) *k[j].at=k[j].min+rand()%(k[j].max-k[j].min+1);
		made[i].fx.count=i?i==1?3:PEAKS:0;
		n=peaks_of(&made[i],k);
		for (int j=0;j<n;j++) *k[j].at=k[j].min+rand()%(k[j].max-k[j].min+1);
		made[i].on=1;
	}
	drop_albums();
	strcpy(albums[0].name,"First"); strcpy(albums[1].name,"Zwei, drei");
	nalbums=2;
	for (int i=0;i<3;i++) {
		set_sound(album_add(0,2-i),&made[i]);
		if (i) album_add(1,i);
	}
	save_albums();
	check(!albums_changed,"the albums are saved",nalbums);
	drop_albums();
	open_albums();
	int ok=!albums_shut && nalbums==2 && albums[0].count==3 && albums[1].count==2 && !strcmp(albums[1].name,"Zwei, drei");
	for (int i=0;i<3 && ok;i++) ok=albums[0].tracks[i].song==2-i && same(albums[0].tracks[i].sound,&made[i]);
	check(ok,"and come back with every setting",albums[0].count);
	/* Cut off anywhere or with a byte turned, it is either read or refused, and nothing goes out of its place. */
	albums_path(path,sizeof path);
	FILE *f=fopen(path,"r");
	size_t size=fread(whole,1,sizeof whole,f);
	fclose(f);
	int refused=0;
	for (int i=0;i<3000;i++) {
		char copy[65536];
		memcpy(copy,whole,size);
		size_t n=i&1?rand()%size:size;
		for (int k=0;k<3 && !(i&1);k++) copy[rand()%size]=rand();
		drop_albums();
		f=fmemopen(copy,n?n:1,"r");
		refused+=!parse_albums(f);
		fclose(f);
		for (int a=0;a<nalbums;a++) for (int t=0;t<albums[a].count;t++) {
			struct sound *s=albums[a].tracks[t].sound;
			if (s && (s->fx.count<0 || s->fx.count>PEAKS || s->speed<50 || s->speed>200)) failed++;
		}
	}
	check(refused>1000,"3000 damaged files: refused",refused);
	drop_albums();
}

/* Songs of an album keep their places and sounds when others leave the library. */
static void items(void)
{
	check(item_of(5,-1)==5 && song_of(item_of(5,3))==5 && album_of(item_of(5,3))==3 && album_of(-1)==-1 && album_of(5)==-1,"items",item_of(5,3));
	static int now[TRACKS];
	now[0]=-1; now[1]=0; now[2]=1;
	strcpy(albums[0].name,"A"); strcpy(albums[1].name,"B");
	nalbums=2;
	for (int i=0;i<3;i++) album_add(1,2-i);
	struct sound s={.on=1,.speed=77};
	set_sound(track_of(1,1),&s);
	albums_renumber(now);
	check(albums[1].count==2 && albums[1].tracks[0].song==1 && albums[1].tracks[1].song==0 && albums[1].tracks[1].sound->speed==77,
	      "songs get other numbers",albums[1].count);
	int list[]={item_of(0,1),item_of(1,0),1};
	check(keep(list,3,now)==2 && list[0]==item_of(0,0) && list[1]==0,"... in the queue too",list[0]);
	int after[]={item_of(0,1),item_of(1,0),item_of(1,-1)};
	without_album(after,3,0);
	check(after[0]==item_of(0,0) && after[1]==1 && after[2]==1,"an album that goes leaves its songs in the queue",after[0]);
}

int main(int argc,char **argv)
{
	static long long nothing[8192];                    /* say() marks the window for drawing */
	static struct vwin window={.priv=(void *)nothing};
	if (argc<2) return 2;
	ui.win=&window;
	setvbuf(stdout,NULL,_IOLBF,0);
	halted=eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK);
	name_song(0,"One");
	lib.count=1;
	loudness();
	changes_of_sound();
	periods();
	lib.count=0;
	history(argv[1]);
	big();
	nheard=0;
	albums_file();
	items();
	printf(failed?"%d failed\n":"V-Music: history, albums, loudness and changes of the sound passed\n",failed);
	return failed!=0;
}
