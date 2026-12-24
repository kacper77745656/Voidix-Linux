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

// The rebuilt band ends near 1.2 kHz, so it runs at a fraction of the rate.
// Both directions share one linear-phase filter with no delay. Aliases stay
// above the band that is used.
struct Rate {
	static constexpr double edge=1500;
	int channels,factor,reach;
	vector<double> taps;

	// The lowest rate from 11 kHz up. It keeps the FFT sizes powers of two.
	static int slower(int rate) {
		int f=1;
		while (rate/(2*f)>=5500) f*=2;
		return f;
	}

	Rate(int ch,int rate) : channels(ch),factor(slower(rate)),reach(0),taps(1,1.) {
		int f=factor;
		if (f==1) return;
		double low=double(rate)/f, width=low-2*edge;
		reach=int(ceil(3.2*rate/width));
		taps.assign(2*reach+1,0.);
		double sum=0;
		for (int k=-reach;k<=reach;k++) {
			double t=double(k)/f, u=double(k)/(reach+1);
			// Kaiser window, 100 dB.
			auto bessel=[](double x) {
				double v=1, sum=1;
				for (int i=1;i<40;i++) sum+=v*=x*x/(4.*i*i);
				return sum;
			};
			sum+=taps[k+reach]=(k?sin(tau/2*t)/(tau/2*t):1)*bessel(10*sqrt(1-u*u))/bessel(10);
		}
		for (double &v:taps) v/=sum;
	}

	void down(const Samples &in,Time ready,Samples &out,Time length,bool finish) const {
		while (out.end<length && (finish || out.end*factor+reach<ready)) {
			for (int c=0;c<channels;c++) {
				double v=0;
				Time t=out.end*factor;
				for (Time i=std::max<Time>(0,t-reach);i<=std::min(ready-1,t+reach);i++) v+=taps[i-t+reach]*in[i*channels+c];
				out[out.end*channels+c]=v;
			}
			out.end++;
		}
	}

	void up(const Samples &in,Samples &out,Time length,bool finish) const {
		while (out.end<length && (finish || (out.end+reach)/factor+1<in.end)) {
			Time t=out.end, first=std::max<Time>(0,(t-reach+factor-1)/factor), last=std::min(in.end-1,(t+reach)/factor);
			for (int c=0;c<channels;c++) {
				double v=0;
				for (Time i=first;i<=last;i++) v+=taps[i*factor-t+reach]*in[i*channels+c];
				out[t*channels+c]=v*factor;
			}
			out.end++;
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

// How much of each critical band is new at an attack. There the source keeps
// its phase, so the hit and the sound that starts with it add up unchanged.
struct Attack {
	Time mark;
	vector<double> fresh; // by bin of the detector below
	bool silent;          // nothing played before
};

// The sample detector of Split finds clicks. This one compares the energy in
// critical bands and also finds the soft starts of notes. Both make one list.
struct Onset : Window {
	static constexpr int memory=32;
	vector<double> before,after;
	double hz;
	int rate,step,count;
	Time frames=0,cursor=0;            // the list is final before cursor
	vector<int> edges;
	vector<vector<double>> levels;     // by frame, then band
	vector<double> salience;           // by frame
	std::deque<Time> sharp,soft;
	std::deque<Attack> list;

	Onset(int ch,int r) : Window(ch,windowSize(r,.02),1),before(bins),after(bins),
	    hz(double(r)/size),rate(r),step(size/4),levels(memory),salience(memory) {
		for (double f=60;f<std::min(16000.,.45*r);) {
			edges.push_back(std::max(int(f/hz),edges.empty()?1:edges.back()+1));
			f=std::max(f+.108*f+24.7,(edges.back()+1)*hz);
		}
		count=edges.size()-1;
		for (auto &v:levels) v.resize(count);
	}

	void add(const Samples &x,Time mark) {
		analyse(x,mark-bins,spectrum,before);
		analyse(x,mark+bins/2,spectrum,after);
		before[0]=after[0]=0;
		for (int k=1;k<bins;k++) { before[k]+=before[k-1]; after[k]+=after[k-1]; }
		Attack a{mark,vector<double>(bins),before[bins-1]<1e-6*after[bins-1]};
		for (int k=1;k<bins;k++) {
			int w=std::max(1,int(llround(.5*(.108*k*hz+24.7)/hz)));
			int left=std::max(0,k-w-1), right=std::min(bins-1,k+w);
			double rise=10*log10((after[right]-after[left]+1e-12)/(before[right]-before[left]+1e-12));
			double v=std::clamp(rise/2,0.,1.);
			a.fresh[k]=v*v*(3-2*v);
		}
		list.push_back(std::move(a));
	}

	// Frame m is an attack if the bands rise more there than nearby.
	void pick(const Samples &x,Time m) {
		double value=salience[m%memory];
		if (value<=.4) return;
		for (int d=1;d<=4;d++)
			if (salience[(m-d)%memory]>=value || salience[(m+d)%memory]>value) return;
		// Mark the steepest millisecond.
		int block=std::max(1,rate/1000);
		Time at=m*step, mark=0;
		double best=0;
		for (Time t=std::max<Time>(1,at-2*step);t+block<=std::min(x.end,at+2*step);t+=block) {
			double energy=0;
			for (Time i=t*channels;i<(t+block)*channels;i++) {
				double d=x[i]-x[i-channels];
				energy+=d*d;
			}
			energy*=1-std::abs(double(t-at))/(4*step);
			if (energy>best) { best=energy; mark=t; }
		}
		if (best>0) soft.push_back(mark);
	}

	void run(const Samples &x,Time ready,bool finish) {
		while (frames*step+bins<=(finish?x.end+8*step:x.end)) {
			analyse(x,frames*step,spectrum,after);
			auto &now=levels[frames%memory];
			for (int b=0;b<count;b++) {
				now[b]=1e-9*size;
				for (int k=edges[b];k<edges[b+1];k++) now[b]+=after[k];
			}
			if (frames>=4) {
				auto &old=levels[(frames-4)%memory];
				double sum=0, rise=0;
				for (int b=0;b<count;b++) {
					double weight=pow(now[b],.3);
					sum+=weight;
					rise+=weight*std::clamp((10*log10(now[b]/old[b])-3)/9,0.,1.);
				}
				salience[(frames-2)%memory]=rise/sum;
			}
			if (frames>=10) pick(x,frames-6);
			frames++;
		}
		// Keep one mark per 20 ms. The sharp ones are more precise, so wait
		// until those near a soft one are known.
		int gap=rate/50;
		Time limit=finish?x.end:std::min(ready-gap,(frames-10)*step-size);
		while (true) {
			while (!soft.empty() && soft.front()<limit) {
				Time mark=soft.front();
				bool near=!list.empty() && mark-list.back().mark<gap;
				for (Time t:sharp) near|=std::abs(t-mark)<gap;
				if (!near) break;
				soft.pop_front();
			}
			Time a=sharp.empty()?limit:sharp.front(), b=soft.empty()?limit:soft.front();
			if (std::min(a,b)>=limit) break;
			auto &from=a<=b?sharp:soft;
			add(x,from.front());
			from.pop_front();
		}
		cursor=std::max(cursor,limit);
	}

	double share(const Attack &a,double f) const {
		double k=f/hz;
		int i=std::min(int(k),bins-2);
		return a.fresh[i]+(k-i)*(a.fresh[i+1]-a.fresh[i]);
	}
	void drop(Time before) { while (!list.empty() && list.front().mark<before) list.pop_front(); }
};

// Use short windows to isolate new energy at an onset. Subtract exactly
// the component we move so a second copy cannot survive in the sustain.
struct Split : Window {
	Detector detector;
	vector<double> background;
	Time previous=-1,ready=0; // hits before ready are final

	Split(int ch,int n) : Window(ch,n,n/8),background(bins) {}

	void run(const Samples &original,Samples &bed,Samples &hits,Onset &onset,int rate,double scale,bool finish) {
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
			onset.sharp.push_back(mark);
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
		ready=finish?hits.end:std::max<Time>(0,Time(limit*scale)-2*size);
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
	int rate,low,factor;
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
	double change=0,highest=0,held=0;
	Time changed=-1;
	bool locking=false;

	// The attack detector listens to the full band, factor times faster.
	Spectral(int ch,int r,int f,double ratio,int n,int step,int capacity)
	    : Synthesis(ch,n,step,capacity),rate(r),low(std::min(bins,int(850.*n/r))),factor(f),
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

	// Where a peak lies between bins, from a parabola through its log energy.
	double vertex(int k) const {
		double a=log(energy[k-1]+1e-30), b=log(energy[k]+1e-30), c=log(energy[k+1]+1e-30);
		return std::clamp(.5*(a-c)/(a-2*b+c-1e-9),-.5,.5);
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
				std::fill(next.begin()+first,next.begin()+end,std::polar(1.,-tau*(k+vertex(k))*delay/size));
			}
			first=end;
		}
	}

	// Harmonics slide apart over time, which blunts the pulse of a voice and
	// raises peaks. Pull each one toward the shared delay that fits best, by
	// four cents at most.
	void gather() {
		int bottom=std::max(2,90*size/rate), reach=rate/100;
		double all=0;
		std::fill(delays.begin(),delays.end(),Complex(0));
		for (int k=bottom;k<bins;k++) {
			double weight=sqrt(energy[k]);
			delays[k]=weight*next[k];
			all+=weight;
		}
		fft.ifft(delays.data(),match.data());
		auto at=[&](int d) { return match[(d+size)%size]; };
		int best=0;
		double top=-1e30;
		for (int d=-reach;d<=reach;d++) {
			// Prefer the last delay, or the choice would flicker.
			double v=at(d)-.1*all*std::min(1.,std::abs(d-held)/(rate*.002));
			if (v>top) { top=v; best=d; }
		}
		double left=at(best-1), right=at(best+1), bend=left-2*at(best)+right;
		held=best+(bend<0?std::clamp(.5*(left-right)/bend,-.5,.5):0);
		int first=1;
		for (size_t i=0;i<peaks.size();i++) {
			int k=peaks[i], end=i+1<peaks.size()?(k+peaks[i+1])/2+1:bins;
			if (k>=bottom) {
				double angle=tau*(k+vertex(k))/size;
				double apart=std::imag(next[k]*std::polar(1.,angle*held));
				Complex pull=std::polar(1.,-apart*std::min(.2,angle*hop*4/1731));
				for (int j=first;j<end;j++) next[j]*=pull;
			}
			first=end;
		}
	}

	void run(const Samples &full,const Samples &x,const Onset &onset,Time length,bool finish) {
		detector.scan(full,channels,rate*factor,false,finish);
		auto &marks=detector.marks;
		Time n=x.end;
		// During drain, retire a fraction of a window at a time so the
		// device keeps receiving audio while later stages finish.
		Time limit=finish?std::min(length,out.end+size/4):length;
		while (out.end<limit) {
			Time center=llround(y/scale);
			if (!finish && (center+bins>x.end || (center+bins)*factor>detector.cursor || (center+bins/2)*factor>onset.cursor)) break;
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
			if (delta) {
				relock(center,delta);
				gather();
			}
			// A sharp attack is spread across many bins with a common group
			// delay. Reposition just those bins together on the output clock.
			// Leave narrow harmonics on the phase trajectory above.
			auto mark=std::lower_bound(marks.begin(),marks.end(),(center-bins)*factor);
			double delay=0;
			if (mark!=marks.end() && *mark<(center+bins)*factor) {
				double from=double(*mark)/factor, to=double(llround(*mark*scale))/factor;
				delay=to-y-(from-center);
				Complex slope=std::polar(1.,-tau*(from-center+bins)/size);
				// The FFT shifts circularly. Discard coherent hits that belong
				// entirely outside this synthesis window instead of wrapping.
				bool inside=std::abs(to-y)<bins;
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
			// Within 20 ms of an attack, place the new sound like the source.
			// After silence the phases above are already right.
			for (auto &a:onset.list) {
				double from=double(a.mark)/factor-center;
				if (a.silent || std::abs(from)>.02*rate) continue;
				double shift=double(llround(a.mark*scale))/factor-y-from;
				for (int k=1;k<bins;k++) {
					double share=onset.share(a,double(k)*rate/size);
					if (share<=0) continue;
					Complex mix=(1-share)*next[k]+share*std::polar(1.,-tau*k*shift/size);
					if (std::norm(mix)>1e-6) next[k]=mix/std::abs(mix);
				}
			}
			for (int c=0;c<channels;c++) {
				// RealFFT packs DC and Nyquist together in the first bin.
				shifted[0]=current[c*bins];
				if (llround(delay)%2) shifted[0]=std::conj(shifted[0]);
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
		auto first=std::lower_bound(marks.begin(),marks.end(),(last-bins)*factor);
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
	         Mix mix,const Samples *other,Time length,bool finish,int factor=1) {
		while (out.end<length) {
			Time center=llround(y/phase.scale);
			if (y+bins>signal.end && !(finish && signal.end==length)) break;
			if (!finish && center+bins>in.end) break;
			auto &[at,source,target]=reference->at(in,y/hop,center);
			analyse(signal,y,spectrum,power,mix,other);
			// Do not force the original interference pattern onto transposed
			// stationary partials. Their relative phase must be free to drift.
			double steady=phase.stabilityByHop[y/factor/phase.hop];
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
	static constexpr double crossover=1100,top=13000;
	int rate,reach,span,split=1;
	double scale,fill=1;
	Time offset=0,landed=-1;
	double fine=0; // extra delay in samples that keeps in step with the band below
	signalsmith::linear::RealFFT<double> wide;
	vector<double> high,shared,playing,nearby,score,here,there;
	vector<Complex> bed,source,target,turn,fresh,cross,a,b,below,match;
	vector<int> bands;
	size_t lows; // bands compared with the sound below the crossover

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
		for (auto v:{&a,&b,&below,&match}) v->resize(length/2);
		double third=std::exp2(1/3.);
		for (double hz=100;hz<.9*crossover;hz*=third) bands.push_back(int(hz*length/r));
		lows=bands.size();
		for (double hz=1.1*crossover;hz<std::min(top,.45*r);hz*=third) bands.push_back(int(hz*length/r));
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

	// Between joins the voice may glide, and the treble plays slightly early
	// or late. Find the small delay that matches the band below and slew
	// toward it, by one cent in a mix and up to seven in a lone voice.
	void follow() {
		int first=std::max(1,250*size/rate);
		auto &shape=fresh; // free until the next align
		double all=0, squares=1e-30;
		for (int k=first;k<split;k++) {
			Complex sum=0;
			double level=0;
			for (int c=0;c<channels;c++) {
				int i=c*bins+k;
				sum+=bed[i]*std::conj(source[i]);
				level+=std::abs(bed[i])*std::abs(source[i]);
			}
			double weight=1/sqrt(level+1e-20);
			shape[k]=weight*sum;
			all+=weight*level;
			squares+=weight*level*weight*level;
		}
		double limit=.0006*rate, best=0, top=-1e30;
		for (int i=-30;i<=30;i++) {
			double d=limit*i/30, v=-.05*all*std::abs(d-fine)/limit;
			Complex step=std::polar(1.,tau*d/size), at=std::polar(1.,tau*first*d/size);
			for (int k=first;k<split;k++) { v+=std::real(shape[k]*at); at*=step; }
			if (v>top) { top=v; best=d; }
		}
		double agree=top/(all+1e-30);
		// Any delay fits a single tone. A voice shows several harmonics.
		double several=std::clamp((all*all/squares-7)/4,0.,1.);
		double cents=std::clamp(2*agree-.6,0.,1.)+6*several*std::clamp(40*agree-38,0.,1.);
		double slew=cents*hop/1731;
		fine+=std::clamp(best-fine,-slew,slew);
		Complex step=std::polar(1.,-tau*fine/size), at=1;
		for (int k=1;k<bins;k++) {
			at*=step;
			for (int c=0;c<channels;c++) source[c*bins+k]*=at;
		}
	}

	void jump(const Samples &input,Time next) {
		analyse(input,y+next,target,power);
		align(target,bins);
		source.swap(target);
		offset=next;
		fine=0;
	}

	// Correlate the moment playing now with every reachable one. Below the
	// crossover that is the rebuilt band, so a voice keeps its pulse. Weigh
	// thirds of an octave evenly, or the lowest would decide alone.
	double search(const Samples &input,const Samples &signal,Time first,Time lowest,Time highest,Time &best) {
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
			std::fill(playing.begin(),playing.end(),0.);
			for (int j=0;j<size;j++) {
				Time t=y+j-bins;
				if (t>=0 && t<signal.end) playing[j]=window[j]*signal[t*channels+c];
			}
			wide.fft(playing.data(),below.data());
			for (size_t i=0;i+1<bands.size();i++) for (int k=bands[i];k<bands[i+1];k++) {
				Complex now=i<lows?below[k]:a[k]*turn[int64_t(k)*size/length]*std::polar(1.,-tau*k*fine/length);
				match[k]+=b[k]*std::conj(now);
				here[i]+=std::norm(now);
				there[i]+=std::norm(b[k]);
			}
		}
		double total=0;
		for (size_t i=0;i+1<bands.size();i++) {
			// Only the shorter block is windowed. Scale a perfect match to one.
			double norm=2*sqrt(here[i]*there[i]*2/3*size/(span+size-1));
			double weight=pow(here[i]/length,.3)*(i<lows?.7:1);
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

	// An attack starts from the phase of the source.
	void settle(const Attack &a,const Onset &onset) {
		for (int k=1;k<bins;k++) {
			double share=onset.share(a,double(k)*rate/size);
			Complex next=(1-share)*turn[k]+share;
			turn[k]=std::norm(next)>1e-6?next/std::abs(next):Complex(1);
		}
	}

	void decide(const Samples &input,const Samples &signal,const Onset &onset) {
		// How much of the reach has the drift used up?
		double used=(scale<1?-1:1)*(double(y+offset)-y/scale)/reach;
		// Land each attack exactly on the output clock. Every window that
		// holds it, before or after the jump, must use the same delay.
		auto &marks=onset.list;
		Time lowest=-y-size, highest=input.end;
		for (size_t i=0;i<marks.size();i++) {
			Time mark=marks[i].mark, at=llround(mark*scale);
			if (at+bins<=y || (i+1<marks.size() && 2*y>at+llround(marks[i+1].mark*scale))) {
				lowest=mark+bins-y;
				continue;
			}
			highest=std::min(highest,mark-bins-hop-y);
			Time heard=std::min(at,mark-offset)-y;
			if (heard>bins+4*hop) break;
			if (heard>bins && used<1) return;
			if (heard<=bins) {
				if (mark-at!=offset) jump(input,mark-at);
				if (mark!=landed) { landed=mark; settle(marks[i],onset); }
				return;
			}
		}
		// Take an excellent match early. Accept less as the drift grows.
		if (used<.3) return;
		Time best=offset;
		double match=search(input,signal,llround(y/scale)-y-reach,lowest,highest,best);
		if (best!=offset && (used>=1 || match>=.95-.75*(used-.3)/.7)) jump(input,best);
	}

	void run(const Samples &input,const Samples &signal,const Onset &onset,Time length,bool finish) {
		while (out.end<length) {
			if (y+bins>signal.end && !(finish && signal.end==length)) break;
			Time ahead=llround((y+bins+4*hop+reach)/scale)+reach+size;
			if (!finish && ahead>std::min(input.end,onset.cursor)) break;
			analyse(signal,y,bed,power);
			analyse(input,y+offset,source,power);
			follow();
			decide(input,signal,onset);
			// Let every band drift back to the phase of the source, too slowly
			// to hear as a change of pitch.
			for (int k=split;k<bins;k++) {
				double most=std::min(.2,tau*k*hop/size*6/1731), angle=std::arg(turn[k]);
				turn[k]*=std::polar(1.,-std::clamp(angle,-most,most));
			}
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

	void run(const Samples &bed,Samples &out,const Samples &hits,double scale,int rate,Time length,bool finish) {
		while (ready<length) {
			Time center=llround(y/scale);
			if (y+bins>out.end && !(finish && out.end==length)) break;
			if (!finish && center+bins>bed.end) break;
			analyse(bed,center,spectrum,power);
			if (voice.update(power,hop/(scale*rate))) {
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

// Sound below the crossover is rebuilt at a low rate. The treble and the
// closing corrections run at the full rate.
struct Pipeline {
	int channels,rate,size;
	double scale;
	Rate change;
	int factor;
	Samples bed,hits;
	Split split;
	Onset onset;
	Samples lowInput,lowBed,lowHits,wide;
	Spectral phase;
	std::deque<Projection> stages,closing;
	std::unique_ptr<Treble> treble;
	std::unique_ptr<Envelope> envelope;

	Pipeline(int ch,int r,double pitch,double ratio,int n,int inputCount,bool voice)
	    : channels(ch),rate(r),size(n),scale(ratio),change(ch,r),factor(change.factor),
	      bed(inputCount*ch),hits(int(n*(12+4*scale))*ch),split(ch,windowSize(r,.008)),onset(ch,r),
	      lowInput(inputCount/factor*ch),lowBed(inputCount/factor*ch),
	      lowHits(int(n*(12+4*scale))/factor*ch),wide(int(n*(8+6*scale))*ch),
	      phase(ch,r/factor,factor,scale,n/factor,std::max(1,int(n/factor/32*std::min(1.,scale))),
	            int(n*(12+4*scale))/factor) {
		// Retain the entire drain horizon. At the end every stage runs to
		// completion before the next one reads, so each output holds the
		// whole delay of the chain, about ten large windows at +3. Test
		// changes against a build with much larger rings.
		int capacity=int(size*(8+6*scale));
		int m=n/factor, lr=r/factor, lc=capacity/factor;
		// The bed serves the first eleven stages, the input the last two.
		// Later stages lag by several large windows, so keep that many hops.
		auto shared=[&](int size,int count) { return std::make_shared<Reference>(ch,size,count); };
		auto large=shared(m,32), half=shared(m/2,16), quarter=shared(m/4,128);
		for (int pass=0;pass<6;pass++) {
			Refinement strength{1.,.32*(1-.1*pass)};
			stages.emplace_back(ch,lr,pass<2?m/2:m,lc,strength,pass<2?half:large);
			stages.emplace_back(ch,lr,m/4,lc,strength,pass<5?quarter:shared(m/4,1));
		}
		// Taper the last long-window correction to half by three semitones.
		// Its bass nudge undoes most of the widening of the earlier stages.
		double amount=std::max(.5,1-2*std::abs(std::log2(scale)));
		stages.emplace_back(ch,lr,m,lc,Refinement{amount,.48},shared(m,1));
		treble.reset(new Treble(ch,r,scale,windowSize(r,.02),capacity));
		// The joins leave some error of their own. Correct the mix once more
		// with two short windows. The nudge undoes their widening. Larger
		// upward shifts bend low notes more, so start longer there.
		for (int part:{scale>1.15?1:4,2}) closing.emplace_back(ch,r,n/part,capacity,Refinement{1.,.3},shared(n/part,1));
		if (voice && pitch!=1) envelope.reset(new Envelope(ch,r,n/2,pitch));
	}

	Time run(const Samples &input,Time length,bool finish) {
		split.run(input,bed,hits,onset,rate,scale,finish);
		onset.run(input,finish?input.end:split.detector.cursor-11*split.bins,finish);
		int margin=change.reach/factor+1;
		Time sources=(input.end+factor-1)/factor, frames=(length+factor-1)/factor+margin;
		change.down(input,input.end,lowInput,sources,finish);
		change.down(bed,bed.end,lowBed,sources,finish);
		change.down(hits,split.ready,lowHits,frames,finish);
		phase.run(bed,lowBed,onset,frames,finish);
		for (size_t i=0;i<stages.size();i++) {
			auto &signal=i?stages[i-1].out:phase.out;
			// Extrapolate between pairs. Recombine hits only before
			// the last short and long corrections, against the full mix.
			bool join=i==stages.size()-2;
			bool predict=i>=2 && !(i%2) && i<stages.size()-1;
			const Samples *other=join?&lowHits:predict?(i==2?&phase.out:&stages[i-3].out):nullptr;
			stages[i].run(i>=stages.size()-2?lowInput:lowBed,signal,phase,
			              join?Window::join:predict?Window::predict:Window::plain,other,frames,finish);
		}
		change.up(stages.back().out,wide,length,finish && stages.back().out.end==frames);
		treble->run(input,wide,onset,length,finish);
		onset.drop(llround(treble->y/scale)-rate/5);
		closing[0].run(input,treble->out,phase,Window::plain,nullptr,length,finish,factor);
		closing[1].run(input,closing[0].out,phase,Window::plain,nullptr,length,finish,factor);
		auto &out=closing[1].out;
		if (!envelope) return out.end;
		envelope->run(bed,out,hits,scale,rate,length,finish);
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
		const Samples &signal=pipeline?pipeline->closing[1].out:input;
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
	      scale(pitch/tempo),sinc(pitch),input(ch*int(windowSize(rate,.08)*(12+12/scale))) {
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
