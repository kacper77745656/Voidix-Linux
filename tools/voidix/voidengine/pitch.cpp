#include "pitch.h"
#include "meter.h"
#include "formants.h"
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
			sum[0]+=weight*x[(first+k)*channels];
			if (channels==2) sum[1]+=weight*x[(first+k)*2+1];
		}
		for (int c=0;c<channels;c++) out[i*channels+c]=sum[c];
	}
	return out;
}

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

using Complex=std::complex<double>;

static int windowSize(int rate, double seconds)
{
	int size=1;
	while (size<rate*seconds) size*=2;
	return size;
}

static void analyse(const Audio &x, int channels, int center, const vector<double> &window,
                    signalsmith::linear::RealFFT<double> &fft, vector<double> &block,
                    vector<Complex> &spectrum, vector<double> &power)
{
	int size=window.size(), bins=size/2, n=x.size()/channels;
	std::fill(power.begin(),power.end(),0.);
	for (int c=0;c<channels;c++) {
		for (int j=0;j<size;j++) {
			int t=center+j-bins;
			block[j]=t>=0 && t<n?window[j]*x[t*channels+c]:0;
		}
		auto s=&spectrum[c*bins];
		fft.fft(block.data(),s);
		for (int k=0;k<bins;k++) power[k]+=std::norm(s[k]);
	}
}

// Use short windows to isolate new energy at an onset. Subtract exactly
// the component we move so a second copy cannot survive in the sustain.
static Audio splitAttacks(Audio &bed, int channels, int rate, double scale, int length)
{
	Audio hits(length*channels);
	int n=bed.size()/channels, size=windowSize(rate,.008);
	int bins=size/2, hop=size/8;
	signalsmith::linear::RealFFT<double> fft(size);
	vector<double> w(size), block(size), power(bins), background(bins);
	vector<Complex> spectrum(channels*bins);
	for (int j=0;j<size;j++) w[j]=.5-.5*cos(tau*j/size);
	auto marks=attacks(bed,channels,rate,true);
	if (marks.empty()) return hits;
	Audio original=bed;
	for (size_t i=0;i<marks.size();i++) {
		int mark=marks[i], target=lround(mark*scale);
		std::fill(background.begin(),background.end(),0.);
		for (int j=0;j<4;j++) {
			analyse(original,channels,mark-bins-j*hop,w,fft,block,spectrum,power);
			for (int k=0;k<bins;k++) background[k]+=.25*power[k];
		}
		for (int offset=-bins+hop;offset<2*size;offset+=hop) {
			analyse(original,channels,mark+offset,w,fft,block,spectrum,power);
			double fade=offset<=bins?1:.5+.5*cos(tau*(offset-bins)/(3*size));
			for (int k=0;k<bins;k++) {
				double mask=fade*std::max(0.,1-1.5*background[k]/(power[k]+1e-20));
				for (int c=0;c<channels;c++) spectrum[c*bins+k]*=mask;
			}
			for (int c=0;c<channels;c++) {
				fft.ifft(&spectrum[c*bins],block.data());
				for (int j=0;j<size;j++) {
					int dt=offset+j-bins, t=mark+dt, dest=target+dt;
					if (t<0 || t>=n) continue;
					// Crossfade adjacent extractions on the source clock.
					// Eight overlapping Hann pairs sum to three.
					double share=1;
					if (i && dt<0) share=std::clamp((2*t-marks[i-1]-mark)/double(bins)+.5,0.,1.);
					if (i+1<marks.size() && dt>0) share=std::clamp((mark+marks[i+1]-2*t)/double(bins)+.5,0.,1.);
					double v=share*block[j]*w[j]/(3*size);
					bed[t*channels+c]-=v;
					if (dest>=0 && dest<length) hits[dest*channels+c]+=v;
				}
			}
		}
	}
	return hits;
}

static Audio spectral(const Audio &x, int channels, int rate, double scale, int length, int size, int hop,
                      vector<double> &stabilityByHop)
{
	// Identity phase locking. Advance one rotation per spectral peak and
	// apply it to its whole neighbourhood on both channels.
	int bins=size/2, n=x.size()/channels;
	signalsmith::linear::RealFFT<double> fft(size);
	vector<double> window(size), block(size), energy(bins), weight(length);
	vector<Complex> current(channels*bins), previous(channels*bins), shifted(bins);
	vector<Complex> rotation(bins,1.), next(bins);
	vector<int> peaks;
	vector<double> sum(length*channels);
	for (int j=0;j<size;j++) {
		double f=(j-bins)/(size*.46);
		if (std::abs(f)<.5) window[j]=.5+.5*cos(tau*f);
	}
	// Both centred windows share the FFT grid and phase history.
	// Match their overlap with the short synthesis window at unity.
	vector<double> longer(size);
	vector<Complex> bass(bins*channels);
	int low=std::min(bins,int(850.*size/rate));
	vector<double> past(low);
	double stability=0;
	double norm=0, overlap=0;
	for (int j=0;j<size;j++) {
		longer[j]=.5-.5*cos(tau*j/size);
		norm+=window[j]*window[j];
		overlap+=window[j]*longer[j];
	}
	for (double &v:longer) v*=norm/overlap;
	auto marks=attacks(x,channels,rate);
	int last=0;
	for (int y=0;y<length+bins;y+=hop) {
		int center=lround(y/scale), delta=center-last;
		std::fill(energy.begin(),energy.end(),0.);
		for (int c=0;c<channels;c++) {
			for (int j=0;j<size;j++) {
				int t=center+j-bins;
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
		stabilityByHop.push_back(stability);
		for (int c=0;c<channels;c++) {
			for (int j=0;j<size;j++) {
				int t=center+j-bins;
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

struct Refinement { double magnitude, bass, treble; };

// One stereo-linked magnitude projection. The original spectrum is sampled
// on the same time map as synthesis, but at an independent resolution.
static void refine(Audio &out, const Audio &in, int channels, double scale, int size,
                   int phaseHop, const vector<double> &stabilityByHop,
                   int rate, Refinement strength)
{
	int bins=size/2, hop=size/4, length=out.size()/channels;
	signalsmith::linear::RealFFT<double> fft(size);
	vector<double> window(size), block(size), weight(length), sum(out.size());
	vector<double> power(bins), target(bins);
	vector<Complex> spectrum(bins*channels), source(bins*channels);
	for (int j=0;j<size;j++) window[j]=.5-.5*cos(tau*j/size);
	// Use the same crossover in Hz as the two analysis windows. A
	// stronger early projection helps separate overlapping fundamentals.
	vector<double> direction;
	if (channels==2 && (strength.bass || strength.treble)) {
		direction.resize(bins);
		for (int k=1;k<bins;k++) {
			double bass=std::clamp((850.-double(k)*rate/size)/180.,0.,1.);
			direction[k]=strength.treble+bass*(strength.bass-strength.treble);
		}
	}
	for (int y=0;y<length+bins;y+=hop) {
		analyse(in,channels,lround(y/scale),window,fft,block,source,target);
		analyse(out,channels,y,window,fft,block,spectrum,power);
		// Do not force the original interference pattern onto transposed
		// stationary partials. Their relative phase must be free to drift.
		double steady=stabilityByHop[y/phaseHop];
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
			for (int j=std::max(0,bins-y);j<std::min(size,length+bins-y);j++) {
				int t=y+j-bins;
				sum[t*channels+c]+=block[j]*window[j]/size;
				if (!c) weight[t]+=window[j]*window[j];
			}
		}
	}
	for (int i=0;i<length;i++) for (int c=0;c<channels;c++)
		out[i*channels+c]=sum[i*channels+c]/weight[i];
}

// Estimate and apply the envelope on the sustain only. Add just the
// difference to the refined mix so zero correction is a bit-exact bypass.
static void preserveFormants(Audio &out, const Audio &bed, const Audio &sustain,
                             int channels, int rate, double pitch, double scale,
                             int size, Audio &delta)
{
	int bins=size/2, hop=size/8, length=out.size()/channels;
	Formants voice(rate,size,pitch);
	signalsmith::linear::RealFFT<double> fft(size);
	vector<double> window(size), block(size), power(bins);
	vector<Complex> spectrum(bins*channels);
	// Reuse the last extrapolation buffer. Eight overlapping pairs
	// of Hann windows sum to three.
	std::fill(delta.begin(),delta.end(),0.f);
	for (int i=0;i<size;i++) window[i]=.5-.5*cos(tau*i/size);
	for (int y=0;y<length+bins;y+=hop) {
		analyse(bed,channels,lround(y/scale),window,fft,block,spectrum,power);
		if (!voice.update(power,hop/(scale*rate))) continue;
		analyse(sustain,channels,y,window,fft,block,spectrum,power);
		for (int k=0;k<bins;k++) {
			double diff=voice.gain(k)-1;
			for (int c=0;c<channels;c++) spectrum[c*bins+k]*=diff;
		}
		for (int c=0;c<channels;c++) {
			fft.ifft(&spectrum[c*bins],block.data());
			for (int j=std::max(0,bins-y);j<std::min(size,length+bins-y);j++)
				delta[(y+j-bins)*channels+c]+=block[j]*window[j]/(3*size);
		}
	}
	for (size_t i=0;i<out.size();i++) out[i]+=delta[i];
}

Audio renderRaw(const Audio &input, int channels, int rate, double pitch, double speed,
                Method method, bool keepFormants)
{
	if (channels<1 || channels>2 || rate<8000 || rate>192000 || input.size()%channels ||
	    input.size()>size_t(15*rate*channels) || !(pitch>=.5 && pitch<=2 && speed>=.5 && speed<=2))
		throw std::invalid_argument("Invalid format, ratio or excerpt over 15 seconds");
	if (input.empty() || (pitch==1 && speed==1)) return input;
	int n=input.size()/channels, frames=lround(n/speed);
	if (pitch==speed) return resample(input,channels,pitch,frames);
	double scale=pitch/speed;
	int length=std::max(1L,lround(n*scale));
	Audio middle;
	if (method==Method::waveform) middle=waveform(input,channels,rate,scale,length);
	else {
		Audio bed=input;
		auto hits=splitAttacks(bed,channels,rate,scale,length);
		int size=windowSize(rate,.08), hop=int(size/32*std::min(1.,scale));
		vector<double> stability;
		middle=spectral(bed,channels,rate,scale,length,size,hop,stability);
		// Start with shorter windows to follow moving harmonics. Then
		// resolve nearby partials while retaining the short texture pass.
		Audio previous=middle;
		constexpr int passes=6;
		for (int pass=0;pass<passes;pass++) {
			if (pass) {
				for (size_t i=0;i<middle.size();i++) {
					double v=middle[i];
					middle[i]+=.75*(v-previous[i]);
					previous[i]=v;
				}
			}
			// Relax the bass constraint as the voices separate. Keep
			// upper partials anchored throughout to limit pre-echo.
			Refinement strength{1.,.32*(1-.1*pass),.16};
			refine(middle,bed,channels,scale,pass<2?size/2:size,hop,stability,rate,strength);
			// At the join, the hit and sustain can reinforce or cancel
			// each other. Compare their sum with the original input in
			// the last short and long projections.
			bool join=pass==passes-1;
			if (join) for (size_t i=0;i<middle.size();i++) middle[i]+=hits[i];
			refine(middle,join?input:bed,channels,scale,size/4,hop,stability,rate,strength);
		}
		// The source is a closer long-window target near unity stretch.
		// Taper to half a step by three semitones of stretch, where a
		// full correction increased short-window error. Leave pan alone.
		double amount=std::max(.5,1-2*std::abs(std::log2(scale)));
		refine(middle,input,channels,scale,size,hop,stability,rate,{amount,0,0});
		if (keepFormants && pitch!=1) {
			// Reuse the hit buffer for the residual after refinement.
			for (size_t i=0;i<middle.size();i++) hits[i]=middle[i]-hits[i];
			preserveFormants(middle,bed,hits,channels,rate,pitch,scale,size/2,previous);
		}
	}
	if (pitch==1) return middle;
	return resample(middle,channels,pitch,frames);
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
