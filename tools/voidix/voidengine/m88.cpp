// Frozen Signalsmith comparator for the m88 listening control.
// V-Music streams to the playback worker. Offline edits can collect blocks
// until their renderer is ready to consume them.
#include "m88.h"
#include <signalsmith-stretch.h>
#include <deque>
#include <cmath>

struct stretch {
	signalsmith::stretch::SignalsmithStretch<float> engine{42};
	int channels;
	double speed;
	long long input=0, output=0, skip=0, delivered=0;
	std::deque<std::vector<float>> blocks;
	std::vector<float> in[2],out[2],scratch;

	void process(const float *samples,int n) {
		for (int c=0;c<channels;c++) {
			in[c].resize(n);
			for (int i=0;i<n;i++) in[c][i]=samples?samples[i*channels+c]:0;
		}
		input+=n;
		int count=int(std::llround(input/speed)-output);
		output+=count;
		for (int c=0;c<channels;c++) out[c].resize(count);
		engine.process(in,n,out,count);
		int start=int(std::min<long long>(count,skip));
		skip-=start;
		if (start==count) return;
		if ((output-delivered)*channels>128LL*1024*1024) throw std::bad_alloc();
		auto &block=blocks.emplace_back();
		block.swap(scratch);
		block.resize((count-start)*channels);
		for (int i=start;i<count;i++) for (int c=0;c<channels;c++)
			block[(i-start)*channels+c]=out[c][i];
	}
};

static stretch *open_engine(int channels,int rate,double speed,double pitch,int formants,bool music)
{
	if (channels<1 || channels>2 || rate<8000 || rate>192000 || !(speed>=0.1 && speed<=10)) return nullptr;
	stretch *s=nullptr;
	try {
		s=new stretch;
		s->channels=channels;
		s->speed=speed;
		if (music && pitch!=1) {
			// Follow moving harmonics more closely than the 120/30 ms preset.
			int window=formants?90:80;
			int hop=formants?20:16;
			s->engine.configure(channels,rate*window/1000,rate*hop/1000);
		} else s->engine.presetDefault(channels,rate);
		s->engine.setTransposeFactor(pitch);
		s->engine.setFormantFactor(1,formants);
		s->skip=std::llround(s->engine.inputLatency()/speed)+s->engine.outputLatency();
		return s;
	} catch (...) { delete s; return nullptr; }
}

stretch *stretch_open(int channels,int rate,double speed,double pitch,int formants)
{
	return open_engine(channels,rate,speed,pitch,formants,false);
}

stretch *stretch_player(int channels,int rate,double speed,double pitch,int formants)
{
	return open_engine(channels,rate,speed,pitch,formants,true);
}

static int deliver(stretch *s,long long limit,int (*sink)(void *,float *,int),void *context)
{
	while (!s->blocks.empty() && s->delivered<limit) {
		auto &block=s->blocks.front();
		int count=int(std::min<long long>(limit-s->delivered,block.size()/s->channels));
		for (int i=0;i<count;i+=1024)
			if (!sink(context,block.data()+i*s->channels,std::min(count-i,1024))) return 0;
		s->delivered+=count;
		s->scratch.swap(block);
		s->blocks.pop_front();
	}
	return 1;
}

int stretch_play(stretch *s,const float *samples,int frames,int (*sink)(void *,float *,int),void *context)
{
	return stretch_feed(s,samples,frames) && deliver(s,s->output,sink,context);
}

int stretch_feed(stretch *s,const float *samples,int n)
{
	try { s->process(samples,n); return 1; }
	catch (...) { return 0; }
}

int stretch_finish(stretch *s,int (*sink)(void *,float *,int),void *context)
{
	const long long expected=s->output;
	int pad=s->engine.inputLatency()+int(std::ceil(s->engine.outputLatency()*s->speed))+4;
	while (pad>0) {
		int n=std::min(pad,1024);
		if (!stretch_feed(s,nullptr,n)) return 0;
		pad-=n;
	}
	return deliver(s,expected,sink,context) && s->delivered==expected;
}

void stretch_close(stretch *s) { delete s; }
