#include <alsa/asoundlib.h>
#include <poll.h>
#include <sys/eventfd.h>
#include "stretch.h"
#include "music_timing.h"
#include "vaudio/limit.h"               /* core/vaudio/limit.h */
#include "music_room.h"

static const int frequencies[]={31,63,125,250,500,1000,2000,4000,8000,16000};
/* Two centres of an octave apart: 16 bands from one end of hearing to the other. */
static const int centres[]={20,31,50,80,125,200,315,500,800,1250,2000,3150,5000,8000,12500,20000};
enum { FINE=16, PEAKS=20 };
/* Levels of the equalizer are tenths of a dB, and Q is in tenths. */
struct peak { int hz,gain,q; };
struct controls {
	int tone[3],gain[10],fine[FINE],preamp,bypass,count;
	struct peak peaks[PEAKS];
	int bass,width,mono,room,wet,volume,normalize;
};
static struct controls knobs={.width=100,.volume=100,.room=45},live;
static double live_gain;                 /* of the song that plays, for even volume */
static pthread_mutex_t control_lock=PTHREAD_MUTEX_INITIALIZER;
static atomic_int rendering;
static atomic_int spectrum_on,spectrum[24],sample_rate=48000;

static void analyze(const double *samples,int frames,int channels,int rate)
{
	if (frames<64) return;
	for (int i=0;i<24;i++) {
		double freq=50*pow(300.,i/23.);
		double coefficient=2*cos(2*M_PI*freq/rate);
		double a=0,b=0;
		for (int j=0;j<frames;j++) {
			double value=samples[j*channels]+coefficient*a-b;
			b=a; a=value;
		}
		double power=(a*a+b*b-coefficient*a*b)/frames/frames;
		spectrum[i]=freq>=rate*.5?0:fmin(48,fmax(0,57+10*log10(power+1e-12)));
	}
}

static int quality,formants;
static int speed=100,pitch,tape,crossfade;
static int64_t loop_a=-1,loop_b=-1;
static const char no_output[]="Cannot start audio. Check the output device.";
static long long deadline;

static void change_volume(void)
{
	knobs.volume=volume;
	pthread_mutex_lock(&control_lock);
	live=knobs;
	live_gain=current<0?0:lib.songs[current].gain;
	pthread_mutex_unlock(&control_lock);
	redraw();
}

struct biquad { double b0,b1,b2,a1,a2,z1[2],z2[2]; int on; };
static struct biquad coefficients(int hz,double db,double q,int rate)
{
	if (!db || hz*2>=rate) return (struct biquad){.b0=1};
	double w=2*M_PI*hz/rate,a=pow(10,db/40.),alpha=sin(w)*5/q;
	double scale=1/(1+alpha/a);
	return (struct biquad){.b0=(1+alpha*a)*scale,.b1=-2*cos(w)*scale,.a1=-2*cos(w)*scale,
	                        .b2=(1-alpha*a)*scale,.a2=(1-alpha/a)*scale,.on=1};
}

/* Butterworth shelves. The low and high bands keep their requested
   gain all the way to the ends of the spectrum. */
static struct biquad shelf(int hz,double db,int high,int rate)
{
	double w=2*M_PI*fmin(hz,.4*rate)/rate;
	double a=pow(10,db/40.),c=cos(w),beta=sqrt(2*a)*sin(w);
	double sign=high?1:-1;
	double numerator=a+1+sign*(a-1)*c;
	double denominator=a+1-sign*(a-1)*c;
	double scale=1/(denominator+beta);
	return (struct biquad){
		.b0=a*(numerator+beta)*scale,
		.b1=-2*a*(sign*(a-1)+(a+1)*c)*scale,
		.b2=a*(numerator-beta)*scale,
		.a1=2*(sign*(a-1)-(a+1)*c)*scale,
		.a2=(denominator-beta)*scale,.on=1
	};
}

/* How much power a filter passes at a frequency given as cos and sin. */
static double passed(const struct biquad *b,double c,double s)
{
	double x=(b->b0+b->b2)*c+b->b1,y=(b->b0-b->b2)*s,u=(1+b->a2)*c+b->a1,v=(1-b->a2)*s;
	return (x*x+y*y)/(u*u+v*v);
}

/* One of the 16. A digital filter is squeezed towards half the sample rate; without a width that makes up for it the curve
   would sag 4 dB between the top bands. */
static struct biquad fine_band(int hz,double db,int rate)
{
	double w=2*M_PI*hz/rate,half=asinh(.5/1.25);
	return coefficients(hz,db,5/sinh(fmin(3,half*w/sin(w))),rate);
}

/* Bands this close spill into each other: ten sliders at +3 dB would add up to well over that. So the
   filters are solved for, and the sound at each centre has the level its slider shows. */
static void solve_fine(struct biquad *out,const int *want,int rate)
{
	enum { N=FINE };
	double c[N],s[N],level[N]={0},spill[N][N];
	int any=0,n=0;
	for (int i=0;i<N;i++) {
		any|=want[i];
		out[i]=(struct biquad){.b0=1};
		if (centres[i]*2<rate) n=i+1;
		c[i]=cos(2*M_PI*centres[i]/rate); s[i]=sin(2*M_PI*centres[i]/rate);
	}
	if (!any) return;
	for (int k=0;k<n;k++) {
		struct biquad b=fine_band(centres[k],6,rate);
		for (int i=0;i<n;i++) spill[i][k]=10*log10(passed(&b,c[i],s[i]))/6;
	}
	/* The spill grows almost evenly with the level, so a few corrections are enough. */
	for (int round=0;round<4;round++) {
		double m[N][N+1];
		for (int i=0;i<n;i++) {
			double now=0;
			for (int k=0;k<n;k++) if (out[k].on) now+=10*log10(passed(out+k,c[i],s[i]));
			memcpy(m[i],spill[i],n*sizeof(double));
			m[i][n]=want[i]*.1-now;
		}
		for (int k=0;k<n;k++) for (int i=k+1;i<n;i++) {      /* every band is strongest at its own centre */
			double f=m[i][k]/m[k][k];
			for (int j=k;j<=n;j++) m[i][j]-=f*m[k][j];
		}
		for (int i=n-1;i>=0;i--) {
			for (int j=i+1;j<n;j++) m[i][n]-=m[i][j]*m[j][n];
			m[i][n]/=m[i][i];
			level[i]=fmax(-24,fmin(24,level[i]+m[i][n]));
			out[i]=fine_band(centres[i],level[i],rate);
		}
	}
}

enum { MAX_FILTERS=3+10+FINE+PEAKS+1, GLIDE=1024 };

/* ReplayGain brings songs to -18 LUFS. Even volume aims at -14, as most players do: -18 makes everything quiet. */
#define EVEN_DB 4

/* Every band has a place of its own, so that turning one on or off leaves the memory of the others alone. */
static int filters(struct biquad *out,const struct controls *c,int rate)
{
	int count=0;
	for (int i=0;i<MAX_FILTERS;i++) out[i]=(struct biquad){.b0=1};
	if (!c->bypass) {
		if (c->tone[0]) out[0]=shelf(200,c->tone[0]*.1,0,rate);
		if (c->tone[1]) out[1]=coefficients(1000,c->tone[1]*.1,7,rate);
		if (c->tone[2]) out[2]=shelf(5000,c->tone[2]*.1,1,rate);
		for (int i=0;i<10;i++) out[3+i]=coefficients(frequencies[i],c->gain[i]*.1,14,rate);
		solve_fine(out+13,c->fine,rate);
		for (int i=0;i<c->count;i++) out[13+FINE+i]=coefficients(c->peaks[i].hz,c->peaks[i].gain*.1,c->peaks[i].q,rate);
	}
	out[MAX_FILTERS-1]=coefficients(90,c->bass,7,rate);
	for (int i=0;i<MAX_FILTERS;i++) count+=out[i].on;
	return count;
}

/* The audio worker owns the device, the outgoing overlap and all filter history. */
static struct engine {
	snd_pcm_t *pcm;
	int rate,channels;
	double *tail,*incoming;
	int stored,read,overlap;
	int64_t sent,last,unsent;
	int fade,voidengine,voice;
	atomic_int follow;                   /* a song comes after this one: the output stays open for it */
	struct stretch *stretch;
	double gain,tempo,ratio;
	struct controls applied,before;      /* the settings in use, and the ones a change came from */
	struct biquad eq[MAX_FILTERS],old[MAX_FILTERS];
	int bands,initialized,glide,known;   /* known: `applied` is what the sound before this had */
	double factor,from;
	struct limit limit;
	int lead;                            /* frames of the limiter's delay that are still empty */
	struct room room;
	int echoing;
	AVFilterGraph *graph;
	AVFilterContext *input,*output;
	AVFrame *frame;
} engine;

static int32_t clip_sample(double x)
{
	return x>=INT32_MAX?INT32_MAX:x<=INT32_MIN?INT32_MIN:(int32_t)lrint(x);
}

/* The filters that do something, close together, with both channels of a frame side by side. Only for one block:
   put_back() returns their memory. */
typedef double both __attribute__((vector_size(16)));
struct chain {
	int n;
	struct link { both b0,b1,b2,a1,a2,z1,z2; struct biquad *of; } link[MAX_FILTERS];
};

static void take(struct chain *c,struct biquad *b)
{
	c->n=0;
	for (struct biquad *end=b+MAX_FILTERS;b<end;b++) if (b->on)
		c->link[c->n++]=(struct link){{b->b0,b->b0},{b->b1,b->b1},{b->b2,b->b2},{b->a1,b->a1},{b->a2,b->a2},
		                              {b->z1[0],b->z1[1]},{b->z2[0],b->z2[1]},b};
}

static void put_back(const struct chain *c)
{
	for (int i=0;i<c->n;i++) for (int ch=0;ch<2;ch++) {
		c->link[i].of->z1[ch]=c->link[i].z1[ch];
		c->link[i].of->z2[ch]=c->link[i].z2[ch];
	}
}

static inline both through(struct chain *c,both x)
{
	for (struct link *b=c->link,*end=b+c->n;b<end;b++) {
		both y=b->b0*x+b->z1;
		b->z1=b->b1*x-b->a1*y+b->z2;
		b->z2=b->b2*x-b->a2*y;
		x=y;
	}
	return x;
}

/* `to`, and during a change as much of `from` as is still there. */
static inline double blend(double to,double from,double left) { return to+(from-to)*left; }
/* 1 to 0 without a corner at either end. */
static inline double smooth(double left) { return left*left*(3-2*left); }

static void process_block(double *samples,int n)
{
	struct engine *e=&engine;
	pthread_mutex_lock(&control_lock);
	struct controls c=live;
	double gain=live_gain;
	pthread_mutex_unlock(&control_lock);
	if (!e->initialized || (!e->glide && (memcmp(&c,&e->applied,sizeof c) || gain!=e->gain))) {
		/* Filters, level, room and width go over from the old ones to the new ones: a sudden change clicks. Each filter
		   goes on with its own memory, also from one song to the next. */
		memcpy(e->old,e->eq,sizeof e->old);
		e->from=e->factor;
		e->bands=filters(e->eq,&c,e->rate);
		for (int k=0;k<MAX_FILTERS;k++) if (e->eq[k].on) {
			memcpy(e->eq[k].z1,e->old[k].z1,sizeof e->eq[k].z1);
			memcpy(e->eq[k].z2,e->old[k].z2,sizeof e->eq[k].z2);
		}
		e->factor=c.volume*.01*pow(10,((c.normalize && gain?gain+EVEN_DB:0)+(c.bypass?0:c.preamp*.1))/20.);
		int same=!e->known || (e->factor==e->from && !memcmp(&c,&e->applied,sizeof c));
		e->glide=same?0:GLIDE;
		e->before=same?c:e->applied;
		e->applied=c;
		e->gain=gain;
		e->initialized=e->known=1;
	}
	c=e->applied;
	const struct controls *b=&e->before;
	int wet=c.wet || (e->glide && b->wet),step=e->channels;
	if (wet && !e->echoing) {                   /* what the room heard some time ago does not come back */
		if (!e->room.line && !room_open(&e->room,e->rate)) wet=0;
		room_empty(&e->room);
	}
	e->echoing=wet;
	int sides=step==2 && (c.width!=100 || c.mono || (e->glide && (b->width!=100 || b->mono)));
	if (!e->bands && !e->glide && !wet && !sides) {
		if (e->factor==1) return;
		for (int i=0;i<n*step;i++) samples[i]*=e->factor;
		return;
	}
	struct chain now,was;
	take(&now,e->eq);
	was.n=0;
	if (e->glide) take(&was,e->old);
	int glide=e->glide;
	for (int i=0;i<n;i++) {
		double *at=samples+i*step,left=e->glide?smooth(--e->glide/(double)GLIDE):0;       /* how much of the old settings is still there */
		both in={at[0],step==2?at[1]:0},v=through(&now,in*e->factor);
		if (left) v+=(through(&was,in*e->from)-v)*left;
		at[0]=v[0];
		if (step==2) at[1]=v[1];
	}
	put_back(&now);
	put_back(&was);
	if (!wet && !sides) return;
	double heard[2048],echo[2048];
	if (wet) {
		if (e->room.percent!=c.room) room_size(&e->room,c.room);
		int opens=b->wet?0:glide;                  /* the sound comes into an empty room softly too */
		for (int i=0;i<n;i++) {
			double in=opens?1-smooth(--opens/(double)GLIDE):1;
			heard[2*i]=samples[i*step]*in; heard[2*i+1]=samples[i*step+step-1]*in;
		}
		room_run(&e->room,heard,echo,n);
	}
	for (int i=0;i<n;i++) {
		double *at=samples+i*step,left=glide?smooth(--glide/(double)GLIDE):0;
		if (wet) {
			double mix=blend(c.wet,b->wet,left)*.01;
			if (step==1) at[0]+=((echo[2*i]+echo[2*i+1])*.5-at[0])*mix;
			else for (int ch=0;ch<2;ch++) at[ch]+=(echo[2*i+ch]-at[ch])*mix;
		}
		if (sides) {
			double mid=(at[0]+at[1])*.5,side=(at[0]-at[1])*blend(c.mono?0:c.width,b->mono?0:b->width,left)*.005;
			at[0]=mid+side; at[1]=mid-side;
		}
	}
}

static void close_output(int drain)
{
	struct engine *e=&engine;
	if (e->pcm) {
		if (drain) snd_pcm_drain(e->pcm);
		else snd_pcm_drop(e->pcm);
		snd_pcm_close(e->pcm);
	}
	free(e->tail); free(e->incoming);
	room_close(&e->room);
	e->incoming=NULL; e->overlap=0;
	e->pcm=NULL; e->tail=NULL;
	e->stored=e->read=e->echoing=0;
	memset(e->eq,0,sizeof e->eq);
	e->bands=e->initialized=e->glide=e->known=0;
	e->lead=LIMIT_AHEAD;
	limit_reset(&e->limit,e->channels,e->rate?e->rate:48000);
}

/* The queue is filled up and left alone until a good part of it has played. (ALSA's own wait is woken at every step of the
   mixer, 50 times a second.) */
enum { QUEUE_MS=240, REST_MS=100 };
static int halted=-1;                       /* an eventfd: readable when the playing is to stop, which ends the rest */

static void halt(void)
{
	audio.stop=1;
	eventfd_write(halted,1);
}

static int write_pcm(void *ctx,const double *data,int n)
{
	struct engine *e=ctx;
	while (n>0 && !audio.stop) {
		int32_t pcm[2048];
		snd_pcm_sframes_t room=snd_pcm_avail_update(e->pcm);        /* (an error: snd_pcm_writei has it too) */
		if (!room) { poll(&(struct pollfd){halted,POLLIN,0},1,REST_MS); continue; }
		int frames=n>1024?1024:n;
		if (room>0 && frames>room) frames=room;
		for (int i=0;i<frames*e->channels;i++) pcm[i]=clip_sample(data[i]*2147483648.);
		int sent=snd_pcm_writei(e->pcm,pcm,frames);
		if (sent<0 && !snd_pcm_recover(e->pcm,sent,1)) continue;
		if (sent<=0) { audio.error=no_output; return 0; }
		data+=sent*e->channels;
		n-=sent;
	}
	e->unsent+=n;                               /* (stopped meanwhile: these were never heard) */
	return 1;
}

static int write_audio(const double *data,int n)
{
	if (!n) return 1;
	if (engine.stretch) return stretch_output(engine.stretch,data,n,write_pcm,&engine);
	struct engine *e=&engine;
	double block[2048];
	while (n>0) {
		int count=n>1024?1024:n;
		memcpy(block,data,count*e->channels*sizeof *block);
		limit_run(&e->limit,block,count);
		int skip=e->lead<count?e->lead:count;
		e->lead-=skip;
		if (skip<count && !write_pcm(e,block+skip*e->channels,count-skip)) return 0;
		data+=count*e->channels;
		n-=count;
	}
	return 1;
}

/* What the limiter still holds, at the end of a song. */
static int finish_limit(void)
{
	struct engine *e=&engine;
	if (e->lead==LIMIT_AHEAD) return 1;
	double rest[LIMIT_AHEAD*2]={0};
	limit_run(&e->limit,rest,LIMIT_AHEAD);
	int skip=e->lead;
	e->lead=LIMIT_AHEAD;
	limit_reset(&e->limit,e->channels,e->rate);
	return write_pcm(e,rest+skip*e->channels,LIMIT_AHEAD-skip);
}

/* A start in the middle of a song, and the two ends of a loop, are steps in the wave, which click: 5 ms up and down. */
static void soften(double *samples,int n)
{
	struct engine *e=&engine;
	int edge=e->rate/200;
	int64_t end=audio.end>audio.start?llround((audio.end-audio.start)*1e-6*e->rate/e->tempo):INT64_MAX;
	if ((audio.start<=0 || e->sent>=edge) && e->sent+n<=end-edge) return;
	for (int i=0;i<n;i++) {
		int64_t at=e->sent+i,left=end-1-at;
		double level=1;
		if (audio.start>0 && at<edge) level=(at+.5)/edge;
		if (left<edge) level*=left<0?0:(left+.5)/edge;
		if (level<1) for (int ch=0;ch<e->channels;ch++) samples[i*e->channels+ch]*=level*level*(3-2*level);
	}
}

static int output_block(double *samples,int n)
{
	struct engine *e=&engine;
	int channels=e->channels;
	soften(samples,n);
	process_block(samples,n);
	double *data=samples;
	for (int i=0;i<n && e->read<e->overlap;i++,e->read++) {
		/* A quarter of a sine up and one down: two different songs stay as loud together as each of them alone. Straight
		   lines (until 2027-01-02) left a dip of 3 dB in the middle. */
		double mix=(e->read+1.)/e->overlap*M_PI_2,in=sin(mix),out=cos(mix);
		for (int ch=0;ch<channels;ch++) {
			int k=i*channels+ch;
			data[k]=data[k]*in+e->incoming[e->read*channels+ch]*out;
		}
	}
	int direct=n,follow=e->follow;
	if (e->stored && !follow) {                 /* nothing comes after it any more */
		if (!write_audio(e->tail,e->stored)) return 0;
		e->stored=0;
	}
	if (follow && e->fade && audio.duration>audio.start && e->read==e->overlap) {
		int64_t total=llround((audio.duration-audio.start)*1e-6*e->rate/e->tempo);
		int count=fmin(e->rate*e->fade,total/2);
		int64_t start=total-count;
		if (e->stored && e->sent>=total) {
			if (!write_audio(e->tail,e->stored)) return 0;
			e->stored=0;
		}
		if (count && e->sent+n>start && e->sent<total) {
			direct=e->sent>=start?0:start-e->sent;
			if (!e->tail) e->tail=malloc((size_t)count*channels*sizeof(double));
			if (!e->tail) return 0;
			int save=n-direct;
			if (save>count-e->stored) save=count-e->stored;
			memcpy(e->tail+e->stored*channels,data+direct*channels,save*channels*sizeof(double));
			e->stored+=save;
			if (save<n-direct) {
				if (direct && !write_audio(data,direct)) return 0;
				if (!write_audio(e->tail,e->stored)) return 0;
				e->stored=0;
				data+=(direct+save)*channels;
				direct=n-direct-save;
			}
		}
	}
	if (!write_audio(data,direct)) return 0;
	e->sent+=n;
	snd_pcm_sframes_t delay=0;
	if (snd_pcm_delay(e->pcm,&delay)<0 || delay<0 || delay>e->sent) delay=0;
	delay+=e->unsent;
	delay+=e->stretch?stretch_pending(e->stretch):LIMIT_AHEAD-e->lead;
	int64_t pos=audio.start+(e->sent-delay)*1e6*e->tempo/e->rate;
	audio.position=pos;
	if (pos-e->last>=80000) {
		e->last=pos;
		if (spectrum_on && direct>0) analyze(data,direct,channels,e->rate);
		if (!atomic_exchange(&audio.pending,1)) {
			char event='+';
			while (write(audio.notify,&event,1)<0 && errno==EINTR) {}
		}
	}

	return 1;
}

static int rendered(void *ctx,float *input,int n)
{
	struct engine *e=ctx;
	double block[2048];
	if (audio.stop) return 0;
	rendering=0;
	for (int i=0;i<n*e->channels;i++) block[i]=input[i];
	return output_block(block,n);
}

static int audio_output(void *ctx,double *samples,int n,int rate,int channels)
{
	struct engine *e=ctx;
	if (!e->pcm || e->rate!=rate || e->channels!=channels) {
		if (e->overlap && !write_audio(e->incoming,e->overlap)) return 0;
		if (e->pcm && !finish_limit()) return 0;
		close_output(1);
		e->rate=rate; e->channels=channels; sample_rate=rate;
		limit_reset(&e->limit,channels,rate);
		if (snd_pcm_open(&e->pcm,"default",SND_PCM_STREAM_PLAYBACK,0)<0 ||
		    snd_pcm_set_params(e->pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,channels,rate,1,QUEUE_MS*1000)<0) { audio.error=no_output; return 0; }
	}
	float block[2048];
	if (e->tempo==1 && e->ratio==1) return !n || output_block(samples,n);
	for (int i=0;i<n*channels;i++) block[i]=samples[i];
	if (e->voidengine) {
		if (!e->stretch) e->stretch=stretch_open(channels,rate,e->tempo,e->ratio,e->voice);
		return e->stretch && (n?stretch_play(e->stretch,block,n,rendered,e):stretch_finish(e->stretch,rendered,e));
	}
	if (!e->graph && (e->tempo!=1 || e->ratio!=1) &&
	    !build_timing(&e->graph,&e->input,&e->output,&e->frame,channels,rate,rate,e->tempo,e->ratio)) return 0;
	if (!e->graph) return !n || output_block(samples,n);
	AVFrame *f=e->frame;
	if (n) {
		f->format=AV_SAMPLE_FMT_FLT; f->sample_rate=rate; f->nb_samples=n;
		av_channel_layout_default(&f->ch_layout,channels);
		if (av_frame_get_buffer(f,0)<0) return 0;
		memcpy(f->data[0],block,n*channels*sizeof *block);
	}
	if (av_buffersrc_add_frame(e->input,n?f:NULL)<0) return 0;
	for (;;) {
		int result=av_buffersink_get_frame(e->output,f);
		if (result<0) return result==AVERROR(EAGAIN) || result==AVERROR_EOF;
		for (int i=0;i<f->nb_samples;i+=1024)
			if (!rendered(e,(float *)f->data[0]+i*channels,fmin(f->nb_samples-i,1024))) return 0;
		av_frame_unref(f);
	}
}

/* The end of the last song: what was kept for a crossfade, and then the room fades away (until it is 70 dB down, at most
   five seconds). */
static int last_sounds(void)
{
	struct engine *e=&engine;
	if (e->stored && !write_audio(e->tail,e->stored)) return 0;
	e->stored=0;
	double loud=e->echoing && e->pcm;
	for (int64_t done=0;loud>3e-4 && done<5*(int64_t)e->rate;done+=1024) {
		double block[2048]={0};
		process_block(block,1024);
		loud=0;
		for (int i=0;i<1024*e->channels;i++) loud=fmax(loud,fabs(block[i]));
		if (!write_audio(block,1024)) return 0;
	}
	return 1;
}

static void *run_player(void *data)
{
	struct engine *e=&engine;
	/* Numbers below 1e-38 become 0. Filters fade towards 0 in silence, and the processor is 200 times slower with such. */
	_mm_setcsr(_mm_getcsr()|0x8040);
	play_file(data);
	int follow=1;
	if (!audio.stop && !audio.error &&
	    (!audio_output(e,NULL,0,e->rate,e->channels) || (!(follow=e->follow) && !last_sounds()) ||
	     !(e->stretch?stretch_output(e->stretch,NULL,0,write_pcm,e):!e->pcm || finish_limit())))
		audio.error="Cannot finish audio processing.";
	rendering=0;
	stretch_close(e->stretch); e->stretch=NULL;
	av_frame_free(&e->frame);
	avfilter_graph_free(&e->graph);
	/* A file that cannot be read leaves the end of the song before it alone: update() skips it or closes the output. */
	if (!audio.stop && audio.error && audio.error!=no_output && !e->sent) ;
	else if (audio.stop || audio.error || !follow) close_output(!audio.stop && !audio.error);
	else {
		free(e->incoming);
		e->incoming=e->tail; e->overlap=e->stored; e->read=0;
		e->tail=NULL; e->stored=0;
	}
	char event='!';
	while (write(audio.notify,&event,1)<0 && errno==EINTR) {}
	return NULL;
}
