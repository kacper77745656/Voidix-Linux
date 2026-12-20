/* Stereo insert for live guitar. Memory and coefficients are set up before streaming. */
#ifndef VMEDIA_GUITAR_H
#define VMEDIA_GUITAR_H
#include <math.h>
#include <stdint.h>
#include <string.h>

enum { G_CLEAN, G_NYLON, G_STEEL, G_TAPE, G_DUST, G_DRIFT, G_COUNT };
struct guitar_eq { double b0,b1,b2,a1,a2,z1[2],z2[2]; };
struct guitar_fx {
	struct guitar_eq eq[3];
	double tape[4096][2],phase, flutter, rate, mix, gain, held[2], env[2];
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
static void guitar_setup(struct guitar_fx *g,int preset,int rate)
{
	/* Body resonance, midrange and pick attack. These shape the amp signal. */
	static const double bands[G_COUNT][6]={
		{180,0,800,0,3500,0}, {190,4,950,-2,3650,-9}, {125,2,490,-4,3500,5},
		{170,3,870,1,4500,-7}, {135,-6,1200,4,4200,-10}, {230,3,700,-2,3800,-4}
	};
	memset(g,0,sizeof *g);
	g->rate=rate; g->preset=preset;
	for (int i=0;i<3;i++) guitar_band(&g->eq[i],rate,bands[preset][i*2],i==0?1.15:.68,bands[preset][i*2+1]);
}
static int guitar_process(struct guitar_fx *g,int16_t *buf,int frames,int blend,int volume)
{
	int peak=0;
	for (int i=0;i<frames;i++) {
		g->mix+=(blend*.01-g->mix)*.006;
		g->gain+=(volume*.01-g->gain)*.006;
		double delay=0;
		if (g->preset==G_TAPE || g->preset==G_DRIFT) {
			double depth=g->preset==G_DRIFT?.0024:.00048;
			delay=g->rate*(.004+depth*(sin(g->phase)+.09*sin(g->flutter)));
			g->phase+=2*M_PI*.86/g->rate;
			g->flutter+=2*M_PI*6.7/g->rate;
		}
		for (int c=0;c<2;c++) {
			double dry=buf[2*i+c]/32768.,v=dry;
			if (g->preset!=G_CLEAN) for (int j=0;j<3;j++) {
				struct guitar_eq *f=g->eq+j;
				double y=f->b0*v+f->z1[c];
				f->z1[c]=f->b1*v-f->a1*y+f->z2[c];
				f->z2[c]=f->b2*v-f->a2*y;
				v=y;
			}
			if (g->preset==G_NYLON) {
				g->env[c]+=(fabs(v)-g->env[c])*(fabs(v)>g->env[c]?.02:.0003);
				v=tanh(v*1.15)/(1+.6*g->env[c]);
			}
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
			double y=(dry+(v-dry)*g->mix)*g->gain;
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
