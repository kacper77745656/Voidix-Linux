/* Short overlapping pitch windows drive a sample player with a separate
   release tail. */
#ifndef VMEDIA_GUITAR_PICK_H
#define VMEDIA_GUITAR_PICK_H
#include <math.h>
#include <stdint.h>
#include <string.h>

struct guitar_voice {
	double step,pos,level,gate;
	int slot,releasing;
};
struct guitar_pick {
	const int16_t *bank;
	double history[512],sum,fs,rms,slow;
	int decimate,count,head,hop,note,candidate,stable,quiet,attack,age,silent,channel;
	struct guitar_voice voices[2];
};

static void pick_setup(struct guitar_pick *p,const int16_t *bank,int rate)
{
	memset(p,0,sizeof *p);
	p->bank=bank;
	p->decimate=(rate+11999)/12000;
	p->fs=(double)rate/p->decimate;
	p->age=100;
}

static void pick_start(struct guitar_pick *p,int key,int rate,double level)
{
	struct guitar_voice *v=p->voices;
	p->voices[1]=*v;
	p->voices[1].releasing=1;
	int slot=(key-24+2)/5;
	const int16_t *s=p->bank+slot*96000;
	int start=0;
	while (start<2400 && s[start]<96 && s[start]>-96) start++;
	*v=(struct guitar_voice){.step=24000./rate*exp2((key-24-5*slot)/12.),.slot=slot,
		.pos=start>24?start-24:0,.level=level};
}
static void pick_end(struct guitar_pick *p)
{
	p->voices[0].releasing=1;
	p->note=p->attack=0;
}

/* YIN difference function. Compare octave alternatives before accepting
   a short lag. Preserve the last pitch through small tuning fluctuations. */
static int pick_pitch(struct guitar_pick *p)
{
	double d[172],sum=0;
	int n=(int)(p->fs*.014),limit=(int)(p->fs/73)+1;
	int best=0;
	d[0]=1;
	for (int lag=1;lag<=limit;lag++) {
		double diff=0;
		for (int j=1;j<=n;j++) {
			double v=p->history[(p->head-j)&511]-p->history[(p->head-j-lag)&511];
			diff+=v*v;
		}
		sum+=diff;
		d[lag]=sum>1e-12?diff*lag/sum:1;
		int k=lag-1;
		if (k<4 || k<p->fs/1450 || d[k]>.24 || d[k]>d[k-1] || d[k]>=d[lag]) continue;
		if (!best || (d[k]+.04<d[best]*.6 && k<best*3.15)) best=k;
	}
	if (!best) return 0;
	int k=best;
	double period=k+.5*(d[k-1]-d[k+1])/(d[k-1]+d[k+1]-2*d[k]);
	double pitch=69+12*log2(p->fs/(440*period));
	if (p->note && fabs(pitch-p->note)<.72) return p->note;
	int key=(int)lrint(pitch);
	return key>=39 && key<=88?key:0;
}

static void pick_follow(struct guitar_pick *p,int rate)
{
	int key=p->rms<(p->note?.0015:.003)?0:pick_pitch(p);
	if (key!=p->candidate) { p->candidate=key; p->stable=0; }
	if (p->stable<100) p->stable++;
	if (!key) {
		if (p->quiet<13) p->quiet++;
		if (p->quiet>=13 || p->silent>=7) pick_end(p);
		return;
	}
	p->quiet=0;
	int jump=key-p->note;
	if (jump<0) jump=-jump;
	int need=!p->note?2:jump==12 || jump==19?7:jump==1?5:3;
	if (p->stable<need) return;
	if (key!=p->note || (p->attack && p->age>=15)) {
		p->note=key; p->age=0; p->attack=0;
		pick_start(p,key,rate,fmin(6,1+12*sqrt(p->rms)));
	}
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
			int n=(int)(p->fs*.010);
			double mean=0,power=0;
			for (int i=1;i<=n;i++) {
				double y=p->history[(p->head-i)&511];
				mean+=y; power+=y*y;
			}
			p->rms=sqrt(fmax(0,power/n-mean*mean/(n*n)));
			if (p->rms>=.0015) p->silent=0;
			else if (p->silent<100) p->silent++;
			if (p->age<100) p->age++;
			if (p->attack>0) p->attack--;
			if (p->age>=15 && p->rms>.005 && p->rms>p->slow*2.3) p->attack=6;
			p->slow+=.22*(p->rms-p->slow);
			pick_follow(p,rate);
		}
	}
	double result=0;
	for (int i=0;i<2;i++) {
		struct guitar_voice *v=p->voices+i;
		if (!v->step) continue;
		v->gate+=((v->releasing?0.:1.)-v->gate)*(v->releasing?95.:900.)/rate;
		if (v->pos>=95999 || (v->releasing && v->gate<.0001)) { v->step=0; continue; }
		int n=(int)v->pos;
		const int16_t *s=p->bank+v->slot*96000+n;
		result+=(s[0]+(s[1]-s[0])*(v->pos-n))*v->gate*v->level;
		v->pos+=v->step;
	}
	return result/32768.;
}
#endif
