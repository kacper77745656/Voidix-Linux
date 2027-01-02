/* What was listened to, when and for how long: a file of its own beside the library with a line for each time. It is only
 * ever added to, so a song that ends costs one small write, and it stays on this computer. Read when its page is opened. */
struct heard { int64_t at; int ms,who,counts; };        /* the start; counts: long enough to be a play */
struct known { const char *path,*title,*artist; };      /* a song of the history, also one that left the library */
static struct heard *heard;
static struct known *known;
static int nheard,heard_room,nknown,*known_table,known_slots,history_read;
static unsigned heard_changes;
static const char history_head[]="V-Music history 1\n";

/* The song that is listened to, over pauses and jumps in it. It counts as played after 30 seconds, or half of a short one. */
static struct { int item; int64_t at; double seconds; } hearing={.item=-1};
enum { ENOUGH=30, WORTH=5 };                    /* seconds: a play; and less than this is only skipping through */

static int known_song(const char *path,const char *title,const char *artist)
{
	if (2*(nknown+1)>known_slots) {
		int slots=known_slots?2*known_slots:256,*table=calloc(slots,sizeof *table);
		struct known *more=table?realloc(known,slots*sizeof *more):NULL;
		if (!more) { free(table); return -1; }
		known=more;
		for (int i=0;i<nknown;i++) {
			unsigned at=vk_number(1,known[i].path,strlen(known[i].path));
			while (table[at&(slots-1)]) at++;
			table[at&(slots-1)]=i+1;
		}
		free(known_table);
		known_table=table; known_slots=slots;
	}
	unsigned at=vk_number(1,path,strlen(path));
	for (;known_table[at&(known_slots-1)];at++) {
		int i=known_table[at&(known_slots-1)]-1;
		if (strcmp(known[i].path,path)) continue;
		if (title) { known[i].title=title; known[i].artist=artist; }
		return i;
	}
	known[nknown]=(struct known){path,title?title:"",artist?artist:""};
	known_table[at&(known_slots-1)]=++nknown;
	return nknown-1;
}

static void hear_of(int64_t at,int ms,int counts,int who)
{
	if (who<0) return;
	if (nheard==heard_room) {
		int room=heard_room?2*heard_room:1024;
		struct heard *more=realloc(heard,room*sizeof *more);
		if (!more) return;
		heard=more; heard_room=room;
	}
	heard[nheard++]=(struct heard){at,ms,who,counts};
}

/* A song of the library. Its names are copied: the library's own go with the song. */
static int known_id(int id)
{
	const struct song *s=&lib.songs[id];
	char *path=strdup(s->path),*title=strdup(s->title),*artist=strdup(s->artist);
	int before=nknown,who=path && title && artist?known_song(path,NULL,NULL):-1;
	if (nknown>before) { known[who].title=title; known[who].artist=artist; }
	else { free(path); free(title); free(artist); }
	return who;
}

static void history_path(char *out,size_t size) { snprintf(out,size,"%s.history",lib.path); }

static void read_history(void)
{
	if (history_read) return;
	history_read=1;
	char path[PATH_MAX+32];
	history_path(path,sizeof path);
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
	struct stat st;
	if (fd<0) return;
	char *text=fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size>INT_MAX?NULL:malloc(st.st_size+1);      /* (kept: the names point into it) */
	ssize_t n=0,got;
	while (text && n<st.st_size && (got=read(fd,text+n,st.st_size-n))>0) n+=got;
	close(fd);
	if (!text) return;
	text[n]=0;
	for (char *line;(line=strsep(&text,"\n"));) {
		char *rest=line;
		int64_t at=strtoll(rest,&rest,10);
		if (rest==line || *rest!='\t') continue;              /* the head, or a line that a power cut left unfinished */
		long ms=strtol(rest,&rest,10),counts=strtol(rest,&rest,10);
		if (*rest++!='\t' || *rest!='/' || ms<0 || ms>INT_MAX || at<=0) continue;
		char *file=strsep(&rest,"\t"),*title=strsep(&rest,"\t");
		if (!rest) continue;
		hear_of(at,ms,counts==1,known_song(file,title,rest));
	}
}

/* How long the worker was heard: from its start to where it is or ended. */
static double heard_now(int ended)
{
	if (audio.probe) return 0;
	int64_t to=ended && !audio.stop && !audio.error?(audio.end>audio.start?audio.end:audio.duration):audio.position;
	return to>audio.start && engine.tempo>0?(to-audio.start)*1e-6/engine.tempo:0;
}

static int counts_as_play(int id,double seconds)
{
	double half=lib.songs[id].duration*.5e-6/(engine.tempo>0?engine.tempo:1);
	return seconds>=(half>0 && half<ENOUGH?half:ENOUGH);
}

/* The song is over, or another one begins. */
static void settle(void)
{
	static int ends_well;
	if (hearing.item<0) return;
	int id=song_of(hearing.item),counts=counts_as_play(id,hearing.seconds);
	struct song *s=&lib.songs[id];
	hearing.item=-1;
	if (counts) { s->plays++; unsaved=1; changes++; }
	if (!writable || (!counts && hearing.seconds<WORTH)) return;
	char path[PATH_MAX+32],line[PATH_MAX+600];
	history_path(path,sizeof path);
	int fd=open(path,O_RDWR|O_APPEND|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);
	if (fd<0) return;
	off_t size=lseek(fd,0,SEEK_END);
	char last='\n';
	if (!ends_well && size>0 && pread(fd,&last,1,size-1)!=1) last=0;
	int ms=fmin(INT_MAX,hearing.seconds*1000);
	int n=snprintf(line,sizeof line,"%s%" PRId64 "\t%d\t%d\t%s\t%s\t%s\n",size?last=='\n'?"":"\n":history_head,hearing.at,ms,counts,s->path,s->title,s->artist);
	ends_well=n<(int)sizeof line && write(fd,line,n)==n;
	close(fd);
	if (!ends_well || !history_read) return;
	hear_of(hearing.at,ms,counts,known_id(id));
	heard_changes++;
}

static void begin_listening(int item)
{
	settle();
	hearing.item=item; hearing.at=time(NULL); hearing.seconds=0;
}

static void forget_history(void)
{
	char path[PATH_MAX+32];
	history_path(path,sizeof path);
	if (unlink(path) && errno!=ENOENT) { say("Could not delete the history."); return; }
	nheard=0;
	history_read=1;
	hearing.seconds=0;
	for (int i=0;i<lib.count;i++) lib.songs[i].plays=lib.songs[i].played=0;
	heard_changes++;
	save();
	say("Your listening history is deleted.");
}

/* ---- added up for the page ---- */

enum { WEEK, MONTH, YEAR, EVER };
static int period,periods_back,history_view;            /* 1: everything in its order, 0: the songs by plays */

struct top { int who,plays; int64_t ms; };
static struct {
	int64_t edge[33],bar[32],ms,before;             /* seconds; milliseconds */
	int bars,plays,songs,ntop,nrows,peak;
	struct top *top;
	int *rows;                                      /* an entry, or -1 - one: the day it is from */
	int64_t first;
	char name[64];
} sums;

static int64_t day_from(struct tm t,int months,int days)
{
	t.tm_mon+=months; t.tm_mday+=days;
	t.tm_hour=t.tm_min=t.tm_sec=0; t.tm_isdst=-1;
	return mktime(&t);
}

static int by_plays(const void *a,const void *b)
{
	const struct top *x=a,*y=b;
	if (x->plays!=y->plays) return y->plays-x->plays;
	if (x->ms!=y->ms) return x->ms<y->ms?1:-1;
	return strcmp(known[x->who].title,known[y->who].title);
}

static int by_time(const void *a,const void *b)
{
	const struct heard *x=heard+*(const int *)a,*y=heard+*(const int *)b;
	return x->at!=y->at?x->at<y->at?1:-1:*(const int *)b-*(const int *)a;
}

/* The days or months of the period and its name. Weeks begin on Monday. */
static void set_period(time_t now)
{
	struct tm t,a,b;
	localtime_r(&now,&t);
	int back=periods_back;
	if (period==WEEK) {
		sums.bars=7;
		for (int i=0;i<=7;i++) sums.edge[i]=day_from(t,0,i-7*back-(t.tm_wday+6)%7);
	} else if (period==MONTH) {
		t.tm_mday=1;
		int64_t end=day_from(t,1-back,0);
		for (sums.bars=0;sums.bars<31 && (sums.edge[sums.bars]=day_from(t,-back,sums.bars))<end;) sums.bars++;
		sums.edge[sums.bars]=end;
	} else {
		time_t first=sums.first?sums.first:now;
		localtime_r(&first,&a);
		int years=period==EVER?fmin(12,t.tm_year-a.tm_year+1):1;
		t.tm_mday=1; t.tm_mon=0;
		sums.bars=years>1?years:12;
		for (int i=0;i<=sums.bars;i++) sums.edge[i]=years>1?day_from(t,12*(i-years+1),0):day_from(t,i-12*back,0);
		if (period==EVER) sums.edge[0]=0;
	}
	time_t from=sums.edge[0],to=sums.edge[sums.bars]-1;
	localtime_r(&from,&a); localtime_r(&to,&b);
	char start[24],end[24];
	if (period==EVER) strcpy(sums.name,"All time");
	else if (period==YEAR) strftime(sums.name,sizeof sums.name,"%Y",&b);
	else if (period==MONTH) strftime(sums.name,sizeof sums.name,"%B %Y",&b);
	else if (back<2) strcpy(sums.name,back?"Last week":"This week");
	else {
		strftime(start,sizeof start,a.tm_mon==b.tm_mon?"%e":"%e %b",&a); strftime(end,sizeof end,"%e %b %Y",&b);
		snprintf(sums.name,sizeof sums.name,"%s - %s",start+strspn(start," "),end+strspn(end," "));
	}
}

static void add_up(void)
{
	static struct { unsigned changes,heard; int period,back,view,live; int64_t day; } last={.period=-1},now;
	read_history();
	time_t today=time(NULL);
	struct tm t;
	localtime_r(&today,&t);
	double live=hearing.item<0?0:hearing.seconds+(active && !audio.probe?heard_now(0):0);
	memset(&now,0,sizeof now);
	now.changes=changes; now.heard=heard_changes; now.period=period; now.back=periods_back; now.view=history_view;
	now.live=hearing.item<0?-1:live/10; now.day=day_from(t,0,0);
	if (!memcmp(&now,&last,sizeof now)) return;
	last=now;
	/* The song that is playing is in it already, as far as it was heard. */
	int count=nheard;
	if (hearing.item>=0) {
		int id=song_of(hearing.item),counts=counts_as_play(id,live);
		if (counts || live>=WORTH) hear_of(hearing.at,live*1000,counts,known_id(id));
	}
	sums.first=0;
	for (int i=0;i<nheard;i++) if (!sums.first || heard[i].at<sums.first) sums.first=heard[i].at;
	set_period(today);
	int64_t from=sums.edge[0],to=sums.edge[sums.bars],earlier=from-(to-from);
	if (period==EVER) for (int i=0;i<lib.count;i++) if (lib.songs[i].plays) known_id(i);
	struct top *all=calloc(nknown+1,sizeof *all);
	int *rows=malloc((2*(size_t)nheard+1)*sizeof *rows);
	free(sums.top); free(sums.rows);
	sums.top=all; sums.rows=rows;
	memset(sums.bar,0,sizeof sums.bar);
	sums.ms=sums.before=0;
	sums.plays=sums.songs=sums.ntop=sums.nrows=sums.peak=0;
	if (!all || !rows) { nheard=count; return; }
	for (int i=0;i<nknown;i++) all[i].who=i;
	for (int i=0;i<nheard;i++) {
		const struct heard *h=heard+i;
		if (h->at>=earlier && h->at<from) sums.before+=h->ms;
		if (h->at<from || h->at>=to) continue;
		int bar=0;
		while (bar+1<sums.bars && h->at>=sums.edge[bar+1]) bar++;
		sums.bar[bar]+=h->ms; sums.ms+=h->ms;
		all[h->who].ms+=h->ms; all[h->who].plays+=h->counts;
		rows[sums.nrows++]=i;
	}
	for (int i=0;i<sums.bars;i++) if (sums.bar[i]>sums.bar[sums.peak]) sums.peak=i;
	for (int i=0;i<nknown;i++) {
		if (period==EVER) {                     /* (with the plays from before there was a history) */
			int id=library_find(&lib,known[i].path);
			if (id>=0 && (int)lib.songs[id].plays>all[i].plays) all[i].plays=lib.songs[id].plays;
		}
		if (!all[i].plays && !all[i].ms) continue;
		sums.plays+=all[i].plays; sums.songs++;
		if (all[i].plays) all[sums.ntop++]=all[i];
	}
	qsort(all,sums.ntop,sizeof *all,by_plays);
	if (history_view) {
		qsort(rows,sums.nrows,sizeof *rows,by_time);
		/* A line for each day, made from the end so that nothing is in the way. */
		int days=0,n=sums.nrows;
		int64_t *day=malloc((n+1)*sizeof *day);
		for (int i=0;i<n && day;i++) {
			time_t at=heard[rows[i]].at;
			localtime_r(&at,&t);
			day[i]=day_from(t,0,0);
			days+=!i || day[i]!=day[i-1];
		}
		for (int i=n-1,to=n+days;i>=0 && day;i--) {
			int e=rows[i];
			rows[--to]=e;
			if (!i || day[i]!=day[i-1]) rows[--to]=-1-e;
		}
		if (day) sums.nrows+=days;
		free(day);
	}
	/* (The entry of the running song is only looked up by number below, so its place may be used again.) */
	nheard=count;
}
