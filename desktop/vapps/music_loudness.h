/* Even volume for songs that bring no ReplayGain: V-Music listens to them itself, once, as fast as it can and only while the
 * switch is on. Loudness is ITU-R BS.1770's: what the ear hears well counts more, and quiet parts are left out. The filters
 * for any rate use the constants of libebur128 (MIT). */
#include <sys/resource.h>

struct meter {
	int rate,channels,at;
	double pre[5],low[5],memory[2][4];
	double tenth[4],energy,peak;            /* the last four tenths of a second make one measurement */
	float *blocks;
	int count,room;
};

static void meter_set(struct meter *m,int rate,int channels)
{
	m->rate=rate; m->channels=channels;
	double k=tan(M_PI*1681.974450955533/rate),q=.7071752369554196,h=pow(10,3.999843853973347/20),b=pow(h,.4996667741545416);
	double a=1/(1+k/q+k*k);
	m->pre[0]=(h+b*k/q+k*k)*a; m->pre[1]=2*(k*k-h)*a; m->pre[2]=(h-b*k/q+k*k)*a;
	m->pre[3]=2*(k*k-1)*a; m->pre[4]=(1-k/q+k*k)*a;
	k=tan(M_PI*38.13547087602444/rate); q=.5003270373238773; a=1/(1+k/q+k*k);
	m->low[0]=1; m->low[1]=-2; m->low[2]=1; m->low[3]=2*(k*k-1)*a; m->low[4]=(1-k/q+k*k)*a;
}

static inline double metered(const double *f,double *z,double x)
{
	double y=f[0]*x+z[0];
	z[0]=f[1]*x-f[3]*y+z[1];
	z[1]=f[2]*x-f[4]*y;
	return y;
}

/* An `output` for play_file. */
static int meter_sound(void *ctx,double *samples,int n,int rate,int channels)
{
	struct meter *m=ctx;
	if (!m->rate) meter_set(m,rate,channels);
	if (rate!=m->rate || channels!=m->channels) return 0;
	for (int i=0;i<n;i++) {
		for (int c=0;c<channels;c++) {
			double x=samples[i*channels+c];
			m->peak=fmax(m->peak,fabs(x));
			x=metered(m->low,m->memory[c]+2,metered(m->pre,m->memory[c],x));
			m->energy+=x*x;
		}
		if (++m->at<rate/10) continue;
		if (m->count==m->room) {
			float *more=realloc(m->blocks,(m->room+1024)*sizeof *more);
			if (!more) return 0;
			m->blocks=more; m->room+=1024;
		}
		memmove(m->tenth,m->tenth+1,3*sizeof(double));
		m->tenth[3]=m->energy/m->at*(channels==1?2:1);      /* (mono comes out of both sides) */
		m->blocks[m->count++]=(m->tenth[0]+m->tenth[1]+m->tenth[2]+m->tenth[3])/4;
		m->energy=m->at=0;
	}
	return 1;
}

/* Its loudness in LUFS, -99 for silence. */
static double meter_loudness(const struct meter *m)
{
	double gate=pow(10,(-70+.691)/10),sum=0;
	for (int round=0;round<2;round++) {
		int n=0;
		sum=0;
		for (int i=3;i<m->count;i++) if (m->blocks[i]>gate) { sum+=m->blocks[i]; n++; }
		if (!n) return -99;
		sum/=n;
		gate=fmax(gate,sum*.1);
	}
	return -.691+10*log10(sum);
}

/* The gain as ReplayGain would have it. A quiet song with loud moments is raised only as far as those allow. 0 means that
   nobody measured it, so a song that needs none gets a hair. */
static double meter_gain(const struct meter *m)
{
	double loud=meter_loudness(m),gain=loud<-90?0:-18-loud;
	if (m->peak>0) gain=fmin(gain,-20*log10(m->peak)-EVEN_DB);
	gain=fmax(-40,fmin(40,gain));
	return fabs(gain)<1e-3?1e-3:gain;
}

static struct playback weighed;
static struct meter scale;
static pthread_t weigher;
static int weighing,weigh_next,weighs[2];       /* a song is being measured; the first one that was not looked at yet */
static char tried[TRACKS];                      /* ... and the ones that were: one that cannot be read is not tried again and again */

static void *weigh(void *data)
{
	setpriority(PRIO_PROCESS,0,19);             /* (on Linux: of this thread alone) */
	_mm_setcsr(_mm_getcsr()|0x8040);
	play_file(data);
	while (write(weighs[1],"",1)<0 && errno==EINTR) {}
	return NULL;
}

/* The next song without a gain, first the one that plays. V-Media's songs keep the level they were mixed at. */
static void weigh_more(void)
{
	if (weighing || !knobs.normalize) return;
	for (int first=1;;) {
		int id=first && current>=0?current:weigh_next<lib.count?weigh_next++:-1;
		first=0;
		if (id<0) break;
		struct song *s=&lib.songs[id];
		if (s->gain || !s->tagged || tried[id] || music_project(s->path)) continue;
		tried[id]=1;
		scale=(struct meter){0};
		weighed=(struct playback){.notify=-1,.output=meter_sound,.context=&scale};
		snprintf(weighed.path,sizeof weighed.path,"%s",s->path);
		weighing=!pthread_create(&weigher,NULL,weigh,&weighed);
		return;
	}
	if (unsaved) save();
}

static void weighed_one(struct vwin *w,int fd,void *data)
{
	(void)w; (void)data;
	char c;
	if (read(fd,&c,1)!=1) return;
	pthread_join(weigher,NULL);
	weighing=0;
	int id=weighed.stop?-1:library_find(&lib,weighed.path);
	if (id>=0 && !lib.songs[id].gain && !weighed.error) {
		lib.songs[id].gain=meter_gain(&scale);
		unsaved=1;
		if (id==current) change_volume();
	}
	free(scale.blocks);
	scale.blocks=NULL;
	weigh_more();
	redraw();
}

static void stop_weighing(void)
{
	if (!weighing) return;
	weighed.stop=1;
	pthread_join(weigher,NULL);
	free(scale.blocks);
	weighing=0;
}
