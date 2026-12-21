/* Stream interleaved PCM through timing filters, then the track controls. */
#include "mediafx.h"
#include "stretch.h"
#include "music_timing.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

const int eq_hz[EQ_BANDS]={63,125,250,500,1000,2000,4000,8000};

struct band {
	double b0,b1,b2,a2,z1[2],z2[2];
};

/* Peaking biquad, approximately one octave wide. Preserve state across blocks. */
static void tune(struct band *b,int hz,int gain,int rate)
{
	if (!gain || 2*hz>=rate) {
		*b=(struct band){0};
		return;
	}
	double w=2*M_PI*hz/rate, alpha=sin(w)/(2*sqrt(2.));
	double a=pow(10.,gain/40.), norm=1+alpha/a;
	b->b0=(1+alpha*a)/norm;
	b->b1=-2*cos(w)/norm;
	b->b2=(1-alpha*a)/norm;
	b->a2=(1-alpha/a)/norm;
}

static double equalize(struct band *bands,int ch,double x)
{
	for (int i=0;i<EQ_BANDS;i++) {
		struct band *b=bands+i;
		if (!b->b0) continue;
		double y=b->b0*x+b->z1[ch];
		b->z1[ch]=b->b1*(x-y)+b->z2[ch];
		b->z2[ch]=b->b2*x-b->a2*y;
		x=y;
	}
	return x;
}

struct chain {
	struct band bands[EQ_BANDS];
	struct render r;
	wave_sink sink;
	void *out;
	Frame written, total, offset, length;
	AVFilterGraph *graph;
	AVFilterContext *input,*output;
	AVFrame *frame;
	double low[2], high[2], envelope;
	float *ring;
	int size, head;
	struct stretch *stretch;
	uint32_t noise;
};

Frame duration(Frame n,int speed)
{
	Frame frames=n/speed*100+(n%speed*100+speed/2)/speed;
	return frames?frames:1;
}

static double db(int value) { return pow(10,value/20.0); }

static double uniform(struct chain *c)
{
	c->noise=c->noise*1664525u+1013904223u;
	return c->noise/4294967296.;
}

static int encode(void *ctx,const double *samples,int count)
{
	struct chain *c=ctx;
	const struct source *s=c->r.s;
	int channels=s->channels;
	unsigned char buf[8192];
	for (int i=0;i<count;i++) {
		for (int ch=0;ch<channels;ch++) {
			int shift=32-s->bits;
			double value=ldexp(samples[i*channels+ch],s->bits-1);
			if (shift && !c->r.tempo_ratio && value!=trunc(value)) {
				double a=uniform(c);
				value+=a-uniform(c);
			}
			double limit=ldexp(1,s->bits-1);
			uint32_t pcm=(uint32_t)(int32_t)llround(fmin(limit-1,fmax(-limit,value)))<<shift;
			for (int k=0;k<s->bits/8;k++)
				buf[i*s->stride+ch*s->bits/8+k]=pcm>>(32-s->bits+8*k);
		}
	}
	return c->sink(c->out,buf,count);
}

static int mix(struct chain *c,const double *samples,int count)
{
	const struct source *s=c->r.s;
	if (c->r.update) c->r.update(&c->r.fx);
	int *v=c->r.fx.v, rate=s->rate, channels=s->channels;
	if (v[ADVANCED]) {
		for (int i=0;i<EQ_BANDS;i++) tune(c->bands+i,eq_hz[i],v[EQ_FIRST+i],rate);
	} else memset(c->bands,0,sizeof c->bands);
	double gain=db(v[GAIN]), bass=db(v[LOW]), mid=db(v[MID]), treble=db(v[HIGH]);
	double l=1-exp(-2*M_PI*v[FREQ]*0.25/rate), h=1-exp(-2*M_PI*v[FREQ]*4/rate);
	double threshold=db(v[THRESHOLD]), slope=1.-1./v[RATIO];
	double attack=1-exp(-1000./(rate*v[ATTACK])), release=1-exp(-1000./(rate*v[RELEASE]));
	double wet=v[WET]*0.01, echo=v[ECHO]*0.01;
	int delay=rate*v[DELAY]/1000;
	Frame in=(Frame)rate*v[FADE_IN]/1000, out=(Frame)rate*v[FADE_OUT]/1000;
	double processed[2048];
	if (count>c->total-c->written) count=c->total-c->written;
	for (int i=0;i<count;i++) {
		Frame t=c->offset+c->written+i;
		double amp=gain;
		if (in && t<in) amp*=(double)t/in;
		if (out && c->length-t<=out) amp*=fmax(0.,(double)(c->length-1-t)/out);
		double x[2]={0};
		if (samples) for (int ch=0;ch<channels;ch++) x[ch]=*samples++;
		for (int k=0;k<4;k++) {
			int group=c->r.fx.order[k];
			if (group==4) {
				double peak=fmax(fabs(x[0]),fabs(x[1]));
				c->envelope+=(peak-c->envelope)*(peak>c->envelope?attack:release);
				if (slope && c->envelope>threshold) {
					double reduction=pow(threshold/c->envelope,slope);
					x[0]*=reduction; x[1]*=reduction;
				}
				continue;
			}
			for (int ch=0;ch<channels;ch++) {
				if (group==1) {
					x[ch]*=amp;
					if (channels==2) x[ch]*=1-fmax(0,(ch?-1:1)*v[PAN]*0.01);
				} else if (group==2) {
					c->low[ch]+=l*(x[ch]-c->low[ch]);
					c->high[ch]+=h*(x[ch]-c->high[ch]);
					if (v[ADVANCED]) x[ch]=equalize(c->bands,ch,x[ch]);
					else x[ch]=x[ch]*mid+c->low[ch]*(bass-mid)+(x[ch]-c->high[ch])*(treble-mid);
				} else if (group==3) {
					/* Four unequal feedback delays per channel, plus a separate echo. */
					float *ring=c->ring+ch*c->size*5;
					double room=0;
					for (int j=0;j<4;j++,ring+=c->size) {
						static const int ms[]={29,37,43,53};
						int tap=1+rate*(ms[j]+2*ch)/1000;
						double prev=ring[(c->head+c->size-tap)%c->size];
						ring[c->head]=x[ch]+prev*v[DECAY]*0.01;
						room+=prev;
					}
					double repeat=ring[(c->head+c->size-delay)%c->size];
					ring[c->head]=x[ch]+repeat*0.35;
					x[ch]=x[ch]*(1-wet)+wet*room*0.25+echo*repeat;
				}
			}
		}
		for (int ch=0;ch<channels;ch++) processed[i*channels+ch]=x[ch];
		c->head=(c->head+1)%c->size;
	}
	c->written+=count;
	if (!count) return 1;
	if (c->stretch) return stretch_output(c->stretch,processed,count,encode,c);
	return encode(c,processed,count);
}

static int rendered(void *context,float *samples,int count)
{
	struct chain *c=context;
	if (c->r.cancelled && c->r.cancelled()) return 0;
	double values[2048];
	for (int i=0;i<count*c->r.s->channels;i++) values[i]=samples[i];
	return mix(c,values,count);
}

static int timing(struct chain *c)
{
	int *v=c->r.fx.v, rate=c->r.s->rate;
	double speed=c->r.tempo_ratio?c->r.tempo_ratio:v[SPEED]*0.01, pitch=v[TAPE]?speed:exp2((v[PITCH]+v[FINE]*0.01)/12);
	int dest=c->r.destination_rate?c->r.destination_rate:rate;
	if (c->r.quality && !v[TAPE] && (speed!=1 || pitch!=1)) {
		c->stretch=stretch_open(c->r.s->channels,dest,speed,pitch,c->r.formants);
		if (!c->stretch) return 0;
		speed=pitch=1;
	}
	return build_timing(&c->graph,&c->input,&c->output,&c->frame,c->r.s->channels,rate,dest,speed,pitch);
}

static int feed(void *ctx,const unsigned char *buf,int n)
{
	struct chain *c=ctx;
	const struct source *s=c->r.s;
	if (c->r.cancelled && c->r.cancelled()) return 0;
	double raw[2048];
	float block[2048];
	if (buf && c->r.floating) memcpy(raw,buf,n*s->channels*sizeof(double));
	else for (int i=0;i<n*s->channels;i++) raw[i]=buf?sample32(buf+i*(s->bits/8),s->bits)/2147483648.:0;
	if (!c->graph && !c->stretch) return mix(c,raw,n);
	for (int i=0;i<n*s->channels;i++) block[i]=raw[i];
	if (!c->graph) return stretch_play(c->stretch,block,n,rendered,c);
	AVFrame *f=c->frame;
	if (n) {
		f->format=AV_SAMPLE_FMT_FLT;
		f->sample_rate=s->rate;
		av_channel_layout_default(&f->ch_layout,s->channels);
		f->nb_samples=n;
		if (av_frame_get_buffer(f,0)<0) return 0;
		memcpy(f->data[0],block,n*s->channels*sizeof(float));
	}
	if (av_buffersrc_add_frame(c->input,n?f:NULL)<0) return 0;
	for (;;) {
		int err=av_buffersink_get_frame(c->output,f);
		if (err<0) return err==AVERROR(EAGAIN) || err==AVERROR_EOF;
		for (int i=0;i<f->nb_samples;i+=1024) {
			int len=f->nb_samples-i;
			float *samples=(float *)f->data[0]+i*s->channels;
			if (len>1024) len=1024;
			int ok=c->stretch?stretch_play(c->stretch,samples,len,rendered,c):rendered(c,samples,len);
			if (!ok) return 0;
		}
		av_frame_unref(f);
	}
}

static int dry(const struct effects *fx)
{
	const int *v=fx->v;
	if (v[ADVANCED]) {
		for (int i=EQ_FIRST;i<PARAMS;i++) if (v[i]) return 0;
	} else if (v[LOW] || v[MID] || v[HIGH]) return 0;
	return v[SPEED]==100 && (v[TAPE] || (!v[PITCH] && !v[FINE])) &&
	       !v[GAIN] && !v[PAN] && !v[FADE_IN] && !v[FADE_OUT] &&
	       !v[WET] && !v[ECHO] && v[RATIO]==1;
}

static int read_input(struct render *r,wave_sink sink,void *out)
{
	if (r->input) return r->input(r->context,sink,out);
	return stream(r->s,r->cut,r->a,r->b,sink,out);
}

int process_audio(void *ctx,wave_sink sink,void *out)
{
	struct render *r=ctx;
	if (!r->floating && !r->tempo_ratio && !r->destination_rate && !r->update && dry(&r->fx)) return read_input(r,sink,out);
	int speed=r->fx.v[SPEED];
	struct chain c={.r=*r,.sink=sink,.out=out,.total=duration(r->b-r->a,speed),
	                .offset=r->a?duration(r->a,speed):0,.length=duration(r->cut->length,speed),
	                .size=r->s->rate/2+2};
	if (r->tempo_ratio) {
		c.length=c.total=llround((long double)(r->b-r->a)*r->destination_rate/r->s->rate/r->tempo_ratio);
		if (c.total<1 || c.total>((Frame)1<<45)) return 0;
	}
	c.ring=calloc(c.size*5*r->s->channels,sizeof(float));
	int ok=c.ring && timing(&c) && read_input(r,feed,&c);
	/* Give the overlap windows silence beyond the end, then trim to the requested length. */
	if (ok && c.graph) {
		for (int i=0;!c.stretch && i<r->s->rate/4 && ok && c.written<c.total;i+=1024) ok=feed(&c,NULL,1024);
		if (ok) ok=feed(&c,NULL,0);
	}
	if (ok && c.stretch) ok=stretch_finish(c.stretch,rendered,&c);
	if (c.graph || c.stretch) {
		while (ok && c.written<c.total) ok=mix(&c,NULL,1024);
	}
	if (ok && r->fx.tail && (r->fx.v[WET] || r->fx.v[ECHO])) {
		c.total+=2*r->s->rate;
		while (ok && c.written<c.total) ok=mix(&c,NULL,1024);
	}
	if (ok && c.stretch) ok=stretch_output(c.stretch,NULL,0,encode,&c);
	stretch_close(c.stretch);
	free(c.ring);
	av_frame_free(&c.frame);
	avfilter_graph_free(&c.graph);
	return ok && c.written==c.total;
}

int save_mix(struct render *r,const char *path)
{
	if (r->a!=0 || r->b!=r->cut->length) return 0;
	if (!r->input && dry(&r->fx)) return export_wave(r->s,r->cut,path);
	Frame total=duration(r->cut->length,r->fx.v[SPEED]);
	if (r->fx.tail && (r->fx.v[WET] || r->fx.v[ECHO])) total+=2*r->s->rate;
	return write_wave(r->s,total,path,process_audio,r);
}
