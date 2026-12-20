/* Offline USB input fixture. Verify tracking, resampling and level control. */
#include <assert.h>
#include <stdio.h>
#include "guitar.h"

static int16_t bank[16*96000],buf[1920];

int main(int argc,char **argv)
{
	if (argc!=2) return 1;
	FILE *f=fopen(argv[1],"rb");
	assert(f && fread(bank,1,sizeof bank,f)==sizeof bank);
	fclose(f);
	int rates[]={44100,48000,96000,192000};
	struct guitar_fx g;
	for (int r=0;r<4;r++) {
		int rate=rates[r],n=rate/200;
		for (int key=40;key<=84;key++) {
			guitar_setup(&g,G_NYLON,rate);
			pick_setup(&g.pick,bank,rate);
			g.boost=12; g.mix=1;
			int first=0,peak=0;
			for (int j=0;j<52;j++) {
				for (int i=0;i<n;i++) {
					double phase=2*M_PI*440*exp2((key-69)/12.)*(j*n+i)/rate;
					buf[i*2]=buf[i*2+1]=j<40?400*(sin(phase)+.4*sin(2*phase)+.2*sin(3*phase)):0;
				}
				int v=guitar_process(&g,buf,n,100,90);
				if (v>peak) peak=v;
				if (g.pick.note==key && !first) first=j+1;
				if (j==35 && g.pick.note!=key) {
					fprintf(stderr,"rate %d, key %d detected as %d\n",rate,key,g.pick.note);
					return 1;
				}
			}
			assert(first>0 && first<=10 && peak>200 && peak<=29164 && !g.pick.note);
		}
	}
	guitar_setup(&g,G_CLEAN,48000);
	g.boost=12;
	for (int i=0;i<1920;i++) buf[i]=400;
	int peak=guitar_process(&g,buf,960,100,100);
	assert(peak>1500 && peak<1600);
	g.boost=30;
	for (int i=0;i<1920;i++) buf[i]=32767;
	assert(guitar_process(&g,buf,960,100,150)<=29164 && g.limited);
	puts("45 notes at 4 sample rates, release, +12 dB boost and peak limiting passed");
}
