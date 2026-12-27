// Shared VoidEngine bridge. Each playback or render worker owns its stream.
#include "stretch.h"
#include "voidengine.h"
#include <cstring>

namespace {
// Keep one block ahead to ramp down before a peak. Measure across block
// boundaries, including the FIR history. A single peak recovers in 20 ms, but
// only up to a slower level, so steady loud bass keeps one gain.
struct Guard {
	static constexpr int block=256, radius=32, capacity=2*block+radius;
	double samples[(capacity+radius)*2]={}, taps[3][2*radius];
	double most=0; // how far a peak between samples can rise above the samples
	double gain=1,slow=1,limit=1,release,down,up;
	int channels,pending=0;
	bool primed=false,done=false;

	Guard(int ch,int rate) : release(1-std::exp(-block/(rate*.02))),
	    down(1-std::exp(-block/(rate*.2))),up(1-std::exp(-block/(rate*.6))),channels(ch) {
		for (int p=0;p<3;p++) {
			double sum=0;
			for (int k=0;k<2*radius;k++) {
				double t=(k-radius+1-(p+1)*.25)*ve::tau/2,a=t/radius;
				sum+=taps[p][k]=sin(t)/t*(.42+.5*cos(a)+.08*cos(2*a));
			}
			double all=0;
			for (double &w:taps[p]) { w/=sum; all+=std::abs(w); }
			most=std::max(most,all);
		}
	}

	double ceiling(int start) const {
		using namespace ve;
		const double *x=samples+start*channels;
		Pack loud=all(0);
		for (int i=0;i<(block+2*radius)*channels;i+=lanes) loud=ve::most(loud,size(load(x+i)));
		if (largest(loud)*most<.87) return 1;
		Pack top=all(0);
		// Four packs of neighbours at a time, each against every filter.
		for (int i=0;i<block*channels;i+=4*lanes) {
			const double *at=x+i;
			for (int k=0;k<4;k++) top=ve::most(top,size(load(at+radius*channels+k*lanes)));
			for (auto &filter:taps) {
				Pack a=all(0), b=a, c=a, d=a;
				for (int j=0;j<2*radius;j++) {
					const double *from=at+(j+1)*channels;
					Pack w=all(filter[j]);
					a+=w*load(from); b+=w*load(from+lanes); c+=w*load(from+2*lanes); d+=w*load(from+3*lanes);
				}
				top=ve::most(top,ve::most(ve::most(size(a),size(b)),ve::most(size(c),size(d))));
			}
		}
		double peak=largest(top);
		// Reserve a little extra margin for the varying gain and rounding.
		return peak>.88?.88/peak:1.;
	}

	int push(const double *in,int count,protected_sink sink,void *ctx) {
		if (done || !sink || count<0 || (!in && count)) return 0;
		done=!in;
		while (count || (done && pending)) {
			int take=std::min(count,capacity-pending);
			double *next=samples+(radius+pending)*channels;
			if (done) std::fill_n(next,(capacity-pending)*channels,0.);
			else {
				for (int j=0;j<take*channels;j++) {
					if (!std::isfinite(in[j])) return 0;
					next[j]=in[j];
				}
				pending+=take;
				count-=take;
				in+=take*channels;
				if (pending<capacity) break;
			}
			if (!primed) { limit=gain=ceiling(0); primed=true; }
			double ahead=ceiling(block);
			double need=std::min(limit,ahead);
			slow+=need<slow?down*(need-slow):up*(1-slow);
			double target=std::min(need,gain+(slow-gain)*release);
			double pcm[2*block];
			int n=std::min(pending,block);
			for (int j=0;j<n;j++) {
				double g=gain+(target-gain)*(j+1)/block;
				for (int c=0;c<channels;c++) pcm[j*channels+c]=samples[(radius+j)*channels+c]*g;
			}
			if (!sink(ctx,pcm,n)) return 0;
			limit=ahead;
			gain=target;
			pending-=n;
			std::memmove(samples,samples+n*channels,(radius+pending)*channels*sizeof(double));
		}
		return 1;
	}
};
}

struct stretch {
	ve::Stream engine;
	Guard guard;
	stretch(int ch,int rate,double speed,double pitch,bool voice)
	    : engine(ch,rate,speed,pitch,voice),guard(ch,rate) {}
};

stretch *stretch_open(int ch,int rate,double speed,double pitch,int formants)
{
	// Fine tuning extends V-Media beyond an octave. Project tempo matching
	// spans the ratio between the slowest and fastest project BPM.
	if (ch<1 || ch>2 || rate<8000 || rate>192000 ||
	    !(speed>=.1 && speed<=10 && pitch>=.46 && pitch<=2.13)) return nullptr;
	try { return new stretch(ch,rate,speed,pitch,formants); }
	catch (...) { return nullptr; }
}

int stretch_play(stretch *s,const float *data,int count,stretch_sink sink,void *ctx)
{
	try { return s && s->engine.feed(data,count,sink,ctx); }
	catch (...) { return 0; }
}

int stretch_finish(stretch *s,stretch_sink sink,void *ctx)
{
	try { return s && s->engine.finish(sink,ctx); }
	catch (...) { return 0; }
}

int stretch_output(stretch *s,const double *data,int count,protected_sink sink,void *ctx)
{
	return s && s->guard.push(data,count,sink,ctx);
}

int stretch_pending(const stretch *s) { return s?s->guard.pending:0; }
void stretch_close(stretch *s) { delete s; }
