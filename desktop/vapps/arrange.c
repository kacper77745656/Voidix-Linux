#include "arrange.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

int add_track(struct song *s,Frame frames,Frame at)
{
	if (s->tracks>=TRACKS || s->n>=CLIPS || frames<1 || frames>MAX_FRAMES-at) return 0;
	s->clips[s->n++]=(struct clip){.track=s->tracks++,.at=at,.len=frames};
	extent(s);
	return 1;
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
	if (!changed || !next.n) return 0;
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

static double db(int n) { return pow(10,n/20.); }

/* Synth voices stop at the step boundary. The envelope suppresses hard clicks. */
static double synth(unsigned mask,double t,double remaining,Frame frame,int instrument,int octave)
{
	double x=0;
	if (mask&1) x+=0.55*sin(2*M_PI*(54*t+3*(1-exp(-45*t))))*exp(-20*t);
	uint32_t u=(uint32_t)frame*747796405u+2891336453u;
	u=((u>>((u>>28)+4))^u)*277803737u;
	double noise=(int32_t)(u^(u>>22))/2147483648.;
	if (mask&2) x+=0.38*noise*exp(-30*t);
	if (mask&4) x+=0.23*noise*exp(-85*t);
	for (int i=0;i<NOTES;i++) if (mask&(1u<<(i+DRUMS))) {
		double phase=2*M_PI*261.625565*exp2(i/12.+(octave-4))*t;
		double tone=sin(phase);
		switch (instrument) {
		case PIANO_TRACK:
			tone=(tone+0.30*sin(2*phase)*exp(-10*t)+0.12*sin(3*phase)*exp(-18*t))*exp(-5*t);
			break;
		case BASS_TRACK: tone=(tone+0.25*sin(2*phase))*exp(-2*t); break;
		case ORGAN_TRACK: tone=0.65*tone+0.25*sin(2*phase)+0.10*sin(3*phase); break;
		case SYNTH_TRACK: tone=0.6*tone+0.3*sin(2*phase)+0.15*sin(3*phase)+0.08*sin(4*phase); break;
		default: x+=0.2*tone*exp(-4*t); continue;
		}
		x+=0.2*tone;
	}
	return x*fmin(1,t*1000)*fmin(1,remaining*500);
}

int arrange_stream(void *ctx,wave_sink sink,void *out)
{
	struct arrangement *a=ctx;
	const struct song *s=a->song;
	const struct source *sources=a->session->sources;
	int rate=sources->rate, nc=sources->channels, bytes=sources->bits/8;
	for (int i=0;i<s->tracks;i++)
		if (!s->sequence[i].instrument && !intact(sources+i)) return 0;
	struct song live;
	if (a->update) { live=*s; s=&live; }
	/* One shared stereo delay return. Only allocate for a send or live mixing. */
	int need=!!a->update,size=1+rate/4,head=0;
	for (int i=0;i<=TRACKS;i++) need|=s->mixer[i].send;
	double *delay=need && a->lane<0?calloc(2*size,sizeof(double)):NULL;
	if (need && a->lane<0 && !delay) return 0;
	for (Frame pos=a->a;pos<a->b;) {
		int n=a->b-pos>1024?1024:(int)(a->b-pos);
		if (a->update) a->update(&live);
		int solo=s->mixer[TRACKS].solo,pattern=0;
		for (int i=0;i<s->tracks;i++) solo|=s->mixer[i].solo;
		for (int i=0;i<BANKS*STEPS;i++) pattern|=s->steps[i];
		double send[1024][2]={{0}};
		double mix[1024][2]={{0}};
		unsigned char buf[8192];
		for (int j=0;j<=s->n;j++) {
			int seq=j==s->n;
			if (seq && (!pattern || a->lane>=0)) break;
			struct clip c=seq?(struct clip){.track=TRACKS,.len=s->length}:s->clips[j];
			const struct sequence *sequence=seq?NULL:&s->sequence[c.track];
			int instrument=sequence?sequence->instrument:AUDIO_TRACK;
			int generated=seq || instrument;
			const struct strip *m=&s->mixer[c.track];
			if (a->lane>=0 ? c.track!=a->lane : m->mute || (solo && !m->solo)) continue;
			if (pos+n<=c.at || pos>=c.at+c.len) continue;
			int first=c.at>pos?c.at-pos:0, last=c.at+c.len<pos+n?c.at+c.len-pos:n;
			const struct source *src=sources+(seq?0:c.track);
			int bytes=(last-first)*src->stride;
			if (!generated && pread(src->fd,buf,bytes,src->offset+(c.start+pos+first-c.at)*src->stride)!=bytes) { free(delay); return 0; }
			double gain=db(c.gain+(a->lane>=0?0:m->gain));
			for (int i=first;i<last;i++) {
				Frame rel=pos+i-c.at;
				double level=gain, note=0;
				if (rel<c.fadein) level*=(rel+0.5)/c.fadein;
				if (c.len-rel<=c.fadeout) level*=(c.len-rel-0.5)/c.fadeout;
				if (a->lane<0) {
					Frame unit=rate*15, ticks=(pos+i)*s->bpm;
					int step=ticks/unit%STEPS;
					double f=(double)(ticks%unit)/unit;
					int v=m->automation[step],w=m->automation[(step+1)%STEPS];
					if (v || w) level*=1+(v+(w-v)*f)/100;
				}
				if (generated) {
					Frame unit=(Frame)rate*15;
					Frame frame=seq?pos+i:c.start+rel;
					Frame ticks=frame*s->bpm, step=ticks/unit;
					double f=(double)(ticks%unit)/unit;
					const unsigned *steps=seq?s->steps:sequence->steps;
					const unsigned *bars=seq?s->bars:sequence->bars;
					unsigned mask=steps[step%STEPS+STEPS*bars[step/STEPS%BARS]];
					if (mask) note=synth(mask,f*15/s->bpm,(1-f)*15/s->bpm,frame,instrument,seq?4:sequence->octave);
				}
				for (int k=0;k<nc;k++) {
					int ch=src->channels==1?0:k;
					const unsigned char *p=buf+(i-first)*src->stride+ch*(src->bits/8);
					double x=generated?note:sample32(p,src->bits)/2147483648.;
					if (!generated && nc==1 && src->channels==2)
						x=0.5*(x+sample32(p+src->bits/8,src->bits)/2147483648.);
					if (nc==2 && a->lane<0) x*=1-fmax(0,(k?-1:1)*m->pan*.01);
					mix[i][k]+=x*level;
					if (delay) send[i][k]+=x*level*m->send*.01;
				}
			}
		}
		for (int i=0;i<n;i++) for (int ch=0;ch<nc;ch++) {
			if (delay) {
				int p=2*((head+i)%size)+ch;
				mix[i][ch]+=delay[p];
				delay[p]=send[i][ch]+delay[p]*0.35;
			}
			uint32_t x=(int32_t)llround(fmin(2147483647.,fmax(-2147483648.,mix[i][ch]*2147483648.)));
			for (int k=0;k<bytes;k++) buf[(i*nc+ch)*bytes+k]=x>>(32-8*bytes+k*8);
		}
		head=(head+n)%size;
		if (!sink(out,buf,n)) { free(delay); return 0; }
		pos+=n;
	}
	free(delay);
	for (int i=0;i<s->tracks;i++)
		if (!s->sequence[i].instrument && !intact(sources+i)) return 0;
	return 1;
}
