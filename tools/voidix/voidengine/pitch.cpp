#include "pitch.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <stdexcept>
#include <signalsmith-linear/fft.h>

namespace ve {
using std::vector;
constexpr double tau = 6.283185307179586;

static Audio resample(const Audio &x, int channels, double pitch, int frames)
{
	// Symmetric Blackman-Harris sinc. Widen the kernel when reducing bandwidth.
	constexpr int phases=1024;
	int radius=int(ceil(96*std::max(1.,pitch))), taps=2*radius;
	double cutoff=.96/std::max(1.,pitch);
	vector<double> table((phases+1)*taps);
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
	Audio out(frames*channels);
	int n=x.size()/channels;
	for (int i=0;i<frames;i++) {
		double pos=i*pitch;
		int first=int(pos)-radius+1;
		double phase=(pos-int(pos))*phases;
		const double *a=&table[int(phase)*taps];
		double f=phase-int(phase), sum[2]={};
		for (int k=std::max(0,-first);k<std::min(taps,n-first);k++) {
			double weight=a[k]+f*(a[k+taps]-a[k]);
			for (int c=0;c<channels;c++) sum[c]+=weight*x[(first+k)*channels+c];
		}
		for (int c=0;c<channels;c++) out[i*channels+c]=sum[c];
	}
	return out;
}

// Locate sharp attacks with a short high-frequency energy detector. Keep the
// original samples around an attack together, including the quieter channel.
static vector<int> attacks(const Audio &x, int channels, int rate)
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
		if (energy>12*mean+block*1e-6 && (marks.empty() || at-marks.back()>rate/30))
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

using Complex=std::complex<double>;
static Audio spectral(const Audio &x, int channels, int rate, double scale, int length)
{
	// Identity phase locking. Advance one rotation per spectral peak and
	// apply it to its whole neighbourhood on both channels.
	int size=1;
	while (size<rate*.04) size*=2;
	int bins=size/2, hop=int(bins/4*std::min(1.,scale)), n=x.size()/channels;
	signalsmith::linear::RealFFT<double> fft(size);
	vector<double> window(size), block(size), energy(bins), weight(length);
	vector<Complex> current(channels*bins), previous(channels*bins), shifted(bins);
	vector<Complex> rotation(bins,1.), next(bins);
	vector<int> peaks;
	vector<double> sum(length*channels);
	for (int j=0;j<size;j++) window[j]=.5-.5*cos(tau*j/size);
	auto marks=attacks(x,channels,rate);
	int last=0;
	for (int y=0;y<length+bins;y+=hop) {
		int center=lround(y/scale), delta=center-last;
		std::fill(energy.begin(),energy.end(),0.);
		for (int c=0;c<channels;c++) {
			for (int j=0;j<size;j++) {
				int t=center+j-bins;
				block[j]=(t>=0 && t<n)?window[j]*x[t*channels+c]:0;
			}
			auto spectrum=&current[c*bins];
			fft.fft(block.data(),spectrum);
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
			first=end;
		}
		// A sharp attack is spread across many bins with a common group
		// delay. Reposition just those bins together on the output clock.
		// Leave narrow harmonics on the phase trajectory above.
		auto mark=std::lower_bound(marks.begin(),marks.end(),center-bins);
		int delay=0;
		if (mark!=marks.end() && *mark<center+bins) {
			delay=int(lround(*mark*scale))-y-(*mark-center);
			Complex slope=std::polar(1.,-tau*(*mark-center+bins)/size);
			// The FFT shifts circularly. Discard coherent hits that belong
			// entirely outside this synthesis window instead of wrapping.
			bool inside=std::abs(int(lround(*mark*scale))-y)<bins;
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
			for (int j=std::max(0,bins-y);j<std::min(size,length+bins-y);j++) {
				int t=y+j-bins;
				sum[t*channels+c]+=block[j]*window[j]/size;
				if (!c) weight[t]+=window[j]*window[j];
			}
		}
		last=center;
		current.swap(previous);
		rotation.swap(next);
	}
	Audio out(length*channels);
	for (int i=0;i<length;i++) for (int c=0;c<channels;c++)
		out[i*channels+c]=sum[i*channels+c]/weight[i];
	return out;
}

Audio render(const Audio &input, int channels, int rate, double pitch, double speed, Method method)
{
	if (channels<1 || channels>2 || rate<8000 || rate>192000 || input.size()%channels ||
	    input.size()>size_t(15*rate*channels) || !(pitch>=.5 && pitch<=2 && speed>=.5 && speed<=2))
		throw std::invalid_argument("Invalid format, ratio or excerpt over 15 seconds");
	if (input.empty() || (pitch==1 && speed==1)) return input;
	int n=input.size()/channels, frames=lround(n/speed);
	if (pitch==speed) return resample(input,channels,pitch,frames);
	double scale=pitch/speed;
	int length=std::max(1L,lround(n*scale));
	auto stretch=method==Method::waveform?waveform:spectral;
	Audio middle=stretch(input,channels,rate,scale,length);
	if (pitch==1) return middle;
	return resample(middle,channels,pitch,frames);
}
}
