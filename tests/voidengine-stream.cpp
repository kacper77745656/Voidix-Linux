// Exercise the C bridge used by both applications, including the final PCM guard.
#include "stretch.h"
#include "../tools/voidix/voidengine/meter.h"
#include <cassert>
#include <cstdio>
#include <ctime>

using ve::Audio;
struct Capture {
	Audio pcm;
	int channels;
	static int collect(void *ctx,float *x,int frames) {
		auto &out=*static_cast<Capture *>(ctx);
		assert(frames>0 && frames<=1024);
		out.pcm.insert(out.pcm.end(),x,x+frames*out.channels);
		return 1;
	}
	static int output(void *ctx,const double *x,int frames) {
		auto &out=*static_cast<Capture *>(ctx);
		out.pcm.insert(out.pcm.end(),x,x+frames*out.channels);
		return 1;
	}
};

static Audio render(const Audio &input,int rate,int ch,double speed,double pitch,int chunk)
{
	auto s=stretch_open(ch,rate,speed,pitch,1);
	assert(s);
	Capture out{{},ch};
	int n=input.size()/ch;
	for (int i=0;i<n;i+=chunk)
		assert(stretch_play(s,&input[i*ch],std::min(chunk,n-i),Capture::collect,&out));
	if (n>rate*3) assert(!out.pcm.empty());
	assert(stretch_finish(s,Capture::collect,&out));
	assert(!stretch_finish(s,Capture::collect,&out));
	assert(out.pcm.size()==size_t(ch*llround(n/speed)));
	stretch_close(s);
	return out.pcm;
}

static void protection(int ch,int n)
{
	auto s=stretch_open(ch,48000,1,1,0);
	assert(s);
	Capture out{{},ch};
	std::vector<double> samples(n*ch);
	for (int i=0;i<n;i++) {
		// Peaks between samples, on both sides of block boundaries and at EOF.
		double x=(i/256%3==1 || i==n-1?4:.2)*sin((i+.5)*1.5707963267948966);
		samples[i*ch]=x;
		if (ch==2) samples[i*ch+1]=-x*.5;
	}
	for (int i=0;i<n;) {
		int take=std::min(137,n-i);
		assert(stretch_output(s,&samples[i*ch],take,Capture::output,&out));
		i+=take;
		assert(out.pcm.size()/ch+stretch_pending(s)==size_t(i));
	}
	assert(stretch_output(s,nullptr,0,Capture::output,&out));
	assert(!stretch_pending(s) && out.pcm.size()==samples.size());
	assert(!stretch_output(s,nullptr,0,Capture::output,&out));
	assert(ve::peak4(out.pcm,ch)<=-1 && ve::peak4(out.pcm,ch)>-4);
	if (ch==2) for (int i=0;i<n;i++) assert(out.pcm[2*i+1]==-.5*out.pcm[2*i]);
	stretch_close(s);
}

int main()
{
	assert(!stretch_open(3,48000,1,1,0));
	for (int ch:{1,2}) for (int n:{1,255,256,543,544,545,17013}) protection(ch,n);
	Audio x(8000*16+73);
	for (size_t i=0;i<x.size();i++) x[i]=.2*sin(i*.18)+(i%1523==0?.4:0.);
	assert(render(x,8000,1,1,1,31)==x);
	for (double speed:{.75,1.5}) {
		auto a=render(x,8000,1,speed,.84,1024);
		auto b=render(x,8000,1,speed,.84,137);
		for (size_t i=0;i<a.size();i++) assert(std::abs(a[i]-b[i])<1e-6);
	}
	auto s=stretch_open(1,8000,1,1.2,0);
	assert(s && !stretch_play(s,x.data(),x.size(),[](void *,float *,int){return 0;},nullptr));
	assert(!stretch_finish(s,Capture::collect,nullptr));
	stretch_close(s);
	Audio stereo(48000*2*3);
	for (size_t i=0;i<stereo.size();i+=2) {
		stereo[i]=.2*sin(i*.024);
		stereo[i+1]=-stereo[i];
	}
	clock_t start=clock();
	auto result=render(stereo,48000,2,1,exp2(3./12),1024);
	for (size_t i=0;i<result.size();i+=2) assert(std::abs(result[i]+result[i+1])<1e-5);
	printf("VoidEngine stream passed. 48 kHz stereo +3 with formants, %.3f CPU seconds per second\n",
	       (clock()-start)/(3.*CLOCKS_PER_SEC));
}
