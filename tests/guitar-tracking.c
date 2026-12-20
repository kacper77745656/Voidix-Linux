/* Test samples only. No recording or audio device access. */
#include "guitar.h"
#include <assert.h>
#include <stdio.h>

static int16_t source[16*96000],bank[16*96000];
static void load(const char *path,int16_t *data)
{
	FILE *f=fopen(path,"rb");
	assert(f && fread(data,1,sizeof bank,f)==sizeof bank);
	fclose(f);
}

static void wobble(int key)
{
	struct guitar_pick p;
	pick_setup(&p,bank,48000);
	double phase=0;
	for (int j=0;j<48000;j++) {
		double t=j/48000.;
		phase+=2*M_PI*440*exp2((key-69+.56*sin(34*t))/12.)/48000;
		double v=.13*exp(-t*3)*(sin(phase)+.7*sin(2*phase)+.3*sin(3*phase));
		if (j>17000 && j<18100) v=0;
		if (j>26000 && j<26800) v=.1*sin(2*phase);
		if (j<150) v+=.15*cos(phase*18.77);
		double previous=p.voices[0].pos;
		pick_sample(&p,v,48000);
		if (j>2400) assert(p.note==key && p.voices[0].pos>=previous);
	}
}

/* Alternate down/up strokes, change chords before the old strings die,
   then pick individual notes. Keep the input continuous across blocks. */
static void song(int tone)
{
	static const int notes[][6]={
		{48,52,55,60,64},{64,60,55,52,48},{48,52,55,62,64},
		{43,47,50,55,59,67},{67,59,55,50,47,43},{45,52,57,60,64},
		{50,57,62,66},{67,62,57,50},{64},{62},{60},{59}
	};
	enum { beat=7200, length=12*beat };
	static double input[length+48000];
	memset(input,0,sizeof input);
	for (int j=0;j<12;j++) {
		for (int i=0;i<6 && notes[j][i];i++) {
			int key=notes[j][i],slot=(key-24+2)/5;
			double step=.5*exp2((key-24-5*slot)/12.);
			for (int t=0;t<beat*2;t++) {
				double fade=fmin(1,(beat*2-t)/2400.);
				input[j*beat+i*270+t]+=fade*source[slot*96000+(int)(t*step)]/16.;
			}
		}
	}
	struct guitar_fx g;
	guitar_setup(&g,tone,48000);
	g.boost=12;
	int first=-1,last=-1;
	for (int j=0;j<length+48000;j+=240) {
		int16_t buf[480];
		int loud=0;
		for (int i=0;i<240;i++) {
			buf[i*2]=buf[i*2+1]=lrint(input[j+i]);
			if (fabs(input[j+i])>5) loud=1;
		}
		int peak=guitar_process(&g,buf,240,100,90);
		assert(!g.pick.note && peak<=29164);
		if (loud && first<0) first=j;
		if (peak>0) last=j;
		if (loud) assert(peak>0);
		if (j>2400 && j<length) assert(peak>0);
	}
	assert(first>=0 && first<2400 && last>=length && last<length+40000);
}

int main(int argc,char **argv)
{
	if (argc!=3) return 1;
	load(argv[1],source);
	load(argv[2],bank);
	song(G_NYLON);
	song(G_STEEL);
	for (int k=40;k<=76;k+=3) wobble(k);
	puts("Continuous nylon and steel passage and 13 pitch stability tests passed");
}
