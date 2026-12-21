// Stateful VoidEngine spectral pitch and tempo processing. All clocks
// are absolute frame numbers. Only the live window of each clock is kept.
#pragma once
#include "void_formants.h"
#include <cstdint>
#include <deque>
#include <memory>
#include <algorithm>
#include <cmath>
#include <complex>
#include <stdexcept>
#include <signalsmith-linear/fft.h>

namespace ve {
using std::vector;
constexpr double tau = 6.283185307179586;
using Complex=std::complex<double>;

static int windowSize(int rate, double seconds)
{
	int size=1;
	while (size<rate*seconds) size*=2;
	return size;
}

using Time=int64_t;
using Sink=int (*)(void *,float *,int);

template<class T> struct Ring {
	vector<T> data;
	size_t mask;
	explicit Ring(size_t count) {
		size_t size=1;
		while (size<count) size*=2;
		data.resize(size);
		mask=size-1;
	}
	T &operator[](Time i) { return data[i&mask]; }
	T operator[](Time i) const { return data[i&mask]; }
};

struct Samples : Ring<float> {
	Time end=0; // exclusive, in frames
	using Ring::Ring;
};

// Fixed source-clock blocks make onset decisions independent of the decoder.
struct Detector {
	Time cursor=0, last=-1;
	double mean=0;
	vector<Time> marks;
	Detector() { marks.reserve(256); }

	void scan(const Samples &x,int channels,int rate,bool rapid,bool finish) {
		int block=rate/500;
		Time n=x.end;
		while (cursor+block<=n || (finish && cursor<n)) {
			Time i=cursor;
			double energy=0, peak=0;
			Time at=i;
			for (Time j=i;j<std::min(i+block,n);j++) {
				double power=0;
				for (int c=0;c<channels;c++) {
					Time k=j*channels+c;
					double d=x[k]-(j?x[k-channels]:0);
					power+=d*d;
				}
				if (power>peak) { peak=power; at=j; }
				energy+=power;
			}
			if (energy>(rapid?8:12)*mean+block*1e-6 && (last<0 || at-last>rate/(rapid?90:30))) {
				marks.push_back(at);
				last=at;
			}
			mean+=.25*(energy-mean);
			cursor+=block;
		}
	}
};

struct Window {
	int channels, size, bins, hop;
	signalsmith::linear::RealFFT<double> fft;
	vector<double> window, block, power;
	vector<Complex> spectrum;

	Window(int ch,int n,int step) : channels(ch),size(n),bins(n/2),hop(step),fft(n),
	    window(n),block(n),power(bins),spectrum(ch*bins) {
		for (int i=0;i<n;i++) window[i]=.5-.5*cos(tau*i/n);
	}

	enum Mix { plain, predict, join, residual };
	void analyse(const Samples &x,Time center,vector<Complex> &dest,vector<double> &energy,
	             Mix mix=plain,const Samples *other=nullptr) {
		std::fill(energy.begin(),energy.end(),0.);
		for (int c=0;c<channels;c++) {
			for (int j=0;j<size;j++) {
				Time t=center+j-bins;
				float value=0;
				if (t>=0 && t<x.end) {
					Time i=t*channels+c;
					value=x[i];
					if (mix==predict) value+=.75*(double(value)-(*other)[i]);
					if (mix==join) value+=(*other)[i];
					if (mix==residual) value-=(*other)[i];
				}
				block[j]=window[j]*value;
			}
			auto s=&dest[c*bins];
			fft.fft(block.data(),s);
			for (int k=0;k<bins;k++) energy[k]+=std::norm(s[k]);
		}
	}
};

// Use short windows to isolate new energy at an onset. Subtract exactly
// the component we move so a second copy cannot survive in the sustain.
struct Split : Window {
	Detector detector;
	vector<double> background;
	Time previous=-1;

	Split(int ch,int n) : Window(ch,n,n/8),background(bins) {}

	void run(const Samples &original,Samples &bed,Samples &hits,int rate,double scale,bool finish) {
		detector.scan(original,channels,rate,true,finish);
		auto &marks=detector.marks;
		Time n=original.end;
		// A hit reads up to 2.5 windows ahead and subtracts up to one
		// window behind. Wait for adjacent marks before splitting it.
		// The last sample affected by a hit can still share a fade with
		// a second hit five windows away. Wait for both decisions.
		Time limit=finish?n:detector.cursor-11*bins;
		Time future=llround(n*scale)+3*size;
		while (hits.end<future) {
			for (int c=0;c<channels;c++) hits[hits.end*channels+c]=0;
			hits.end++;
		}
		size_t i=0;
		while (i<marks.size() && marks[i]<limit) {
			Time mark=marks[i],target=llround(mark*scale);
			std::fill(background.begin(),background.end(),0.);
			for (int j=0;j<4;j++) {
				analyse(original,mark-bins-j*hop,spectrum,power);
				for (int k=0;k<bins;k++) background[k]+=.25*power[k];
			}
			for (int offset=-bins+hop;offset<2*size;offset+=hop) {
				analyse(original,mark+offset,spectrum,power);
				double fade=offset<=bins?1:.5+.5*cos(tau*(offset-bins)/(3*size));
				for (int k=0;k<bins;k++) {
					double mask=fade*std::max(0.,1-1.5*background[k]/(power[k]+1e-20));
					for (int c=0;c<channels;c++) spectrum[c*bins+k]*=mask;
				}
				for (int c=0;c<channels;c++) {
					fft.ifft(&spectrum[c*bins],block.data());
					for (int j=0;j<size;j++) {
						Time dt=offset+j-bins, t=mark+dt, dest=target+dt;
						if (t<0 || t>=n) continue;
						// Crossfade adjacent extractions on the source clock.
						// Eight overlapping Hann pairs sum to three.
						double share=1;
						if (previous>=0 && dt<0) share=std::clamp((2*t-previous-mark)/double(bins)+.5,0.,1.);
						if (i+1<marks.size() && dt>0) share=std::clamp((mark+marks[i+1]-2*t)/double(bins)+.5,0.,1.);
						double v=share*block[j]*window[j]/(3*size);
						bed[t*channels+c]-=v;
						if (dest>=0) hits[dest*channels+c]+=v;
					}
				}
			}
			previous=marks[i++];
		}
		marks.erase(marks.begin(),marks.begin()+i);
		bed.end=finish?n:std::max<Time>(0,limit-size);
	}
};

// Incremental overlap-add. Samples before the next window start are final.
struct Synthesis : Window {
	Time y=0;
	Ring<double> sum,weight;
	Samples out;

	Synthesis(int ch,int n,int step,int capacity) : Window(ch,n,step),
	    sum(n*ch),weight(n),out(capacity*ch) {}

	void add(int c) {
		for (int j=0;j<size;j++) {
			Time t=y+j-bins;
			if (t<0) continue;
			sum[t*channels+c]+=block[j]*window[j]/size;
			if (!c) weight[t]+=window[j]*window[j];
		}
	}

	void advance(Time length) {
		y+=hop;
		while (out.end<y-bins && out.end<length) {
			Time t=out.end++;
			for (int c=0;c<channels;c++) {
				Time i=t*channels+c;
				out[i]=sum[i]/weight[t];
				sum[i]=0;
			}
			weight[t]=0;
		}
	}
};

struct Spectral : Synthesis {
	int rate,low;
	Time last=0;
	double scale,stability=0;
	Detector detector;
	vector<double> energy,longer,past;
	vector<Complex> current,previous,shifted,rotation,next,bass;
	vector<int> peaks;
	Ring<double> stabilityByHop;

	Spectral(int ch,int r,double ratio,int n,int step,int capacity)
	    : Synthesis(ch,n,step,capacity),rate(r),low(std::min(bins,int(850.*n/r))),
	      scale(ratio),energy(bins),longer(n),past(low),current(ch*bins),previous(ch*bins),
	      shifted(bins),rotation(bins,1.),next(bins),bass(ch*bins),stabilityByHop(capacity/step+2) {
		peaks.reserve(bins);
		std::fill(window.begin(),window.end(),0.);
		for (int j=0;j<size;j++) {
			double f=(j-bins)/(size*.46);
			if (std::abs(f)<.5) window[j]=.5+.5*cos(tau*f);
		}
		// Both centred windows share the FFT grid and phase history.
		// Match their overlap with the short synthesis window at unity.
		double norm=0, overlap=0;
		for (int j=0;j<size;j++) {
			longer[j]=.5-.5*cos(tau*j/size);
			norm+=window[j]*window[j];
			overlap+=window[j]*longer[j];
		}
		for (double &v:longer) v*=norm/overlap;
	}

	void run(const Samples &x,Time length,bool finish) {
		detector.scan(x,channels,rate,false,finish);
		auto &marks=detector.marks;
		Time n=x.end;
		// During drain, retire a fraction of a window at a time so the
		// device keeps receiving audio while later stages finish.
		Time limit=finish?std::min(length,out.end+size/4):length;
		while (out.end<limit) {
			Time center=llround(y/scale);
			if (!finish && center+bins>detector.cursor) break;
			int delta=int(center-last);
			std::fill(energy.begin(),energy.end(),0.);
			for (int c=0;c<channels;c++) {
				for (int j=0;j<size;j++) {
					Time t=center+j-bins;
					double x0=t>=0 && t<n?x[t*channels+c]:0;
					block[j]=longer[j]*x0;
				}
				fft.fft(block.data(),&bass[c*bins]);
			}
			// Compare low-band magnitudes to a 40 ms moving average. Smooth
			// the blend over 20 ms so changing notes regain time resolution.
			double diff=0, level=0;
			for (int k=1;k<low;k++) {
				double p=0;
				for (int c=0;c<channels;c++) p+=std::norm(bass[c*bins+k]);
				double amp=sqrt(p);
				diff+=(amp-past[k])*(amp-past[k]);
				level+=p;
				past[k]+=std::min(1.,delta/(rate*.04))*(amp-past[k]);
			}
			double stable=std::clamp((.18-sqrt(diff/(level+1e-20)))/.12,0.,1.);
			stability+=std::min(1.,delta/(rate*.02))*(stable-stability);
			stabilityByHop[y/hop]=stability;
			for (int c=0;c<channels;c++) {
				for (int j=0;j<size;j++) {
					Time t=center+j-bins;
					block[j]=(t>=0 && t<n)?window[j]*x[t*channels+c]:0;
				}
				auto spectrum=&current[c*bins];
				fft.fft(block.data(),spectrum);
				// The imaginary half of bin zero is Nyquist, outside the bass band.
				spectrum[0].real(spectrum[0].real()+stability*(bass[c*bins].real()-spectrum[0].real()));
				for (int k=1;k<bins;k++) {
					double hz=double(k)*rate/size;
					double w=std::clamp((850.-hz)/180.,0.,1.);
					if (!w) break;
					spectrum[k]+=stability*w*(bass[c*bins+k]-spectrum[k]);
				}
				for (int k=1;k<bins;k++) energy[k]+=std::norm(spectrum[k]);
			}
			peaks.clear();
			for (int k=1;k<bins-1;k++)
				if (energy[k]>1e-16 && energy[k]>=energy[k-1] && energy[k]>energy[k+1])
					peaks.push_back(k);
			if (peaks.empty()) peaks.push_back(1);
			int first=1;
			for (size_t i=0;i<peaks.size();i++) {
				int k=peaks[i], end=i+1<peaks.size()?(k+peaks[i+1])/2+1:bins;
				Complex cross=0;
				double before=0;
				for (int c=0;c<channels;c++) {
					int index=c*bins+k;
					cross+=current[index]*std::conj(previous[index]);
					before+=std::norm(previous[index]);
				}
				Complex shift=1;
				if (delta && std::norm(rotation[k])>.5 && before>energy[k]*.04 && std::abs(cross)>1e-16) {
					double omega=tau*k/size;
					omega+=std::remainder(std::arg(cross)-omega*delta,tau)/delta;
					shift=rotation[k]*std::polar(1.,omega*(hop-delta));
				}
				std::fill(next.begin()+first,next.begin()+end,shift);
				// Two low voices can briefly share a peak at a crossing. The
				// squared determinant of their normalized L/R vectors vanishes
				// for a single pan position. Retain some independent phase
				// history only where the stereo directions differ.
				if (channels==2 && delta && std::norm(rotation[k])>.5) {
					for (int b=first;b<std::min(end,low);b++) {
						if (b==k) continue;
						Complex det=current[b]*current[bins+k]-current[k]*current[bins+b];
						double separation=std::norm(det)/(energy[b]*energy[k]+1e-20);
						double keep=.75*std::clamp(separation*8.,0.,1.);
						Complex prior=rotation[b]*std::conj(rotation[k]);
						Complex blend=keep*prior+(1-keep);
						if (std::norm(blend)>1e-12) next[b]*=blend/std::abs(blend);
					}
				}
				first=end;
			}
			// A sharp attack is spread across many bins with a common group
			// delay. Reposition just those bins together on the output clock.
			// Leave narrow harmonics on the phase trajectory above.
			auto mark=std::lower_bound(marks.begin(),marks.end(),center-bins);
			int delay=0;
			if (mark!=marks.end() && *mark<center+bins) {
				delay=int(llround(*mark*scale)-y-(*mark-center));
				Complex slope=std::polar(1.,-tau*(*mark-center+bins)/size);
				// The FFT shifts circularly. Discard coherent hits that belong
				// entirely outside this synthesis window instead of wrapping.
				bool inside=std::abs(llround(*mark*scale)-y)<bins;
				Complex step=std::polar(1.,-tau*delay/size), turn=inside?1.:0.;
				for (int k=1;k<bins;k++) {
					turn*=step;
					int left=std::max(1,k-5), right=std::min(bins-1,k+5);
					double power=0, aligned=0;
					for (int b=left;b<right;b++) {
						power+=energy[b]+energy[b+1];
						for (int c=0;c<channels;c++) {
							int j=c*bins+b;
							aligned+=2*std::real(current[j]*slope*std::conj(current[j+1]));
						}
					}
					if (aligned>.87*power && power>1e-20) next[k]=turn;
				}
			}
			for (int c=0;c<channels;c++) {
				// RealFFT packs DC and Nyquist together in the first bin.
				shifted[0]=current[c*bins];
				if (delay%2) shifted[0]=std::conj(shifted[0]);
				for (int k=1;k<bins;k++) shifted[k]=current[c*bins+k]*next[k];
				fft.ifft(shifted.data(),block.data());
				add(c);
			}
			advance(length);
			last=center;
			current.swap(previous);
			rotation.swap(next);
		}
		auto first=std::lower_bound(marks.begin(),marks.end(),last-bins);
		marks.erase(marks.begin(),first);
	}
};

struct Refinement { double magnitude, bass, treble; };

// One stereo-linked magnitude projection. The original spectrum is sampled
// on the same time map as synthesis, but at an independent resolution.
struct Projection : Synthesis {
	Refinement strength;
	vector<double> target,direction;
	vector<Complex> source;

	Projection(int ch,int rate,int n,int capacity,Refinement s)
	    : Synthesis(ch,n,n/4,capacity),strength(s),target(bins),source(bins*ch) {
		// Use the same crossover in Hz as the two analysis windows. A
		// stronger early projection helps separate overlapping fundamentals.
		if (channels==2 && (strength.bass || strength.treble)) {
			direction.resize(bins);
			for (int k=1;k<bins;k++) {
				double bass=std::clamp((850.-double(k)*rate/size)/180.,0.,1.);
				direction[k]=strength.treble+bass*(strength.bass-strength.treble);
			}
		}
	}

	void run(const Samples &in,const Samples &signal,const Spectral &phase,
	         Mix mix,const Samples *other,Time length,bool finish) {
		while (out.end<length) {
			Time center=llround(y/phase.scale);
			if (y+bins>signal.end && !(finish && signal.end==length)) break;
			if (!finish && center+bins>in.end) break;
			analyse(in,center,source,target);
			analyse(signal,y,spectrum,power,mix,other);
			// Do not force the original interference pattern onto transposed
			// stationary partials. Their relative phase must be free to drift.
			double steady=phase.stabilityByHop[y/phase.hop];
			for (int k=0;k<bins;k++) {
				double gain=std::clamp(sqrt((target[k]+1e-16)/(power[k]+1e-16)),.6,1.5);
				gain=1+strength.magnitude*(1-steady)*(gain-1);
				for (int c=0;c<channels;c++) spectrum[c*bins+k]*=gain;
				// Nudge the stereo vector toward its projection on the input
				// direction. The orthogonal component shrinks by (1-adjust),
				// so compensate its lost power without changing the joint gain.
				// Bin zero packs two unrelated real frequencies.
				if (k && !direction.empty() && power[k]>1e-12 && target[k]>1e-12) {
					Complex dot=spectrum[k]*std::conj(source[k])+spectrum[k+bins]*std::conj(source[k+bins]);
					double adjust=direction[k]*(1-steady);
					double similarity=std::clamp(std::norm(dot)/(target[k]*power[k]*gain*gain),0.,1.);
					double compensation=1/sqrt(1-adjust*(2-adjust)*(1-similarity));
					for (int c=0;c<2;c++) {
						int j=c*bins+k;
						spectrum[j]+=adjust*(source[j]*dot/target[k]-spectrum[j]);
						spectrum[j]*=compensation;
					}
				}
			}
			for (int c=0;c<channels;c++) {
				fft.ifft(&spectrum[c*bins],block.data());
				add(c);
			}
			advance(length);
		}
	}
};

// Only the sustained residual receives formant correction. Accumulate
// just the difference so a zero gain change is a bit-exact bypass.
struct Envelope : Window {
	Formants voice;
	Ring<float> delta;
	Time y=0,ready=0;

	Envelope(int ch,int r,int n,double pitch) : Window(ch,n,n/8),voice(r,n,pitch),delta(n*ch) {}

	void run(const Samples &bed,Samples &out,const Samples &hits,const Spectral &phase,Time length,bool finish) {
		while (ready<length) {
			Time center=llround(y/phase.scale);
			if (y+bins>out.end && !(finish && out.end==length)) break;
			if (!finish && center+bins>bed.end) break;
			analyse(bed,center,spectrum,power);
			if (voice.update(power,hop/(phase.scale*phase.rate))) {
				analyse(out,y,spectrum,power,residual,&hits);
				for (int k=0;k<bins;k++) {
					double diff=voice.gain(k)-1;
					for (int c=0;c<channels;c++) spectrum[c*bins+k]*=diff;
				}
				for (int c=0;c<channels;c++) {
					fft.ifft(&spectrum[c*bins],block.data());
					for (int j=0;j<size;j++) {
						Time t=y+j-bins;
						if (t>=0) delta[t*channels+c]+=block[j]*window[j]/(3*size);
					}
				}
			}
			y+=hop;
			while (ready<y-bins && ready<length) {
				for (int c=0;c<channels;c++) {
					Time i=ready*channels+c;
					out[i]+=delta[i];
					delta[i]=0;
				}
				ready++;
			}
		}
	}
};

// Symmetric Blackman-Harris sinc, with one fractional clock for both channels.
struct Resampler {
	static constexpr int phases=1024;
	double pitch;
	int radius,taps;
	vector<double> table;

	explicit Resampler(double ratio) : pitch(ratio),radius(ceil(96*std::max(1.,pitch))),taps(2*radius) {
		if (pitch==1) return;
		table.resize((phases+1)*taps);
		double cutoff=.96/std::max(1.,pitch);
		for (int p=0;p<=phases;p++) {
			double sum=0;
			for (int k=0;k<taps;k++) {
				double t=k-radius+1-double(p)/phases, a=t*tau/(2*radius);
				double w=.35875+.48829*cos(a)+.14128*cos(2*a)+.01168*cos(3*a);
				double u=t*cutoff*tau/2;
				sum+=table[p*taps+k]=w*(u==0?1:sin(u)/u);
			}
			for (int k=0;k<taps;k++) table[p*taps+k]/=sum;
		}
	}

	template<class Input>
	void sample(const Input &x,Time n,Time i,int channels,float *out) const {
		if (pitch==1) {
			for (int c=0;c<channels;c++) out[c]=x[i*channels+c];
			return;
		}
		double pos=i*pitch;
		Time first=Time(pos)-radius+1;
		double phase=(pos-Time(pos))*phases;
		const double *a=&table[int(phase)*taps];
		double f=phase-int(phase), sum[2]={};
		for (int k=std::max<Time>(0,-first);k<std::min<Time>(taps,n-first);k++) {
			double weight=a[k]+f*(a[k+taps]-a[k]);
			sum[0]+=weight*x[(first+k)*channels];
			if (channels==2) sum[1]+=weight*x[(first+k)*2+1];
		}
		for (int c=0;c<channels;c++) out[c]=sum[c];
	}
};

struct Pipeline {
	int channels,rate,size;
	double scale;
	Samples bed,hits;
	Split split;
	Spectral phase;
	std::deque<Projection> stages;
	std::unique_ptr<Envelope> envelope;

	Pipeline(int ch,int r,double pitch,double ratio,int n,int inputCount,bool voice)
	    : channels(ch),rate(r),size(n),scale(ratio),bed(inputCount*ch),
	      hits(int(n*(12+4*scale))*ch),split(ch,windowSize(r,.008)),
	      phase(ch,r,scale,n,std::max(1,int(n/32*std::min(1.,scale))),int(n*(12+4*scale))) {
		// Retain the entire drain horizon. All thirteen projections
		// together span under eight large windows, plus the input lookahead.
		// Adjacent stages only need their last few windows and one
		// decoder chunk. The longer histories above keep the original
		// and separated samples available for the final corrections.
		int capacity=int(size*(4+scale));
		for (int pass=0;pass<6;pass++) {
			Refinement strength{1.,.32*(1-.1*pass),.16};
			stages.emplace_back(ch,r,pass<2?n/2:n,capacity,strength);
			stages.emplace_back(ch,r,n/4,capacity,strength);
		}
		// Taper the last long-window correction to half by three semitones.
		double amount=std::max(.5,1-2*std::abs(std::log2(scale)));
		stages.emplace_back(ch,r,n,capacity,Refinement{amount,0,0});
		if (voice && pitch!=1) envelope.reset(new Envelope(ch,r,n/2,pitch));
	}

	Time run(const Samples &input,Time length,bool finish) {
		split.run(input,bed,hits,rate,scale,finish);
		phase.run(bed,length,finish);
		for (size_t i=0;i<stages.size();i++) {
			auto &signal=i?stages[i-1].out:phase.out;
			// Extrapolate between pairs. Recombine hits only before
			// the last short and long corrections, against the full mix.
			bool join=i==stages.size()-2;
			bool predict=i>=2 && !(i%2) && i<stages.size()-1;
			const Samples *other=join?&hits:predict?(i==2?&phase.out:&stages[i-3].out):nullptr;
			stages[i].run(i>=stages.size()-2?input:bed,signal,phase,
			              join?Window::join:predict?Window::predict:Window::plain,other,length,finish);
		}
		auto &out=stages.back().out;
		if (!envelope) return out.end;
		envelope->run(bed,out,hits,phase,length,finish);
		return envelope->ready;
	}
};

class Stream {
	int channels,chunk;
	double speed,scale;
	Time emitted=0;
	bool finished=false;
	Resampler sinc;
	Samples input;
	std::unique_ptr<Pipeline> pipeline;

	bool process(bool finish,Sink sink,void *context) {
		Time frames=llround(input.end/speed);
		Time length=std::max<Time>(1,llround(input.end*scale));
		Time ready=pipeline?pipeline->run(input,length,finish):input.end;
		const Samples &signal=pipeline?pipeline->stages.back().out:input;
		float block[2048];
		int n=0;
		while (emitted<frames) {
			Time last=Time(emitted*sinc.pitch)+(sinc.pitch==1?0:sinc.radius);
			if (last>=ready && !(finish && ready==length)) break;
			sinc.sample(signal,ready,emitted++,channels,block+n*channels);
			if (++n==1024) {
				if (!sink(context,block,n)) return false;
				n=0;
			}
		}
		return !n || sink(context,block,n);
	}

public:
	Stream(int ch,int rate,double tempo,double pitch,bool voice)
	    : channels(ch),chunk(std::min(1024,windowSize(rate,.08)/4)),speed(tempo),
	      scale(pitch/tempo),sinc(pitch),input(ch*int(windowSize(rate,.08)*(6+12/scale))) {
		if (scale!=1) pipeline.reset(new Pipeline(ch,rate,pitch,scale,windowSize(rate,.08),
		                                        input.data.size()/ch,voice));
	}

	bool feed(const float *samples,int count,Sink sink,void *context) {
		if (finished || !sink || count<0 || (count && !samples)) return false;
		while (count) {
			int n=std::min(chunk,count);
			for (int i=0;i<n*channels;i++) {
				Time k=input.end*channels+i;
				input[k]=samples[i];
				if (pipeline) pipeline->bed[k]=samples[i];
			}
			input.end+=n;
			if (!process(false,sink,context)) { finished=true; return false; }
			samples+=n*channels;
			count-=n;
		}
		return true;
	}

	bool finish(Sink sink,void *context) {
		if (finished || !sink) return false;
		finished=true;
		Time frames=llround(input.end/speed);
		while (emitted<frames) if (!process(true,sink,context)) return false;
		return true;
	}
};
}
