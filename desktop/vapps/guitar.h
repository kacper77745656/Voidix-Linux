/* Stereo insert for live guitar. Memory and coefficients are set up before streaming. */
#ifndef VMEDIA_GUITAR_H
#define VMEDIA_GUITAR_H
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "guitar_pick.h"

enum { G_CLEAN, G_NYLON, G_STEEL, G_TAPE, G_DUST, G_DRIFT, G_COUNT };
struct guitar_eq { double b0,b1,b2,a1,a2,z1[2],z2[2]; };
struct guitar_fx {
	struct guitar_eq eq[3],body[6];
	struct guitar_pick pick;
	double low[2],attack[2],sustain[2],air[2],pre,release,limiter;
	int boost,limited;
	double bridge_lp,pick_lp,rise,fall,decay;
	double tape[4096][2],phase, flutter, rate, mix, gain, held[2];
	unsigned pos;
	int preset;
};
static void guitar_band(struct guitar_eq *f, double rate,double hz,double q,double db)
{
	double w=2*M_PI*fmin(hz,rate*.44)/rate, a=pow(10,db/40), alpha=sin(w)/(2*q);
	double norm=1/(1+alpha/a);
	*f=(struct guitar_eq){.b0=(1+alpha*a)*norm,.b1=-2*cos(w)*norm,
		.b2=(1-alpha*a)*norm,.a1=-2*cos(w)*norm,.a2=(1-alpha/a)*norm};
}
/* Parallel, damped soundboard modes and an envelope-dependent bridge
   response. The incoming strings excite the body directly, including chords. */
static double soundboard(struct guitar_fx *g,double v,int c)
{
	int nylon=g->preset==G_NYLON;
	g->attack[c]+=(fabs(v)-g->attack[c])*(fabs(v)>g->attack[c]?g->rise:g->fall);
	g->sustain[c]+=(fabs(v)-g->sustain[c])*g->decay;
	double transient=fmax(0,g->attack[c]-g->sustain[c])/(.015+g->attack[c]);
	g->low[c]+=(v-g->low[c])*g->bridge_lp;
	double pick=v-g->low[c];
	g->air[c]+=(pick-g->air[c])*g->pick_lp;
	double bridge=nylon?g->low[c]*(.92-.32*transient):.52*v+(.95+.7*transient)*g->air[c];
	double body=0;
	for (int j=0;j<6;j++) {
		struct guitar_eq *m=g->body+j;
		double y=m->b0*bridge+m->z1[c];
		m->z1[c]=m->z2[c]-m->a1*y;
		m->z2[c]=-m->b0*bridge-m->a2*y;
		body+=y;
	}
	return ((nylon?.75:.84)*bridge+body)*(nylon?.83:.70);
}

static void guitar_setup(struct guitar_fx *g,int preset,int rate)
{
	/* Body resonance, midrange and pick attack. These shape the amp signal. */
	static const double bands[G_COUNT][6]={
		{180,0,800,0,3500,0}, {145,8,850,-9,2600,5}, {139,14,570,-6,3700,2},
		{170,3,870,1,4500,-7}, {135,-6,1200,4,4200,-10}, {230,3,700,-2,3800,-4}
	};
	memset(g,0,sizeof *g);
	g->rate=rate; g->preset=preset; g->pre=g->limiter=1;
	g->release=1-exp(-12./rate);
	g->bridge_lp=1-exp(-2*M_PI*(preset==G_NYLON?950:2300)/rate);
	g->pick_lp=1-exp(-2*M_PI*5000/rate);
	g->rise=1-exp(-6100./rate); g->fall=1-exp(-144./rate); g->decay=1-exp(-34./rate);
	static const int modes[2][6]={{101,175,285,395,525,1070},{105,216,361,530,830,1440}};
	for (int i=0;i<6;i++) {
		double angle=2*M_PI*modes[preset==G_STEEL][i]/rate;
		double a=sin(angle)/(2*(i<3?8.:5.));
		g->body[i]=(struct guitar_eq){.b0=a*(i<3?1.3:.72)/(1+a),
			.a1=-2*cos(angle)/(1+a),.a2=(1-a)/(1+a)};
	}
	for (int i=0;i<3;i++) guitar_band(&g->eq[i],rate,bands[preset][i*2],i==0?(preset==G_STEEL?.70:1.15):.68,bands[preset][i*2+1]);
}
static int guitar_process(struct guitar_fx *g,int16_t *buf,int frames,int blend,int volume)
{
	int peak=0;
	double boost=pow(10,g->boost/20.);
	int channel=0;
	if (g->pick.bank) {
		double power[2]={0};
		for (int i=0;i<frames*2;i++) power[i&1]+=(double)buf[i]*buf[i];
		/* Avoid phase changes from swapping stereo channels on each block. */
		if (power[1]>4*power[0]) g->pick.channel=1;
		else if (power[0]>4*power[1]) g->pick.channel=0;
		channel=g->pick.channel;
	}
	for (int i=0;i<frames;i++) {
		g->mix+=(blend*.01-g->mix)*.006;
		g->gain+=(volume*.01-g->gain)*.006;
		g->pre+=(boost-g->pre)*.004;
		double pluck=g->pick.bank?pick_sample(&g->pick,buf[2*i+channel]*g->pre/32768.,g->rate):0;
		double delay=0;
		if (g->preset==G_TAPE || g->preset==G_DRIFT) {
			double depth=g->preset==G_DRIFT?.0024:.00048;
			delay=g->rate*(.004+depth*(sin(g->phase)+.09*sin(g->flutter)));
			g->phase+=2*M_PI*.86/g->rate;
			g->flutter+=2*M_PI*6.7/g->rate;
		}
		double pair[2];
		for (int c=0;c<2;c++) {
			double dry=buf[2*i+c]*g->pre/32768.,v=dry;
			if (g->preset!=G_CLEAN) for (int j=0;j<3;j++) {
				struct guitar_eq *f=g->eq+j;
				double y=f->b0*v+f->z1[c];
				f->z1[c]=f->b1*v-f->a1*y+f->z2[c];
				f->z2[c]=f->b2*v-f->a2*y;
				v=y;
			}
			if (g->pick.bank) v=pluck;
			else if (g->preset==G_NYLON || g->preset==G_STEEL) v=soundboard(g,v,c);
			if (g->preset==G_DUST) {
				if (!(g->pos%4)) g->held[c]=round(tanh(1.65*v)*512)/640;
				v=g->held[c];
			}
			if (delay>0) {
				g->tape[g->pos&4095][c]=tanh(2*v)*.68;
				unsigned k=g->pos-(unsigned)delay;
				double a=g->tape[k&4095][c],b=g->tape[(k-1)&4095][c];
				v=a+(b-a)*(delay-floor(delay));
				if (g->preset==G_DRIFT) v=.6*v+.4*dry;
			}
			pair[c]=(dry+(v-dry)*g->mix)*g->gain;
		}
		/* Linked stereo peak limiter, immediate attack and 83 ms release. */
		double level=fmax(fabs(pair[0]),fabs(pair[1]));
		g->limiter=fmin(g->limiter+(1-g->limiter)*g->release,.89/fmax(.89,level));
		if (g->limiter<.95) g->limited=(int)g->rate/4;
		else if (g->limited) g->limited--;
		for (int c=0;c<2;c++) {
			double y=pair[c]*g->limiter;
			int sample=(int)lrint(fmax(-32768,fmin(32767,y*32768)));
			buf[2*i+c]=sample;
			int mag=sample<0?-sample:sample;
			if (mag>peak) peak=mag;
		}
		g->pos++;
	}
	return peak;
}
#endif
