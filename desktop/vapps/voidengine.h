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
	vector<int> peaks,owner,nextOwner;
	Ring<double> stabilityByHop;
	// Note changes: fourth roots of the energies, and their 20 ms average.
	vector<double> level,settled,match;
	vector<Complex> delays;
	double change=0,highest=0;
	Time changed=-1;
	bool locking=false;

	Spectral(int ch,int r,double ratio,int n,int step,int capacity)
	    : Synthesis(ch,n,step,capacity),rate(r),low(std::min(bins,int(850.*n/r))),
	      scale(ratio),energy(bins),longer(n),past(low),current(ch*bins),previous(ch*bins),
	      shifted(bins),rotation(bins,1.),next(bins),bass(ch*bins),owner(bins),nextOwner(bins),
	      stabilityByHop(capacity/step+2),level(bins),settled(bins),match(size),delays(bins) {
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

	// Harmonics that start over other sound inherit unrelated phases from
	// the regions where they appear, so the note loses its pulse. While the
	// spectrum changes, give the changing regions one shared delay. Choose
	// the delay that best matches the phases already playing. Then a false
	// alarm on a single voice moves nothing. Steady regions keep their phase.
	void relock(Time center,int delta) {
		int bottom=std::max(3,int(300.*size/rate)), top=std::min(bins*7/8,int(10000.*size/rate));
		double up=0, sum=0;
		for (int k=1;k<bins;k++) level[k]=sqrt(sqrt(energy[k]));
		for (int k=bottom;k<top;k++) {
			// A few bins of tolerance ignore most vibrato.
			double before=*std::max_element(&settled[k-3],&settled[k+4]);
			up+=std::max(0.,level[k]-before);
			sum+=level[k];
		}
		up/=sum+1e-9;
		for (int k=1;k<bins;k++) settled[k]+=std::min(1.,delta/(rate*.02))*(level[k]-settled[k]);
		double age=changed<0?1:double(center-changed)/rate;
		if (!locking && up>std::max(.05,1.3*change) && age>.05) {
			locking=true;
			changed=center;
			highest=age=0;
		}
		highest=std::max(highest,up);
		if (locking && (age>.03 || (up<.8*highest && age>.002))) locking=false;
		change+=std::min(1.,delta/(rate*.3))*(up-change);
		if (!locking) return;

		std::fill(delays.begin(),delays.end(),Complex(0));
		for (int k=bottom;k<bins;k++) delays[k]=sqrt(energy[k])*next[k];
		fft.ifft(delays.data(),match.data());
		auto at=[&](int d) { return match[(d+size)%size]; };
		int best=0;
		for (int d=-rate/100;d<=rate/100;d++) if (at(d)>at(best)) best=d;
		double left=at(best-1), right=at(best+1), bend=left-2*at(best)+right;
		double delay=best+(bend<0?std::clamp(.5*(left-right)/bend,-.5,.5):0);

		int first=1;
		for (size_t i=0;i<peaks.size();i++) {
			int k=peaks[i], end=i+1<peaks.size()?(k+peaks[i+1])/2+1:bins;
			bool steady=level[k]<1.1*settled[k] && settled[k]<1.1*level[k];
			if (k>=bottom && !steady) {
				double a=log(energy[k-1]+1e-30), b=log(energy[k]+1e-30), c=log(energy[k+1]+1e-30);
				double offset=std::clamp(.5*(a-c)/(a-2*b+c-1e-9),-.5,.5);
				std::fill(next.begin()+first,next.begin()+end,std::polar(1.,-tau*(k+offset)*delay/size));
			}
			first=end;
		}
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
				// Compare a gliding peak with its own previous bin. Reading
				// both frames at the new bin adds a small error of the same
				// sign on every hop of a glide. The windows are centred, so
				// neighbouring bins differ in sign.
				int from=delta && k>=400.*size/rate && std::abs(owner[k]-k)<=2?owner[k]:k;
				for (int c=0;c<channels;c++) {
					cross+=current[c*bins+k]*std::conj(previous[c*bins+from]);
					before+=std::norm(previous[c*bins+from]);
				}
				if ((k-from)%2) cross=-cross;
				Complex shift=1;
				if (delta && std::norm(rotation[from])>.5 && before>energy[k]*.04 && std::abs(cross)>1e-16) {
					double omega=tau*.5*(k+from)/size;
					omega+=std::remainder(std::arg(cross)-omega*delta,tau)/delta;
					shift=rotation[from]*std::polar(1.,omega*(hop-delta));
				}
				std::fill(next.begin()+first,next.begin()+end,shift);
				std::fill(nextOwner.begin()+first,nextOwner.begin()+end,k);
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
			if (delta) relock(center,delta);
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
			owner.swap(nextOwner);
		}
		auto first=std::lower_bound(marks.begin(),marks.end(),last-bins);
		marks.erase(marks.begin(),first);
	}
};

struct Refinement { double magnitude, bass; };

// Stages with the same window and source read identical reference frames.
// Compute each once. A frame that has left the ring is computed again.
struct Reference : Window {
	struct Frame { Time center=-1; vector<Complex> source; vector<double> target; };
	vector<Frame> frames;

	Reference(int ch,int n,int count) : Window(ch,n,n/4),frames(count) {}

	const Frame &at(const Samples &in,Time index,Time center) {
		auto &frame=frames[index%frames.size()];
		if (frame.center!=center) {
			frame.source.resize(channels*bins);
			frame.target.resize(bins);
			analyse(in,center,frame.source,frame.target);
			frame.center=center;
		}
		return frame;
	}
};

// One stereo-linked magnitude projection. The original spectrum is sampled
// on the same time map as synthesis, but at an independent resolution.
struct Projection : Synthesis {
	Refinement strength;
	vector<double> low;
	std::shared_ptr<Reference> reference;

	Projection(int ch,int rate,int n,int capacity,Refinement s,std::shared_ptr<Reference> r)
	    : Synthesis(ch,n,n/4,capacity),strength(s),reference(r) {
		// Use the same crossover in Hz as the two analysis windows. A
		// stronger early projection helps separate overlapping fundamentals.
		if (channels==2) {
			low.resize(bins);
			for (int k=1;k<bins;k++) low[k]=std::clamp((850.-double(k)*rate/size)/180.,0.,1.);
		}
	}

	void run(const Samples &in,const Samples &signal,const Spectral &phase,
	         Mix mix,const Samples *other,Time length,bool finish) {
		while (out.end<length) {
			Time center=llround(y/phase.scale);
			if (y+bins>signal.end && !(finish && signal.end==length)) break;
			if (!finish && center+bins>in.end) break;
			auto &[at,source,target]=reference->at(in,y/hop,center);
			analyse(signal,y,spectrum,power,mix,other);
			// Do not force the original interference pattern onto transposed
			// stationary partials. Their relative phase must be free to drift.
			double steady=phase.stabilityByHop[y/phase.hop];
			for (int k=0;k<bins;k++) {
				double gain=std::clamp(sqrt((target[k]+1e-16)/(power[k]+1e-16)),.6,1.5);
				double amount=strength.magnitude*(1-steady);
				gain=1+amount*(gain-1);
				for (int c=0;c<channels;c++) spectrum[c*bins+k]*=gain;
				// The joint gain leaves mid and side free to drift toward equal
				// energy, which widens the image. Above the bass, move their
				// balance back to the input's and keep the joint energy.
				if (k && channels==2 && low[k]<1) {
					Complex &l=spectrum[k], &r=spectrum[k+bins];
					Complex mid=l+r, side=l-r;
					auto correct=[&](Complex &x,Complex wanted) {
						double g=std::clamp(sqrt((std::norm(wanted)+1e-16)/(std::norm(x)+1e-16)),.6,1.5);
						x*=1+amount*(1-low[k])*(g-1);
					};
					correct(mid,source[k]+source[k+bins]);
					correct(side,source[k]-source[k+bins]);
					double joint=.5*(std::norm(mid)+std::norm(side));
					double scale=.5*sqrt((power[k]*gain*gain+1e-30)/(joint+1e-30));
					l=scale*(mid+side);
					r=scale*(mid-side);
				}
				// Nudge the stereo vector toward its projection on the input
				// direction. The orthogonal component shrinks by (1-adjust),
				// so compensate its lost power without changing the joint gain.
				// Bin zero packs two unrelated real frequencies.
				if (k && channels==2 && low[k]>0 && power[k]>1e-12 && target[k]>1e-12) {
					Complex dot=spectrum[k]*std::conj(source[k])+spectrum[k+bins]*std::conj(source[k+bins]);
					double adjust=strength.bass*low[k]*(1-steady);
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

// Treble taken from the original waveform. Rebuilding every partial keeps
// its pitch but loosens the fine texture between partials, which sounds
// airy. Here the source plays untouched at a constant delay and jumps
// between matching moments to follow the output clock.
struct Treble : Synthesis {
	static constexpr double crossover=1000;
	int rate,reach,span,split=1;
	double scale,fill=1;
	Time offset=0;
	Detector detector;
	signalsmith::linear::RealFFT<double> wide;
	vector<double> high,shared,playing,nearby,score,here,there;
	vector<Complex> bed,source,target,turn,fresh,cross,a,b,match;
	vector<int> bands;

	Treble(int ch,int r,double ratio,int n,int capacity)
	    : Synthesis(ch,n,n/4,capacity),rate(r),
	      reach(int(r*.005*std::clamp(5*std::abs(1/ratio-1),1.,2.))),span(2*reach+1),scale(ratio),
	      wide(windowSize(r,double(span+n)/r)),high(bins),shared(bins),bed(ch*bins),source(ch*bins),
	      target(ch*bins),turn(bins,1.),fresh(bins),cross(bins) {
		// A quarter octave of overlap with the band below.
		for (int k=1;k<bins;k++) {
			high[k]=.5-.5*cos(tau/2*std::clamp(4*log2(k*double(r)/n/crossover)+.5,0.,1.));
			if (high[k]<1) split=k+1;
		}
		int length=wide.size();
		for (auto v:{&playing,&nearby,&score}) v->resize(length);
		for (auto v:{&a,&b,&match}) v->resize(length/2);
		double third=std::exp2(1/3.);
		for (double hz=1.1*crossover;hz<std::min(13000.,.45*r);hz*=third) bands.push_back(int(hz*length/r));
		here.resize(bands.size());
		there.resize(bands.size());
	}

	// Turn each critical band of x to continue what is playing. In the
	// overlap, follow the band below so the two add up.
	void align(const vector<Complex> &x,int last) {
		for (int k=1;k<last;k++) {
			Complex sum=0;
			double level=0;
			for (int c=0;c<channels;c++) {
				int i=c*bins+k;
				Complex now=k<split?bed[i]:turn[k]*source[i];
				sum+=now*std::conj(x[i]);
				level+=std::abs(now)*std::abs(x[i]);
			}
			cross[k]=cross[k-1]+sum;
			shared[k]=shared[k-1]+level;
		}
		for (int k=1;k<last;k++) {
			double width=.108*k*rate/size+24.7;
			int w=std::max(1,int(llround(.5*width*size/rate)));
			int left=std::max(0,k-w-1), right=std::min(last-1,k+w);
			Complex sum=cross[right]-cross[left];
			double all=shared[right]-shared[left]+1e-30, size=std::abs(sum)+1e-30;
			// A dominant tone turns as a whole and rings on without a dip.
			// A dense band has no common phase, so leave its texture alone.
			double agree=std::min(1.,size/all), trust=agree*agree*agree*agree;
			Complex next=trust/size*sum+(1.2-trust);
			fresh[k]=next/(std::abs(next)+1e-30);
		}
		std::copy(fresh.begin()+1,fresh.begin()+last,turn.begin()+1);
	}

	void jump(const Samples &input,Time next) {
		analyse(input,y+next,target,power);
		align(target,bins);
		source.swap(target);
		offset=next;
	}

	// Correlate the moment playing now with every reachable one. Weigh
	// thirds of an octave evenly, or the lowest would decide alone.
	double search(const Samples &input,Time first,Time lowest,Time highest,Time &best) {
		int length=wide.size();
		std::fill(match.begin(),match.end(),Complex(0));
		std::fill(here.begin(),here.end(),1e-15);
		std::fill(there.begin(),there.end(),1e-15);
		for (int c=0;c<channels;c++) {
			auto at=[&](Time t) { return t>=0 && t<input.end?double(input[t*channels+c]):0.; };
			std::fill(playing.begin(),playing.end(),0.);
			std::fill(nearby.begin(),nearby.end(),0.);
			for (int j=0;j<size;j++) playing[j]=window[j]*at(y+offset+j-bins);
			for (int j=0;j<span+size-1;j++) nearby[j]=at(y+first+j-bins);
			wide.fft(playing.data(),a.data());
			wide.fft(nearby.data(),b.data());
			for (size_t i=0;i+1<bands.size();i++) for (int k=bands[i];k<bands[i+1];k++) {
				match[k]+=b[k]*std::conj(a[k]*turn[int64_t(k)*size/length]);
				here[i]+=std::norm(a[k]);
				there[i]+=std::norm(b[k]);
			}
		}
		double total=0;
		for (size_t i=0;i+1<bands.size();i++) {
			// Only the shorter block is windowed. Scale a perfect match to one.
			double norm=2*sqrt(here[i]*there[i]*2/3*size/(span+size-1));
			double weight=pow(here[i]/length,.3);
			total+=weight;
			for (int k=bands[i];k<bands[i+1];k++) match[k]*=weight/norm;
		}
		wide.ifft(match.data(),score.data());
		// Prefer long jumps, so there are fewer of them.
		double top=-1, way=scale<1?1:-1;
		for (int d=0;d<span;d++) {
			double leap=way*double(first+d-offset);
			if (leap<rate*.003 || first+d<lowest || first+d>highest) continue;
			double value=score[d]/total-.1*(1-std::min(1.,.5*leap/reach));
			if (value>top) { top=value; best=first+d; }
		}
		return top;
	}

	void decide(const Samples &input) {
		// How much of the reach has the drift used up?
		double used=(scale<1?-1:1)*(double(y+offset)-y/scale)/reach;
		// Land each attack exactly on the output clock. Every window that
		// holds it, before or after the jump, must use the same delay.
		auto &marks=detector.marks;
		Time lowest=-y-size, highest=input.end;
		for (size_t i=0;i<marks.size();i++) {
			Time mark=marks[i], at=llround(mark*scale);
			if (at+bins<=y || (i+1<marks.size() && 2*y>at+llround(marks[i+1]*scale))) {
				lowest=mark+bins-y;
				continue;
			}
			highest=std::min(highest,mark-bins-hop-y);
			Time heard=std::min(at,mark-offset)-y;
			if (heard>bins+4*hop) break;
			if (heard>bins && used<1) return;
			if (heard<=bins) {
				if (mark-at!=offset) jump(input,mark-at);
				return;
			}
		}
		// Take an excellent match early. Accept less as the drift grows.
		if (used<.3) return;
		Time best=offset;
		double match=search(input,llround(y/scale)-y-reach,lowest,highest,best);
		if (best!=offset && (used>=1 || match>=.95-.75*(used-.3)/.7)) jump(input,best);
	}

	void run(const Samples &input,const Samples &signal,Time length,bool finish) {
		detector.scan(input,channels,rate,true,finish);
		auto &marks=detector.marks;
		while (out.end<length) {
			if (y+bins>signal.end && !(finish && signal.end==length)) break;
			Time ahead=llround((y+bins+4*hop+reach)/scale)+reach+size;
			if (!finish && ahead>std::min(input.end,detector.cursor)) break;
			analyse(signal,y,bed,power);
			analyse(input,y+offset,source,power);
			decide(input);
			align(source,split);
			double wanted=1e-16, got=1e-16;
			for (int c=0;c<channels;c++) {
				auto s=&spectrum[c*bins], low=&bed[c*bins], top=&source[c*bins];
				// Bin zero packs DC and Nyquist, one from each side.
				s[0]=Complex(low[0].real(),top[0].imag());
				for (int k=1;k<bins;k++) {
					s[k]=(1-high[k])*low[k]+high[k]*turn[k]*top[k];
					if (k<split && high[k]>0) {
						wanted+=(1-high[k])*std::norm(low[k])+high[k]*std::norm(top[k]);
						got+=std::norm(s[k]);
					}
				}
			}
			// Restore the energy that still cancels in the overlap.
			fill+=.3*(std::clamp(sqrt(wanted/got),.7,1.5)-fill);
			for (int c=0;c<channels;c++) {
				auto s=&spectrum[c*bins];
				for (int k=1;k<split;k++) s[k]*=1+4*high[k]*(1-high[k])*(fill-1);
				fft.ifft(s,block.data());
				add(c);
			}
			advance(length);
			marks.erase(marks.begin(),std::lower_bound(marks.begin(),marks.end(),llround(y/scale)-rate/10));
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
	Treble treble;
	std::unique_ptr<Envelope> envelope;

	Pipeline(int ch,int r,double pitch,double ratio,int n,int inputCount,bool voice)
	    : channels(ch),rate(r),size(n),scale(ratio),bed(inputCount*ch),
	      hits(int(n*(12+4*scale))*ch),split(ch,windowSize(r,.008)),
	      phase(ch,r,scale,n,std::max(1,int(n/32*std::min(1.,scale))),int(n*(12+4*scale))),
	      treble(ch,r,scale,windowSize(r,.02),int(size*(4+scale))) {
		// Retain the entire drain horizon. All thirteen projections
		// together span under eight large windows, plus the input lookahead.
		// Adjacent stages only need their last few windows and one
		// decoder chunk. The longer histories above keep the original
		// and separated samples available for the final corrections.
		int capacity=int(size*(4+scale));
		// The bed serves the first eleven stages, the input the last two.
		// Later stages lag by several large windows, so keep that many hops.
		auto shared=[&](int size,int count) { return std::make_shared<Reference>(ch,size,count); };
		auto large=shared(n,32), half=shared(n/2,16), quarter=shared(n/4,128);
		for (int pass=0;pass<6;pass++) {
			Refinement strength{1.,.32*(1-.1*pass)};
			stages.emplace_back(ch,r,pass<2?n/2:n,capacity,strength,pass<2?half:large);
			stages.emplace_back(ch,r,n/4,capacity,strength,pass<5?quarter:shared(n/4,1));
		}
		// Taper the last long-window correction to half by three semitones.
		// Its bass nudge undoes most of the widening of the earlier stages.
		double amount=std::max(.5,1-2*std::abs(std::log2(scale)));
		stages.emplace_back(ch,r,n,capacity,Refinement{amount,.48},shared(n,1));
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
		treble.run(input,stages.back().out,length,finish);
		auto &out=treble.out;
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
		const Samples &signal=pipeline?pipeline->treble.out:input;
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
