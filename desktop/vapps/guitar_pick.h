/* One picked note at a time. Analyse the loudest input channel in short
   overlapping windows and play the nearest sampled fret at its tuned rate. */
#ifndef VMEDIA_GUITAR_PICK_H
#define VMEDIA_GUITAR_PICK_H
#include <math.h>
#include <stdint.h>
#include <string.h>

struct guitar_pick {
	const int16_t *bank;
	double history[512],sum,fs,step,pos,amplitude,gate,rms;
	int decimate,count,head,hop,slot,note,candidate,stable,quiet,attack;
};

static void pick_setup(struct guitar_pick *p,const int16_t *bank,int rate)
{
	memset(p,0,sizeof *p);
	p->bank=bank;
	p->decimate=(rate+11999)/12000;
	p->fs=(double)rate/p->decimate;
}

/* Cumulative mean normalized difference. The first strong periodic match
   avoids choosing a subharmonic on a clean pluck. */
static int pick_pitch(struct guitar_pick *p)
{
	double d[172],sum=0,mean=0,power=0;
	int n=(int)(p->fs*.014),limit=(int)(p->fs/73)+1;
	for (int i=1;i<=n;i++) {
		double x=p->history[(p->head-i)&511];
		mean+=x; power+=x*x;
	}
	double rms=sqrt(fmax(0,power/n-mean*mean/(n*n)));
	if (rms>.013 && rms>p->rms*2.1) p->attack=1;
	p->rms=rms;
	if (rms<.004) return 0;
	for (int lag=1;lag<=limit;lag++) {
		double diff=0;
		for (int j=1;j<=n;j++) {
			double v=p->history[(p->head-j)&511]-p->history[(p->head-j-lag)&511];
			diff+=v*v;
		}
		sum+=diff;
		d[lag]=sum>1e-12?diff*lag/sum:1;
		int k=lag-1;
		if (k<4 || k<p->fs/1450 || d[k]>.18 || d[k]>d[k-1] || d[k]>=d[lag]) continue;
		double period=k+.5*(d[k-1]-d[lag])/(d[k-1]+d[lag]-2*d[k]);
		int key=(int)lrint(69+12*log2(p->fs/(440*period)));
		if (key>=39 && key<=88) return key;
	}
	return 0;
}

static double pick_sample(struct guitar_pick *p,double x,int rate)
{
	p->sum+=x;
	if (++p->count==p->decimate) {
		p->history[p->head]=p->sum/p->count;
		p->head=(p->head+1)&511;
		p->sum=0; p->count=0;
		if (++p->hop>=(int)(p->fs*.005)) {
			p->hop=0;
			int key=pick_pitch(p);
			if (key!=p->candidate) { p->candidate=key; p->stable=0; }
			p->stable++;
			if (!key) {
				if (++p->quiet>=4) p->note=0;
			} else if (p->stable>=2) {
				p->quiet=0;
				if (key!=p->note || p->attack) {
					p->note=key; p->attack=0;
					p->slot=(key-24+2)/5;
					p->step=24000./rate*exp2((key-24-5*p->slot)/12.);
					const int16_t *s=p->bank+p->slot*96000;
					int start=0;
					while (start<2400 && s[start]<96 && s[start]>-96) start++;
					p->pos=start>24?start-24:0;
					p->amplitude=fmin(6,1+12*sqrt(p->rms));
					p->gate=0;
				}
			}
		}
	}
	p->gate+=((p->note?1.:0.)-p->gate)*(p->note?900.:95.)/rate;
	if (p->pos>=95999 || !p->step) return 0;
	int n=(int)p->pos;
	const int16_t *s=p->bank+p->slot*96000+n;
	double v=s[0]+(s[1]-s[0])*(p->pos-n);
	p->pos+=p->step;
	return v*p->gate*p->amplitude/32768.;
}
#endif
