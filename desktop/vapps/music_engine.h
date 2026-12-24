#include <alsa/asoundlib.h>
#include "stretch.h"
#include "music_timing.h"
#include "vaudio/limit.h"               /* core/vaudio/limit.h */

static const int frequencies[]={31,63,125,250,500,1000,2000,4000,8000,16000};
/* Thirds of an octave, the usual centres. */
static const int thirds[]={20,25,31,40,50,63,80,100,125,160,200,250,315,400,500,630,800,1000,1250,1600,2000,2500,3150,
	4000,5000,6300,8000,10000,12500,16000,20000};
enum { THIRDS=31, PEAKS=20 };
/* Levels of the equalizer are tenths of a dB, and Q is in tenths. */
struct peak { int hz,gain,q; };
struct controls {
	int tone[3],gain[10],fine[THIRDS],preamp,bypass,count;
	struct peak peaks[PEAKS];
	int bass,width,mono,room,wet,volume,normalize;
};
static struct controls knobs={.width=100,.volume=100,.room=45},live;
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

/* One of the 31. A digital filter is squeezed towards half the sample rate; without a width that makes up for it the curve
   would sag 4 dB between the top bands. */
static struct biquad third(int hz,double db,int rate)
{
	double w=2*M_PI*hz/rate,half=asinh(.5/2.5);
	return coefficients(hz,db,5/sinh(fmin(3,half*w/sin(w))),rate);
}

/* Bands a third of an octave apart spill into each other: ten sliders at +3 dB would add up to well over that. So the
   filters are solved for, and the sound at each centre has the level its slider shows. */
static void solve_thirds(struct biquad *out,const int *want,int rate)
{
	enum { N=THIRDS };
	double c[N],s[N],level[N]={0},spill[N][N];
	int any=0,n=0;
	for (int i=0;i<N;i++) {
		any|=want[i];
		out[i]=(struct biquad){.b0=1};
		if (thirds[i]*2<rate) n=i+1;
		c[i]=cos(2*M_PI*thirds[i]/rate); s[i]=sin(2*M_PI*thirds[i]/rate);
	}
	if (!any) return;
	for (int k=0;k<n;k++) {
		struct biquad b=third(thirds[k],6,rate);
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
			out[i]=third(thirds[i],level[i],rate);
		}
	}
}

enum { MAX_FILTERS=3+10+THIRDS+PEAKS+1, GLIDE=1024 };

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
		solve_thirds(out+13,c->fine,rate);
		for (int i=0;i<c->count;i++) out[13+THIRDS+i]=coefficients(c->peaks[i].hz,c->peaks[i].gain*.1,c->peaks[i].q,rate);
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
	int64_t sent,last;
	int fade,follow,voidengine,voice;
	struct stretch *stretch;
	double gain,tempo,ratio;
	struct controls applied;
	struct biquad eq[MAX_FILTERS],old[MAX_FILTERS];
	int bands,initialized,glide;
	double factor,from;
	struct limit limit;
	int lead;                            /* frames of the limiter's delay that are still empty */
	float *room;
	int cursor;
	AVFilterGraph *graph;
	AVFilterContext *input,*output;
	AVFrame *frame;
} engine;

static int32_t clip_sample(double x)
{
	return x>=INT32_MAX?INT32_MAX:x<=INT32_MIN?INT32_MIN:(int32_t)lrint(x);
}

static double through(struct biquad *b,double x,int ch)
{
	for (struct biquad *end=b+MAX_FILTERS;b<end;b++) {
		if (!b->on) continue;
		double y=b->b0*x+b->z1[ch];
		b->z1[ch]=b->b1*x-b->a1*y+b->z2[ch];
		b->z2[ch]=b->b2*x-b->a2*y;
		x=y;
	}
	return x;
}

static void process_block(double *samples,int n)
{
	struct engine *e=&engine;
	pthread_mutex_lock(&control_lock);
	struct controls c=live;
	pthread_mutex_unlock(&control_lock);
	int fresh=!e->initialized;
	if (fresh || (!e->glide && memcmp(&c,&e->applied,sizeof c))) {
		/* Filters and level go over from the old ones to the new ones: a sudden change clicks. Each filter goes on
		   with its own memory, also from one song to the next. */
		memcpy(e->old,e->eq,sizeof e->old);
		e->from=e->factor;
		e->bands=filters(e->eq,&c,e->rate);
		for (int k=0;k<MAX_FILTERS;k++) if (e->eq[k].on) {
			memcpy(e->eq[k].z1,e->old[k].z1,sizeof e->eq[k].z1);
			memcpy(e->eq[k].z2,e->old[k].z2,sizeof e->eq[k].z2);
		}
		e->factor=c.volume*.01*pow(10,((c.normalize?e->gain:0)+(c.bypass?0:c.preamp*.1))/20.);
		e->glide=fresh?0:GLIDE;
		e->applied=c;
		e->initialized=1;
	}
	if (!e->bands && !e->glide && e->factor==1 && !c.wet && c.width==100 && !c.mono) return;
	for (int i=0;i<n;i++) {
		double v[2],left=e->glide?--e->glide/(double)GLIDE:0;
		left*=left*(3-2*left);                      /* how much of the old settings is still there, without a corner */
		for (int ch=0;ch<e->channels;ch++) {
			double in=samples[i*e->channels+ch],x=in*e->factor;
			if (e->bands) x=through(e->eq,x,ch);
			if (left) x+=(through(e->old,in*e->from,ch)-x)*left;
			if (c.wet && e->room) {
				double echo=0;
				for (int j=0;j<4;j++) {
					int delay=e->rate*(.021+.0113*j+.001*ch)*(1+c.room*.02);
					int k=(e->cursor+e->rate-delay)%e->rate;
					echo+=e->room[2*k+ch]*.25;
				}
				e->room[e->cursor*2+ch]=x+echo*.73;
				x+=(echo-x)*c.wet*.01;
			}
			v[ch]=x;
		}
		e->cursor=(e->cursor+1)%e->rate;
		if (e->channels==2) {
			double mid=(v[0]+v[1])*.5,side=c.mono?0:(v[0]-v[1])*c.width*.005;
			v[0]=mid+side; v[1]=mid-side;
		}
		for (int ch=0;ch<e->channels;ch++) samples[i*e->channels+ch]=v[ch];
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
	free(e->tail); free(e->incoming); free(e->room);
	e->incoming=NULL; e->overlap=0;
	e->pcm=NULL; e->tail=NULL; e->room=NULL;
	e->stored=e->read=e->cursor=0;
	memset(e->eq,0,sizeof e->eq);
	e->bands=e->initialized=e->glide=0;
	e->lead=LIMIT_AHEAD;
	limit_reset(&e->limit,e->channels,e->rate?e->rate:48000);
}

static int write_pcm(void *ctx,const double *data,int n)
{
	struct engine *e=ctx;
	while (n>0 && !audio.stop) {
		int32_t pcm[2048];
		int frames=n>1024?1024:n;
		for (int i=0;i<frames*e->channels;i++) pcm[i]=clip_sample(data[i]*2147483648.);
		int sent=snd_pcm_writei(e->pcm,pcm,frames);
		if (sent<0 && !snd_pcm_recover(e->pcm,sent,1)) continue;
		if (sent<=0) { audio.error=no_output; return 0; }
		data+=sent*e->channels;
		n-=sent;
	}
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

static int output_block(double *samples,int n)
{
	struct engine *e=&engine;
	int channels=e->channels;
	process_block(samples,n);
	double *data=samples;
	for (int i=0;i<n && e->read<e->overlap;i++,e->read++) {
		double mix=(e->read+1.)/e->overlap;
		for (int ch=0;ch<channels;ch++) {
			int k=i*channels+ch;
			data[k]=data[k]*mix+e->incoming[e->read*channels+ch]*(1-mix);
		}
	}
	int direct=n;
	if (e->follow && e->fade && audio.duration>audio.start && e->read==e->overlap) {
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
		    snd_pcm_set_params(e->pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,channels,rate,1,200000)<0) { audio.error=no_output; return 0; }
		e->room=calloc(rate*2,sizeof(float));
		if (!e->room) return 0;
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

static void *run_player(void *data)
{
	struct engine *e=&engine;
	music_play(data);
	if (!audio.stop && !audio.error &&
	    (!audio_output(e,NULL,0,e->rate,e->channels) ||
	     !(e->stretch?stretch_output(e->stretch,NULL,0,write_pcm,e):!e->pcm || finish_limit())))
		audio.error="Cannot finish audio processing.";
	rendering=0;
	stretch_close(e->stretch); e->stretch=NULL;
	av_frame_free(&e->frame);
	avfilter_graph_free(&e->graph);
	/* A file that cannot be read leaves the end of the song before it alone: update() skips it or closes the output. */
	if (!audio.stop && audio.error && audio.error!=no_output && !e->sent) ;
	else if (audio.stop || audio.error || !e->follow) close_output(!audio.stop && !audio.error);
	else {
		free(e->incoming);
		e->incoming=e->tail; e->overlap=e->stored; e->read=0;
		e->tail=NULL; e->stored=0;
	}
	char event='!';
	while (write(audio.notify,&event,1)<0 && errno==EINTR) {}
	return NULL;
}
