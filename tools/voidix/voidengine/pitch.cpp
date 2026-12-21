#include "pitch.h"
#include "meter.h"
#include "voidengine.h"

namespace ve {
// Locate sharp attacks with a short high-frequency energy detector. Keep the
// original samples around an attack together, including the quieter channel.
static vector<int> attacks(const Audio &x, int channels, int rate, bool rapid=false)
{
	vector<int> marks;
	int block=rate/500, n=x.size()/channels;
	double mean=0;
	for (int i=0;i<n;i+=block) {
		double energy=0, peak=0;
		int at=i;
		for (int j=i;j<std::min(i+block,n);j++) {
			double power=0;
			for (int c=0;c<channels;c++) {
				int k=j*channels+c;
				double d=x[k]-(j?x[k-channels]:0);
				power+=d*d;
			}
			if (power>peak) { peak=power; at=j; }
			energy+=power;
		}
		if (energy>(rapid?8:12)*mean+block*1e-6 && (marks.empty() || at-marks.back()>rate/(rapid?90:30)))
			marks.push_back(at);
		mean+=.25*(energy-mean);
	}
	return marks;
}

static Audio waveform(const Audio &x, int channels, int rate, double scale, int length)
{
	int n=x.size()/channels, hop=rate/80, range=rate/100;
	Audio out((length+2*hop)*channels);
	Audio padded=x;
	padded.resize((n+2*hop)*channels);
	auto marks=attacks(x,channels,rate);
	int prev=0;
	std::copy_n(padded.begin(),2*hop*channels,out.begin());
	for (int start=hop;start<length;start+=hop) {
		int target=lround((start+hop)/scale)-hop;
		int lo=std::max(0,target-range), hi=std::min(n-1,target+range);
		int best=std::clamp(target,0,n-1);
		double score=-2;
		// Coarse stereo search followed by sample-accurate refinement.
		// Normalise jointly, so a very quiet side cannot steer the join.
		auto search=[&](int a,int b,int step,int stride) {
			for (int pos=a;pos<=b;pos+=step) {
				double ab=0, power=0;
				for (int j=0;j<hop;j+=stride) for (int c=0;c<channels;c++) {
					double v=padded[(prev+hop+j)*channels+c], w=padded[(pos+j)*channels+c];
					ab+=v*w;
					power+=v*v+w*w;
				}
				double distance=double(pos-target)/range;
				double match=2*ab/(power+1e-20)-.025*distance*distance;
				if (match>score) { best=pos; score=match; }
			}
		};
		int step=std::max(2,rate/12000);
		search(lo,hi,step,step);
		score=-2;
		search(std::max(lo,best-step),std::min(hi,best+step),1,1);

		// Both overlapping grains must place a shared attack at the same
		// sample. Anchor to the absolute clock, never to accumulated offsets.
		auto mark=std::lower_bound(marks.begin(),marks.end(),start/scale);
		if (mark!=marks.end() && *mark*scale<start+2*hop) {
			best=std::clamp(start+*mark-int(lround(*mark*scale)),0,n-1);
		} else if (scale>1) {
			// During expansion a neighbouring grain can pick up a second
			// copy of the same attack. Keep its source interval between hits.
			int lower=mark==marks.begin()?0:*(mark-1)+1;
			int upper=mark==marks.end()?n-1:*mark-2*hop;
			if (lower<=upper) best=std::clamp(best,lower,upper);
		}
		for (int j=0;j<2*hop;j++) {
			double w=j<hop?.5-.5*cos(tau*j/(2*hop)):1;
			for (int c=0;c<channels;c++) {
				float &v=out[(start+j)*channels+c];
				v+=w*(padded[(best+j)*channels+c]-v);
			}
		}
		prev=best;
	}
	out.resize(length*channels);
	return out;
}

struct Collector {
	Audio data;
	int channels;
	static int append(void *ctx,float *block,int frames) {
		auto self=static_cast<Collector *>(ctx);
		self->data.insert(self->data.end(),block,block+frames*self->channels);
		return 1;
	}
};

Audio renderRaw(const Audio &input, int channels, int rate, double pitch, double speed,
                Method method, bool keepFormants)
{
	if (channels<1 || channels>2 || rate<8000 || rate>192000 || input.size()%channels ||
	    input.size()>size_t(15*rate*channels) || !(pitch>=.5 && pitch<=2 && speed>=.5 && speed<=2))
		throw std::invalid_argument("Invalid format, ratio or excerpt over 15 seconds");
	if (input.empty() || (pitch==1 && speed==1)) return input;
	int n=input.size()/channels, frames=lround(n/speed);
	if (method==Method::spectral) {
		Stream engine(channels,rate,speed,pitch,keepFormants);
		Collector output{{},channels};
		output.data.reserve(frames*channels);
		if (!engine.feed(input.data(),n,Collector::append,&output) ||
		    !engine.finish(Collector::append,&output) || output.data.size()!=size_t(frames*channels))
			throw std::runtime_error("VoidEngine stream failed");
		return std::move(output.data);
	}
	double scale=pitch/speed;
	int length=std::max(1L,lround(n*scale));
	Audio middle=scale==1?input:waveform(input,channels,rate,scale,length);
	if (pitch==1) return middle;
	Resampler sinc(pitch);
	Audio out(frames*channels);
	for (int i=0;i<frames;i++) sinc.sample(middle,length,i,channels,&out[i*channels]);
	return out;
}

// The whole excerpt is available offline. Use a single linked gain and
// leave 0.05 dB beyond the target for rounding on the measured output.
double protect(Audio &x, int channels)
{
	double attenuation=std::max(0.,peak4(x,channels)+1.05);
	if (attenuation>0) {
		double gain=pow(10.,-attenuation/20);
		for (float &v:x) v*=gain;
	}
	return attenuation;
}

Audio render(const Audio &input, int channels, int rate, double pitch, double speed,
                Method method, bool keepFormants)
{
	auto out=renderRaw(input,channels,rate,pitch,speed,method,keepFormants);
	if (method==Method::spectral && (pitch!=1 || speed!=1)) protect(out,channels);
	return out;
}
}
