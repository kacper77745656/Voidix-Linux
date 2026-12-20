/* Feed a synthetic chord through all six stereo paths without a device. */
#include <assert.h>
#include <stdio.h>
#include "guitar.h"

int main(void)
{
	static const int rates[]={44100,48000,96000,192000};
	static int16_t input[32768],out[G_COUNT][32768];
	for (int r=0;r<4;r++) {
		for (int i=0;i<16384;i++) {
			double phase=2*M_PI*i/rates[r];
			input[2*i]=9000*sin(110*phase)+3500*sin(165*phase)+2700*sin(3300*phase);
			input[2*i+1]=6400*sin(220*phase);
		}
		for (int mode=0;mode<G_COUNT;mode++) {
			struct guitar_fx g;
			guitar_setup(&g,mode,rates[r]);
			memcpy(out[mode],input,sizeof input);
			int peak=guitar_process(&g,out[mode],16384,100,100);
			assert(peak>1000 && peak<32767);
			for (int j=0;j<mode;j++) assert(memcmp(out[mode],out[j],sizeof input));
			guitar_setup(&g,mode,rates[r]);
			int16_t bypass[32768];
			memcpy(bypass,input,sizeof input);
			guitar_process(&g,bypass,16384,0,100);
			assert(!memcmp(bypass+8192,input+8192,sizeof input-8192*sizeof *input));
		}
	}
	puts("Six distinct guitar signals and dry bypass passed at four rates");
}
