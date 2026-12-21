/* Synthetic stereo test for the same render path used by playback and export. */
#include "mediafx.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static int32_t tone[96000][2],pcm[192000][2];
static int band_source(void *unused,wave_sink sink,void *out)
{
	(void)unused;
	for (int i=0;i<96000;i+=1000)
		if (!sink(out,(unsigned char *)&tone[i],1000)) return 0;
	return 1;
}

static int tone_source(void *unused,wave_sink sink,void *out)
{
	for (int i=0;i<96000;i++) {
		tone[i][0]=200000000*sin(2*M_PI*440*i/48000);
		tone[i][1]=-tone[i][0];
	}
	return band_source(unused,sink,out);
}

static void check(struct render r,int speed,int pitch,int tape,int expected)
{
	r.fx.v[SPEED]=speed; r.fx.v[PITCH]=pitch; r.fx.v[TAPE]=tape;
	assert(save_mix(&r,"mix.wav")==1);
	struct source mix;
	assert(wav_read(&mix,"mix.wav"));
	assert(mix.frames==9600000/speed && mix.stride==8);
	assert(pread(mix.fd,pcm,mix.frames*8,mix.offset)==mix.frames*8);
	int crosses=0;
	double residual=0,energy=0;
	for (int i=4800;i<mix.frames-4800;i++) {
		crosses+=pcm[i-1][0]<0 && pcm[i][0]>=0;
		if (r.quality) {
			residual+=pow((double)pcm[i][0]+pcm[i][1],2);
			energy+=pow((double)pcm[i][0],2);
		} else if (!r.fx.v[WET]) assert(llabs((long long)pcm[i][0]+pcm[i][1])<256);
	}
	if (r.quality && !r.fx.v[WET]) assert(residual<energy*1e-6);
	double hz=48000.*crosses/(mix.frames-9600);
	fprintf(stderr,"%d%% %+d st tape %d: %g Hz\n",speed,pitch,tape,hz);
	assert(fabs(hz-expected)<5);
	close(mix.fd);
	assert(!unlink("mix.wav"));
}

static void levels(struct render r)
{
	r.fx.v[PAN]=100;
	r.fx.v[GAIN]=-6;
	r.fx.v[FADE_IN]=500;
	r.fx.v[FADE_OUT]=500;
	assert(save_mix(&r,"levels.wav")==1);
	struct source mix;
	assert(wav_read(&mix,"levels.wav"));
	assert(pread(mix.fd,pcm,96000*8,mix.offset)==96000*8);
	for (int i=0;i<96000;i++) {
		double fade=fmin(1.,fmin(i,95999-i)/24000.);
		assert(!pcm[i][0]);
		assert(fabs(pcm[i][1]-tone[i][1]*pow(10.,-6./20)*fade)<1);
	}
	close(mix.fd);
	assert(!unlink("levels.wav"));
}

static void graphic_eq(struct render r)
{
	r.input=band_source;
	r.fx.v[ADVANCED]=1;
	for (int band=0;band<EQ_BANDS;band++) {
		int hz=eq_hz[band], gain=band%2?6:-6;
		for (int i=0;i<96000;i++) {
			tone[i][0]=200000000*sin(2*M_PI*hz*i/48000);
			tone[i][1]=0;
		}
		r.fx.v[EQ_FIRST+band]=gain;
		assert(save_mix(&r,"equalized.wav")==1);
		struct source result;
		assert(wav_read(&result,"equalized.wav"));
		assert(pread(result.fd,pcm,96000*8,result.offset)==96000*8);
		double energy=0;
		for (int i=48000;i<96000;i++) {
			assert(!pcm[i][1]);
			energy+=pow(pcm[i][0]/200000000.,2);
		}
		assert(fabs(10*log10(energy/24000)-gain)<0.01);
		r.fx.v[EQ_FIRST+band]=0;
		close(result.fd);
		assert(!unlink("equalized.wav"));
	}
}

static void routing(struct render r)
{
	struct source mix;
	r.fx.v[ECHO]=60;
	r.fx.v[FADE_OUT]=500;
	r.fx.tail=1;
	assert(save_mix(&r,"tail.wav")==1 && wav_read(&mix,"tail.wav"));
	assert(mix.frames==192000);
	assert(pread(mix.fd,pcm,192000*8,mix.offset)==192000*8);
	assert(pcm[96017][0]!=0);
	close(mix.fd);
	assert(!unlink("tail.wav"));
	/* Put the fade after the echo to silence the tail. */
	r.fx.order[2]=3;
	r.fx.order[3]=1;
	assert(save_mix(&r,"last.wav")==1 && wav_read(&mix,"last.wav"));
	assert(pread(mix.fd,pcm,192000*8,mix.offset)==192000*8);
	assert(!pcm[96017][0]);
	close(mix.fd);
	assert(!unlink("last.wav"));
}

int main(void)
{
	char dir[]="/tmp/mediafx.XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir));
	struct source s={.rate=48000,.stride=8,.bits=32,.channels=2};
	assert(write_wave(&s,96000,"tone.wav",tone_source,NULL)==1);
	assert(wav_read(&s,"tone.wav"));
	struct cut cut={.length=96000,.n=1,.parts={{0,96000}}};
	struct render r={&s,&cut,0,96000,DEFAULT_FX,NULL,NULL,NULL};
	levels(r);
	routing(r);
	check(r,200,0,0,440);
	check(r,50,0,0,440);
	check(r,100,12,0,880);
	check(r,100,-12,0,220);
	check(r,200,0,1,880);
	r.quality=1;
	check(r,75,-3,0,370);
	check(r,50,0,0,440);
	check(r,200,0,0,440);
	check(r,100,12,0,880);
	check(r,100,-12,0,220);
	r.formants=1;
	check(r,75,-3,0,370);
	r.fx.v[RATIO]=4; r.fx.v[THRESHOLD]=-30; r.fx.v[GAIN]=-6; r.fx.v[MID]=3; r.fx.v[WET]=25; r.fx.v[ECHO]=10;
	check(r,100,0,0,440);
	r.fx=DEFAULT_FX;
	graphic_eq(r);
	close(s.fd);
	assert(!unlink("tone.wav") && !chdir("/") && !rmdir(dir));
}
