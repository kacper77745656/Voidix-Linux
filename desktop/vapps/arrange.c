#define _GNU_SOURCE /* sincos */
#include "arrange.h"
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "studio_dsp.h"

void extent(struct song *s)
{
	s->length=0;
	for (int i=0;i<s->n;i++) {
		struct clip c=s->clips[i];
		if (c.at+c.len>s->length) s->length=c.at+c.len;
	}
	if (s->a>s->length) s->a=s->length;
	if (s->b>s->length) s->b=s->length;
}

int new_key(void)
{
	static int keys;
	return ++keys;
}

/* An empty row at the end. Rows keep their colour when others move or go, so a new one takes one that is free. */
int add_row(struct song *s,int source)
{
	if (s->tracks>=TRACKS) return -1;
	int id=s->tracks,used=0,color=id;
	for (int i=0;i<id;i++) used|=1<<(s->color[i]?s->color[i]-1:i);
	if (used&(1<<color)) for (color=0;used&(1<<color);) color++;
	s->color[id]=color==id?0:color+1;
	s->own[id]=source;
	s->key[id]=new_key();
	s->sequence[id]=(struct sequence){0};
	s->mixer[id]=(struct strip){0};
	memset(s->title[id],0,sizeof *s->title);
	s->tracks++;
	return id;
}

int add_track(struct song *s,int source,Frame frames,Frame at)
{
	if (s->tracks>=TRACKS || s->n>=CLIPS || frames<1 || frames>MAX_FRAMES-at) return 0;
	int id=add_row(s,source);
	s->clips[s->n++]=(struct clip){.track=id,.at=at,.len=frames,.source=source};
	extent(s);
	return 1;
}

/* Recordings go on any audio row. A region plays the patterns of its row and stays there. A frozen row stands in for
   another one and goes when that is thawed: it takes nothing else. */
int row_takes(const struct song *s,const struct clip *c,int row)
{
	if (row==c->track) return 1;
	return row>=0 && row<s->tracks && !s->sequence[c->track].instrument && !s->sequence[row].instrument && !s->mixer[row].frozen_from;
}

/* Put the rows in the order of `from`, the old place of each. Rows that are not in it are gone, with their clips. */
static void order_rows(struct song *s,const int *from,int n)
{
	struct song next=*s;
	int to[TRACKS],clips=0;
	for (int i=0;i<TRACKS;i++) to[i]=-1;
	for (int i=0;i<TRACKS;i++) {
		int id=i<n?from[i]:-1;
		next.sequence[i]=id<0?(struct sequence){0}:s->sequence[id];
		next.mixer[i]=id<0?(struct strip){0}:s->mixer[id];
		next.color[i]=id<0?0:s->color[id]?s->color[id]:id+1;
		next.own[i]=id<0?0:s->own[id];
		next.key[i]=id<0?0:s->key[id];
		if (id<0) { memset(next.title[i],0,sizeof *next.title); continue; }
		memcpy(next.title[i],s->title[id],sizeof *next.title);
		to[id]=i;
		if (next.color[i]==i+1) next.color[i]=0;
	}
	for (int i=0;i<n;i++) {
		int *frozen=&next.mixer[i].frozen_from;
		if (*frozen) *frozen=to[*frozen-1]+1;
	}
	for (int i=0;i<s->n;i++) {
		struct clip c=s->clips[i];
		c.track=to[c.track];
		if (c.track>=0) next.clips[clips++]=c;
	}
	next.n=clips; next.tracks=n;
	extent(&next);
	*s=next;
}

/* The row goes `to` its new place, the ones between move over. */
int move_row(struct song *s,int row,int to)
{
	if (row<0 || row>=s->tracks || to<0 || to>=s->tracks || row==to) return 0;
	int from[TRACKS],n=0;
	for (int i=0;i<s->tracks;i++) if (i!=row) from[n++]=i;
	memmove(from+to+1,from+to,(n-to)*sizeof *from);
	from[to]=row;
	order_rows(s,from,n+1);
	return 1;
}

void remove_row(struct song *s,const struct session *d,int row)
{
	int from[TRACKS]={0},n=0;
	for (int i=0;i<s->tracks;i++) if (i!=row) from[n++]=i;
	order_rows(s,from,n);
	/* The song keeps its format as long as a recording in it has that. Else it is the first row's. */
	for (int i=0;i<n+s->n;i++) {
		int track=i<n?i:s->clips[i-n].track;
		const struct source *r=d->sources+(i<n?s->own[i]:s->clips[i-n].source);
		if (!s->sequence[track].instrument && r->channels==s->format.channels && r->bits==s->format.bits) return;
	}
	if (!n || s->sequence[0].instrument) return;
	const struct source *r=d->sources+s->own[0];
	s->format.channels=r->channels; s->format.bits=r->bits; s->format.stride=r->stride;
}

static int part(struct song *s,struct clip c,Frame a,Frame b,Frame shift)
{
	if (a<c.at) a=c.at;
	if (b>c.at+c.len) b=c.at+c.len;
	if (b<=a) return 1;
	if (s->n>=CLIPS || a+shift<0 || b+shift>MAX_FRAMES) return 0;
	if (a!=c.at) c.fadein=0;
	if (b!=c.at+c.len) c.fadeout=0;
	c.start+=a-c.at;
	c.at=a+shift;
	c.len=b-a;
	if (c.fadein>c.len) c.fadein=c.len;
	if (c.fadeout>c.len) c.fadeout=c.len;
	s->clips[s->n++]=c;
	return 1;
}

int split_clip(struct song *s,int clip,Frame at)
{
	if (clip<0 || clip>=s->n || s->n>=CLIPS) return 0;
	struct clip c=s->clips[clip];
	if (at<=c.at || at>=c.at+c.len) return 0;
	struct song next=*s;
	next.n=clip;
	if (!part(&next,c,c.at,at,0) || !part(&next,c,at,c.at+c.len,0)) return 0;
	for (int i=clip+1;i<s->n;i++) next.clips[next.n++]=s->clips[i];
	next.a=next.b=at;
	*s=next;
	return 1;
}

/* Build the replacement first. Failed edits leave the current arrangement intact. */
int arrange(struct song *s,int track,int op,Frame amount)
{
	struct song next=*s;
	next.n=0;
	Frame a=s->a,b=s->b;
	int changed=0;
	if (op==CROSSFADE) {
		int l=-1,r=-1;
		Frame best=MAX_FRAMES;
		for (int i=0;i<s->n;i++) for (int j=0;j<s->n;j++) {
			struct clip x=s->clips[i],y=s->clips[j];
			if (x.track!=track || y.track!=track || x.at+x.len!=y.at) continue;
			Frame d=a>y.at?a-y.at:y.at-a;
			if (d<best) { best=d; l=i; r=j; }
		}
		if (l<0 || amount<1) return 0;
		struct clip *x=&s->clips[l], *y=&s->clips[r];
		if (amount>x->len/2) amount=x->len/2;
		if (amount>y->len/2) amount=y->len/2;
		if (!amount) return 0;
		Frame join=y->at;
		for (int i=0;i<s->n;i++)
			if (s->clips[i].track==track && s->clips[i].at>=join) s->clips[i].at-=amount;
		x->fadeout=y->fadein=amount;
		s->a=join-amount; s->b=join;
		extent(s);
		return 1;
	}
	if (op!=SPLIT && b<=a) return 0;
	for (int i=0;i<s->n;i++) {
		struct clip c=s->clips[i];
		Frame end=c.at+c.len;
		if (c.track!=track) {
			if (!part(&next,c,c.at,end,0)) return 0;
			continue;
		}
		if (op==SPLIT) {
			changed|=c.at<a && a<end;
			if (!part(&next,c,0,a,0) || !part(&next,c,a,end,0)) return 0;
			continue;
		}
		changed|=a<end && b>c.at;
		if (op==TRIM) {
			if (!part(&next,c,a,b,s->tracks==1?-a:0)) return 0;
		} else if (op==DUPLICATE) {
			if (!part(&next,c,0,b,0) || !part(&next,c,a,b,b-a) ||
			    !part(&next,c,b,end,b-a)) return 0;
		} else {
			if (!part(&next,c,0,a,0) ||
			    !part(&next,c,b,end,op==REMOVE?a-b:0)) return 0;
			if (op==MOVE && !part(&next,c,a,b,amount)) return 0;
		}
	}
	if (!changed || (!next.n && op!=REMOVE && op!=CLEAR)) return 0;
	if (op==DUPLICATE) { next.a=b; next.b=b+(b-a); }
	else if (op==MOVE) { next.a+=amount; next.b+=amount; }
	else next.b=next.a=op==TRIM && s->tracks==1?0:a;
	extent(&next);
	*s=next;
	return 1;
}

static int intact(const struct source *s)
{
	struct stat st;
	return !fstat(s->fd,&st) && st.st_size==s->original.st_size &&
	       st.st_mtim.tv_sec==s->original.st_mtim.tv_sec && st.st_mtim.tv_nsec==s->original.st_mtim.tv_nsec;
}

static int unchanged(const struct song *s,const struct source *sources)
{
	const struct source *last=NULL;
	for (int i=0;i<s->n;i++) {
		if (s->sequence[s->clips[i].track].instrument || sources+s->clips[i].source==last) continue;
		last=sources+s->clips[i].source;
		if (!intact(last)) return 0;
	}
	return 1;
}

static double db(int n) { return pow(10,n/20.); }

/* What a voice asks for with every sample, worked out once: exp2(n/12.) and db(n) for whole numbers, and the weights of
   `sampled` for each of 1024 places between two samples (their sum is 1). */
enum { RADIUS=16, PHASES=1024, RATIOS=96 };
static struct { double pitch[2*RATIOS+1],gain[2*RATIOS+1]; float kernel[PHASES+1][2*RADIUS]; } table;
static pthread_once_t table_once=PTHREAD_ONCE_INIT;

static void make_table(void)
{
	for (int n=-RATIOS;n<=RATIOS;n++) { table.pitch[n+RATIOS]=exp2(n/12.); table.gain[n+RATIOS]=db(n); }
	for (int phase=0;phase<=PHASES;phase++) {
		double weight=0;
		for (int pass=0;pass<2;pass++) for (int k=0;k<2*RADIUS;k++) {
			int at=abs((k-RADIUS+1)*PHASES-phase);
			double x=M_PI*at/PHASES,w=at?(float)(sin(x)/x)*(double)(float)(.42+.5*cos(x/RADIUS)+.08*cos(2*x/RADIUS)):1;
			if (pass) table.kernel[phase][k]=w/weight;
			else weight+=w;
		}
	}
}

static double semitones(int n) { return n<-RATIOS || n>RATIOS?exp2(n/12.):table.pitch[n+RATIOS]; }
static double decibels(int n) { return n<-RATIOS || n>RATIOS?db(n):table.gain[n+RATIOS]; }

Frame beat_frame(int rate,int bpm,Frame step)
{
	return (step*rate*15+bpm/2)/bpm;
}

/* Musical regions keep their beat offsets when tempo or meter changes. */
int retime(struct song *s,int bpm,int beats)
{
	if (bpm<40 || bpm>240 || beats<2 || beats>4) return 0;
	struct song next=*s;
	double factor=(double)s->bpm*beats/(bpm*bar_beats(s));
	for (int i=0;i<s->n;i++) {
		struct clip *c=&next.clips[i];
		if (!s->sequence[c->track].instrument) continue;
		Frame end=llround((c->at+c->len)*factor);
		c->at=llround(c->at*factor);
		c->len=end-c->at;
		c->start=llround(c->start*factor);
		if (end>MAX_FRAMES || c->len<1 || c->start>MAX_FRAMES-c->len) return 0;
		c->fadein=llround(c->fadein*factor);
		c->fadeout=llround(c->fadeout*factor);
		if (c->fadein>c->len) c->fadein=c->len;
		if (c->fadeout>c->len) c->fadeout=c->len;
	}
	next.bpm=bpm; next.beats=beats;
	extent(&next);
	*s=next;
	return 1;
}

/* The step the last frame was in: the next ones are mostly in it as well. */
struct walk { Frame step,begin,known; int k; };
#define WALK (struct walk){.begin=-1,.known=-1}

static int swung_step(const struct song *s,const struct clip *c,Frame local,int rate,double *phase,int swing,struct walk *w)
{
	const struct sequence *q=&s->sequence[c->track];
	Frame unit=(Frame)rate*15, ticks=local*s->bpm;
	if (w->begin<0 || ticks<w->begin || ticks-w->begin>=unit) { w->step=ticks/unit; w->begin=w->step*unit; }
	Frame step=w->step;
	double f=(double)(ticks-w->begin)/unit;
	if (swing) {
		double pair=(step%2)+f, off=1+swing/100.;
		step-=step%2;
		if (pair<off) f=pair/off;
		else { step++; f=(pair-off)/(2-off); }
	}
	if (phase) *phase=f;
	if (step!=w->known) {
		int count=bar_beats(s)*4;
		int bank=c->pattern?c->pattern-1:(int)q->bars[step/count%BARS];
		w->known=step;
		w->k=bank*PATTERN_STEPS+step%pattern_steps(s,q,bank);
	}
	return w->k;
}

int sequence_step(const struct song *s,const struct clip *c,Frame local,int rate,double *phase)
{
	struct walk w=WALK;
	return swung_step(s,c,local,rate,phase,s->sequence[c->track].swing,&w);
}

double click_sample(Frame frame,int rate,int bpm,int beats)
{
	Frame ticks=frame*bpm, unit=(Frame)rate*60;
	double t=(double)(ticks%unit)/(rate*bpm);
	if (t>0.04) return 0;
	double hz=ticks/unit%beats?990:1480;
	return 0.24*sin(2*M_PI*hz*t)*exp(-110*t);
}

/* A short windowed sinc for polyphonic instruments. Reuse the phase table
 * across voices. Narrow the passband when a note traverses >1 sample/frame. */
static double sampled(const int16_t *bank,const float *hit,int length,double pos,double step)
{
	int centre=pos;
	if (step<=1 && centre-RADIUS+1>=0 && centre+RADIUS<length) {
		typedef double v4d __attribute__((vector_size(32)));
		typedef float v4f __attribute__((vector_size(16),aligned(4),may_alias));
		typedef int16_t v4s __attribute__((vector_size(8),aligned(2),may_alias));
		const float *w=table.kernel[(int)((pos-centre)*PHASES+.5)];
		v4d a={0},b={0};
		if (bank) for (int k=0;k<2*RADIUS;k+=8) {
			const int16_t *v=bank+centre-RADIUS+1+k;
			a+=__builtin_convertvector(*(const v4f *)(w+k),v4d)*__builtin_convertvector(*(const v4s *)v,v4d);
			b+=__builtin_convertvector(*(const v4f *)(w+k+4),v4d)*__builtin_convertvector(*(const v4s *)(v+4),v4d);
		} else for (int k=0;k<2*RADIUS;k+=8) {
			const float *v=hit+centre-RADIUS+1+k;
			a+=__builtin_convertvector(*(const v4f *)(w+k),v4d)*__builtin_convertvector(*(const v4f *)v,v4d);
			b+=__builtin_convertvector(*(const v4f *)(w+k+4),v4d)*__builtin_convertvector(*(const v4f *)(v+4),v4d);
		}
		a+=b;
		return a[0]+a[1]+a[2]+a[3];
	}
	static _Thread_local float sinc[RADIUS*PHASES+1],window[RADIUS*PHASES+1];
	if (!sinc[0]) {
		sinc[0]=window[0]=1;
		for (int i=1;i<=RADIUS*PHASES;i++) {
			double x=M_PI*i/PHASES;
			sinc[i]=sin(x)/x;
			window[i]=.42+.5*cos(x/RADIUS)+.08*cos(2*x/RADIUS);
		}
	}
	double scale=step>1?1/step:1;
	double value=0,weight=0;
	for (int k=centre-RADIUS+1;k<=centre+RADIUS;k++) {
		double offset=fabs(pos-k)*PHASES;
		double w=window[(int)(offset+.5)]*sinc[(int)(offset*scale+.5)];
		weight+=w;
		if (k>=0 && k<length) value+=w*(bank?bank[k]:hit[k]);
	}
	return value/weight;
}

static double sample_voice(const struct sequence *seq,const int16_t *samples,int slot,double seconds,double step)
{
	seconds+=seq->offset*.005;
	if (!samples || seconds<0 || seconds>=4) return 0;
	double pos=seconds*24000;
	int i=pos;
	if (i>=95999) return 0;
	const int16_t *v=samples+slot*96000;
	double value=sampled(v,NULL,96000,pos,step);
	double high=value-v[i>0?i-1:0];
	return (value+high*seq->brightness*.01)*least(1,(96000-pos)/240.)/32768.;
}

/* Synth voices stop at the step boundary. The envelope suppresses hard clicks. */
double voice(const struct session *d,uint64_t mask,double t,double remaining,Frame frame,const struct sequence *seq,int rate)
{
	int instrument=seq?seq->instrument:0, octave=seq?seq->octave:4;
	double env=1;
	pthread_once(&table_once,make_table);
	if (seq && instrument>BEAT_TRACK) {
		if (seq->attack) env*=least(1,t/(seq->attack*.005));
		if (seq->release) env*=least(1,remaining/(seq->release*.005));
		if (seq->lfo) env*=1-seq->lfo*.005*(1-cos(t*2*M_PI*5));
		if (seq->tune) t*=semitones(seq->tune);
	}
	if (instrument==BEAT_TRACK && seq->kit) t*=seq->kit==1?0.76:1.28;
	double tuning=instrument==BEAT_TRACK?(seq->kit==1?.76:seq->kit?1.28:1):
	              seq && seq->tune?semitones(seq->tune):1;
	double x=0;
	uint32_t u=(uint32_t)frame*747796405u+2891336453u;
	u=((u>>((u>>28)+4))^u)*277803737u;
	double noise=(int32_t)(u^(u>>22))/2147483648.;
	for (uint64_t bits=mask&(instrument==BEAT_TRACK?63:7);bits;bits&=bits-1) {
		int pad=__builtin_ctzll(bits), sound=pad;
		double p=t, gain=1,step=tuning;
		if (instrument==BEAT_TRACK) {
			if (seq->pad_pitch[pad]) {
				double factor=semitones(seq->pad_pitch[pad]);
				p*=factor; step*=factor;
			}
			if (seq->pad_gain[pad]) gain=decibels(seq->pad_gain[pad]);
			if (seq->pad_sound[pad]) sound=seq->pad_sound[pad]-1;
		}
		if (seq && (seq->patch || seq->lane_patch[pad]) && sound<PADS) {
			x+=gain*sample_voice(seq,seq->lane_patch[pad]?seq->lane_pcm[pad]:seq->samples,sound,p,step*24000/rate);
			continue;
		}
		switch (sound) {
		default: {
			int id=sound-PADS;
			if (id<0 || id>=SOURCES || !d->hits[id]) break;
			double pos=p*d->sources[id].rate;
			int i=(int)pos;
			if (i>=d->hit_len[id]) break;
			const float *v=d->hits[id];
			x+=gain*sampled(NULL,v,d->hit_len[id],pos,step*d->sources[id].rate/rate);
			break;
		}
		case 0: x+=gain*0.55*sin(2*M_PI*(54*p+3*(1-exp(-45*p))))*exp(-20*p); break;
		case 1: x+=gain*0.38*noise*exp(-30*p); break;
		case 2: x+=gain*0.23*noise*exp(-85*p); break;
		case 3: x+=gain*0.34*noise*exp(-24*p)*(0.6+0.4*cos(390*p)); break;
		case 4: x+=gain*0.16*noise*exp(-9*p); break;
		case 5: x+=gain*0.34*sin(2*M_PI*(330*p+0.8*(1-exp(-60*p))))*exp(-32*p); break;
		}
	}
	if (instrument==BEAT_TRACK) mask=0;
	for (uint64_t bits=mask>>DRUMS;bits;bits&=bits-1) {
		int i=__builtin_ctzll(bits);
		if (seq && seq->patch) {
			int midi=12*(octave+1)+i,slot=(midi-24+2)/5;
			if (slot<0) slot=0;
			if (slot>15) slot=15;
			double ratio=semitones(midi-24-5*slot);
			x+=sample_voice(seq,seq->samples,slot,t*ratio,ratio*tuning*24000/rate);
			continue;
		}
		/* One sine and cosine give all the overtones: sin 2p = 2 sin p cos p, and so on. */
		double phase=2*M_PI*261.625565*semitones(i+12*(octave-4))*t,tone,c;
		sincos(phase,&tone,&c);
		double two=2*tone*c,c2=1-2*tone*tone,three=two*c+c2*tone,four=2*two*c2,five=four*c+(1-2*two*two)*tone;
		if (seq && seq->shape) {
			if (seq->shape==2) tone=(tone+three/3+five/5)*.8;
			if (seq->shape==3) tone=(tone-two/2+three/3-four/4)*.75;
		} else switch (instrument) {
		case PIANO_TRACK: {
			double e=exp(-t),e2=e*e,e4=e2*e2,e5=e4*e,e8=e4*e4;
			tone=(tone+0.30*two*e5*e5+0.12*three*e8*e8*e2)*e5;
			break;
		}
		case BASS_TRACK: tone=(tone+0.25*two)*exp(-2*t); break;
		case ORGAN_TRACK: tone=0.65*tone+0.25*two+0.10*three; break;
		case SYNTH_TRACK: tone=0.6*tone+0.3*two+0.15*three+0.08*four; break;
		case BELL_TRACK: tone=sin(phase+1.5*sin(2.03*phase))*exp(-8*t); break;
		case PLUCK_TRACK: tone=(tone+0.6*two)*exp(-21*t); break;
		case PAD_TRACK: tone=(tone+sin(phase*1.006))*0.55*least(1,t*24); break;
		case REED_TRACK: tone=0.8*tone+0.25*three+0.16*five; break;
		default: x+=0.2*tone*exp(-4*t); continue;
		}
		x+=0.2*(tone+seq->brightness*0.005*two);
	}
	return env*x*least(1,t*1000)*least(1,remaining*500);
}

/* Allow a frame of rounding at tempos whose cycle duration is fractional. */
static int cycle_boundary(Frame frames,Frame period,int bpm)
{
	Frame ticks=llabs(frames*bpm), error=ticks%period;
	return (ticks==0 || ticks>bpm) && (error<=bpm || period-error<=bpm);
}

/* Keep partial splits, offsets, fades and different gains independent. */
void merge_repeats(struct song *s,int track,int rate)
{
	for (int i=0;i<s->n;i++) {
		struct clip *l=&s->clips[i];
		if (l->track!=track || !l->pattern || l->fadeout) continue;
		int count=pattern_steps(s,&s->sequence[track],l->pattern-1);
		Frame period=(Frame)rate*15*count;
		for (int j=0;j<s->n;j++) {
			struct clip r=s->clips[j];
			if (r.track!=track || r.pattern!=l->pattern || l->at+l->len!=r.at ||
			    l->color!=r.color || strcmp(l->title,r.title) ||
			    l->gain!=r.gain || r.fadein || r.fadeout || l->start>MAX_FRAMES-l->len-r.len) continue;
			if (!cycle_boundary(l->start+l->len-r.start,period,s->bpm) ||
			    !cycle_boundary(l->len,period,s->bpm) || !cycle_boundary(r.len,period,s->bpm)) continue;
			l->len+=r.len;
			memmove(s->clips+j,s->clips+j+1,(--s->n-j)*sizeof r);
			if (j<i) i--;
			l=&s->clips[i];
			j=-1;
		}
	}
}

/* Step masks include held pitches. Each pitch keeps its attack velocity and
   oscillator phase across ties, even when playback begins inside a note. */
double step_sound(const struct session *d,const struct sequence *q,int k,int length,double phase,int bpm,Frame frame,int rate)
{
	uint64_t notes=q->steps[k];
	if (!notes) return 0;
	double unit=15./bpm;
	int end=k-k%PATTERN_STEPS+length;
	if (!q->strum && !q->ties[k] && (k+1>=end || !q->ties[k+1])) {
		double gain=q->velocity[k]?q->velocity[k]/100.:1;
		return gain*voice(d,notes,phase*unit,(1-phase)*unit,frame,q,rate);
	}
	double sum=0;
	for (;notes;notes&=notes-1) {
		uint64_t bit=notes&-notes;
		int first=k,last=k;
		while (first%PATTERN_STEPS && (q->ties[first]&bit)) first--;
		while (last+1<end && (q->ties[last+1]&bit)) last++;
		double gain=q->velocity[first]?q->velocity[first]/100.:1;
		double start=(k-first+phase)*unit;
		if (q->strum && q->instrument!=BEAT_TRACK) {
			uint64_t chord=q->steps[first]&~q->ties[first];
			int rank=__builtin_popcountll(chord&(bit-1));
			if (q->strum==2) rank=__builtin_popcountll(chord)-rank-1;
			int n=__builtin_popcountll(chord);
			double delay=fmin(q->stagger*.001,unit*.8/(n>1?n-1:1));
			start-=rank*delay;
			if (start<0) continue;
			unsigned seed=(first*131u+__builtin_ctzll(bit)*3571u)*2654435761u;
			gain*=1+q->humanize*.01*((seed>>16)/32767.5-1);
		}
		sum+=gain*voice(d,bit,start,(last-k+1-phase)*unit,frame,q,rate);
	}
	return sum;
}

static int render_arrangement(void *ctx,wave_sink sink,void *out,int floating)
{
	struct arrangement *a=ctx;
	const struct song *s=a->song;
	const struct source *sources=a->session->sources;
	int rate=s->format.rate, nc=s->format.channels, bytes=s->format.bits/8;
	if (!unchanged(s,sources)) return 0;
	struct song live;
	if (a->update) { live=*s; s=&live; }
	/* Delay and short, diffused room returns. Only allocate for a send or live mixing. */
	int need=!!a->update,size=1+rate/4,head=0;
	for (int i=0;i<=TRACKS;i++) need|=s->mixer[i].send || s->mixer[i].room || s->mixer[i].enabled&(3u<<16);
	double *delay=need?calloc(4*size,sizeof(double)):NULL;
	if (need && !delay) return 0;
	struct processor processors[TRACKS][SLOTS]={0};
	double filter[TRACKS][2]={0},tracks[TRACKS][1024][2],level[1024],plain[2048];
	int lines=0,returns=0;                       /* returns: something was sent to the delay or the room */
	for (int id=0;id<TRACKS;id++) for (int j=0;j<SLOTS;j++)
		if (a->update || s->mixer[id].chain[j].kind>=TAP_DELAY) lines++;
	float *rings=lines?calloc((size_t)lines*2*size,sizeof(float)):NULL;
	if (lines && !rings) { free(delay); return 0; }
	for (int id=0;id<TRACKS;id++) for (int j=0;j<SLOTS;j++)
		if (a->update || s->mixer[id].chain[j].kind>=TAP_DELAY)
			processors[id][j].line=rings+2*size*(--lines);
	for (Frame pos=a->a;pos<a->b;) {
		int n=a->b-pos>1024?1024:(int)(a->b-pos);
		if (a->update) a->update(&live);
		int solo=s->mixer[TRACKS].solo,pattern=0;
		for (int i=0;i<s->tracks;i++) solo|=s->mixer[i].solo;
		for (int i=0;i<BANKS*STEPS;i++) pattern|=s->steps[i];
		double send[1024][2]={{0}},room[1024][2]={{0}},peaks[TRACKS]={0};
		double mix[1024][2]={{0}};
		memset(tracks,0,s->tracks*sizeof *tracks);
		unsigned char buf[8192];
		for (int j=0;j<=s->n;j++) {
			int seq=j==s->n;
			if (seq && !pattern) break;
			struct clip c=seq?(struct clip){.track=TRACKS,.len=s->length}:s->clips[j];
			const struct sequence *sequence=seq?NULL:&s->sequence[c.track];
			int instrument=sequence?sequence->instrument:AUDIO_TRACK;
			int generated=seq || instrument,lane_timing=0;
			if (instrument==BEAT_TRACK) for (int pad=0;pad<PADS;pad++) lane_timing|=sequence->lane_swing[pad];
			const struct strip *m=&s->mixer[c.track];
			if (m->mute || (solo && !m->solo)) continue;
			if (pos+n<=c.at || pos>=c.at+c.len) continue;
			int first=c.at>pos?c.at-pos:0, last=c.at+c.len<pos+n?c.at+c.len-pos:n;
			const struct source *src=generated?&s->format:sources+c.source;
			int bytes=(last-first)*src->stride;
			if (!generated && pread(src->fd,buf,bytes,src->offset+(c.start+pos+first-c.at)*src->stride)!=bytes) { free(rings); free(delay); return 0; }
			double gain=db(c.gain+m->gain);
			int moves=0;
			for (int i=0;i<STEPS;i++) moves|=m->automation[i];
			struct walk walks[PADS]={WALK,WALK,WALK,WALK,WALK,WALK};
			struct sequence modulated;
			if (!seq && m->enabled) {
				modulated=*sequence;
				sequence=&modulated;
				modulated.attack=automate(m,6,pos,s->length,sequence->attack);
				modulated.release=automate(m,7,pos,s->length,sequence->release);
				modulated.lfo=automate(m,8,pos,s->length,sequence->lfo);
				modulated.brightness=automate(m,9,pos,s->length,sequence->brightness);
				if (m->enabled&(1u<<11)) modulated.tune=lround(automate(m,11,pos,s->length,50)*.24)-12;
				modulated.offset=automate(m,12,pos,s->length,sequence->offset);
				if (m->enabled&(1u<<13)) modulated.shape=lround(automate(m,13,pos,s->length,0)*.03);
				if (m->enabled&(1u<<14)) modulated.stagger=lround(automate(m,14,pos,s->length,0)*.6);
				if (m->enabled&(1u<<15)) modulated.humanize=lround(automate(m,15,pos,s->length,0)*.4);
			}
			for (int i=first;i<last;i++) {
				Frame rel=pos+i-c.at;
				double l=gain;
				if (rel<c.fadein) l*=(rel+0.5)/c.fadein;
				if (c.len-rel<=c.fadeout) l*=(c.len-rel-0.5)/c.fadeout;
				if (moves) {
					Frame beat=rate*15, ticks=(pos+i)*s->bpm;
					int slot=ticks/beat%STEPS, v=m->automation[slot], w=m->automation[(slot+1)%STEPS];
					if (v || w) l*=1+(v+(w-v)*((double)(ticks%beat)/beat))/100;
				}
				level[i]=l;
			}
			double (*to)[2]=seq?mix:tracks[c.track];
			if (!generated) {
				int count=(last-first)*src->channels;
				if (src->bits==16) for (int i=0;i<count;i++) plain[i]=(int16_t)(buf[2*i]|buf[2*i+1]<<8)/32768.;
				else for (int i=0;i<count;i++) plain[i]=sample32(buf+i*(src->bits/8),src->bits)/2147483648.;
				const double *x=plain;
				for (int i=first;i<last;i++,x+=src->channels) {
					if (nc==1) to[i][0]+=(src->channels==2?0.5*(x[0]+x[1]):x[0])*level[i];
					else { to[i][0]+=x[0]*level[i]; to[i][1]+=x[src->channels==1?0:1]*level[i]; }
				}
				continue;
			}
			for (int i=first;i<last;i++) {
				double note=0,f;
				Frame frame=c.start+pos+i-c.at;
				if (seq) {
					Frame ticks=frame*s->bpm, unit=(Frame)rate*15, step=ticks/unit;
					f=(double)(ticks%unit)/unit;
					uint64_t mask=s->steps[step%STEPS+STEPS*s->bars[step/STEPS%BARS]];
					if (mask) note=voice(a->session,mask,f*15/s->bpm,(1-f)*15/s->bpm,frame,sequence,rate);
				} else if (lane_timing) {
					for (int d=0;d<PADS;d++) {
						int swing=sequence->lane_swing[d]?sequence->lane_swing[d]:sequence->swing;
						int k=swung_step(s,&c,frame,rate,&f,swing,walks+d);
						if (!(sequence->steps[k]&(1ULL<<d))) continue;
						double gain=sequence->velocity[k]?sequence->velocity[k]/100.:1;
						note+=gain*voice(a->session,1ULL<<d,f*15/s->bpm,(1-f)*15/s->bpm,frame,sequence,rate);
					}
				} else {
					int k=swung_step(s,&c,frame,rate,&f,s->sequence[c.track].swing,walks);
					if (!sequence->steps[k]) continue;
					note=step_sound(a->session,sequence,k,pattern_steps(s,sequence,k/PATTERN_STEPS),f,s->bpm,frame,rate);
				}
				for (int k=0;k<nc;k++) to[i][k]+=note*level[i];
			}
		}
		for (int id=0;id<s->tracks;id++) {
			const struct strip *m=s->mixer+id;
			if (m->mute || (solo && !m->solo)) continue;
			/* What automation does not move is worked out here, once for all of these frames. */
			unsigned moving=s->length?m->enabled:0;
			double volume=100*.01,pan=(m->pan+100)*.5*.02-1,cutoff=s->sequence[id].cutoff,pole=0,amount[SLOTS];
			if (cutoff) pole=1-exp(-2*M_PI*18000*exp(-5*cutoff*.01)/rate);
			int used[SLOTS],units=0;
			for (int j=0;j<SLOTS;j++) if (m->chain[j].kind && !m->chain[j].bypass) { used[units++]=j; amount[j]=m->chain[j].amount; }
			int sends=(m->send || moving&(1u<<16)?1:0)|(m->room || moving&(1u<<17)?2:0);
			returns|=sends;
			double peak=0;
			for (int i=0;i<n;i++) {
				Frame at=pos+i;
				if (moving&(1u<<0)) volume=automate(m,0,at,s->length,100)*.01;
				if (moving&(1u<<1)) pan=automate(m,1,at,s->length,(m->pan+100)*.5)*.02-1;
				if (moving&(1u<<10)) {
					cutoff=automate(m,10,at,s->length,s->sequence[id].cutoff);
					pole=1-exp(-2*M_PI*18000*exp(-5*cutoff*.01)/rate);
				}
				double time=units?(double)at/rate:0;
				for (int ch=0;ch<nc;ch++) {
					double x=tracks[id][i][ch];
					if (cutoff) x=filter[id][ch]+=(x-filter[id][ch])*pole;
					for (int u=0;u<units;u++) {
						int j=used[u];
						if (!ch && moving&(1u<<(2+j))) amount[j]=automate(m,2+j,at,s->length,m->chain[j].amount);
						x=insert_sample(&processors[id][j],m->chain[j].kind,ch,nc,x,amount[j],time,rate,size);
					}
					x*=volume;
					if (nc==2) x*=1-most(0,ch?-pan:pan);
					mix[i][ch]+=x;
					if (fabs(x)>peak) peak=fabs(x);
					if (sends&1) send[i][ch]+=x*automate(m,16,at,s->length,m->send)*.01;
					if (sends&2) room[i][ch]+=x*automate(m,17,at,s->length,m->room)*.01;
				}
			}
			peaks[id]=peak;
		}
		if (a->level) for (int i=0;i<s->tracks;i++) a->level(i,(int)fmin(100,peaks[i]*100));
		double master=db(s->master), echo=db(s->returns[0]),reverb=db(s->returns[1]);
		if (returns) {                               /* (until then all of the delay's memory is 0) */
			double *space=delay+2*size;
			static const int taps[]={29,43,61,79};
			for (int i=0,h=head;i<n;i++,h=h+1==size?0:h+1) for (int ch=0;ch<nc;ch++) {
				int p=2*h+ch;
				mix[i][ch]+=delay[p]*echo;
				delay[p]=send[i][ch]+delay[p]*0.35;
				double wet=0;
				for (int t=0;t<4;t++) {
					int from=h-rate*(taps[t]+ch*2)/1000;
					wet+=space[2*(from<0?from+size:from)+ch]*0.25;
				}
				space[p]=room[i][ch]+0.65*wet;
				mix[i][ch]+=wet*reverb;
			}
		}
		for (int i=0;i<n;i++) {
			double click=a->click?click_sample(pos+i,rate,s->bpm,bar_beats(s)):0;
			for (int ch=0;ch<nc;ch++) {
				double x=mix[i][ch]*=master;
				if (click) x=mix[i][ch]+=click;
				if (floating) continue;
				uint32_t v=(int32_t)nearest(least(2147483647.,most(-2147483648.,x*2147483648.)));
				for (int k=0;k<bytes;k++) buf[(i*nc+ch)*bytes+k]=v>>(32-8*bytes+k*8);
			}
		}
		head=(head+n)%size;
		if (floating && nc==1) for (int i=1;i<n;i++) mix[i/2][i%2]=mix[i][0];
		if (!sink(out,floating?(const unsigned char *)mix:buf,n)) { free(rings); free(delay); return 0; }
		pos+=n;
	}
	free(rings); free(delay);
	return unchanged(s,sources);
}

int arrange_stream(void *ctx,wave_sink sink,void *out)
{
	return render_arrangement(ctx,sink,out,0);
}

int arrange_double(void *ctx,wave_sink sink,void *out)
{
	return render_arrangement(ctx,sink,out,1);
}
