// Checks that quality.cpp misses: harmonics that stay in step through glides
// and note changes, the texture of chords, ringing tones, held notes under a
// melody and stereo width. Every signal
// is synthetic. The reference is the engine at tempo = pitch, a plain resample.
#include "pitch.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <complex>
#include <cstdio>
#include <signalsmith-linear/fft.h>

using ve::Audio;
using ve::Method;
using std::vector;
using Complex=std::complex<double>;
constexpr int rate=48000;
constexpr double tau=6.283185307179586;

static Audio shift(const Audio &x,double pitch,double tempo)
{
	return ve::renderRaw(x,2,rate,pitch,tempo,Method::spectral);
}

// Buzzing notes that follow each other without a gap, over steady partials.
static const double held[]={523.25,1046.5,1567.98,2093,3135.96,4186,6271.9};
static Audio melody(double level,bool pad)
{
	const double notes[]={110,146.8,130.8,164.8,123.5,98,174.6,138.6};
	int n=pad?6*rate:4*rate;
	Audio x(2*n);
	double phase=0;
	for (int i=0;i<n;i++) {
		double hz=notes[i/(rate/4)%8], sum=0;
		phase+=hz/rate;
		for (int h=1;h*hz<(pad?8000:12000);h++) sum+=pow(h,-.7)*cos(tau*h*phase);
		sum*=.012*level;
		if (pad) for (double q:held) sum+=.05*sqrt(held[0]/q)*sin(tau*q*i/rate+q);
		x[2*i]=x[2*i+1]=sum;
	}
	return x;
}

// Ripple at 70-400 Hz in the envelope of one band, relative to its mean in dB.
static double pulse(const Audio &x,double from,double to)
{
	int n=1;
	while (2*n<=int(x.size()/2)) n*=2;
	signalsmith::linear::RealFFT<double> fft(n);
	vector<double> a(n),b(n);
	vector<Complex> s(n/2),turned(n/2);
	for (int i=0;i<n;i++) a[i]=x[2*i];
	fft.fft(a.data(),s.data());
	for (int k=0;k<n/2;k++) {
		double hz=double(k)*rate/n;
		if (hz<from || hz>=to) s[k]=0;
		turned[k]=s[k]*Complex(0,-1);
	}
	fft.ifft(s.data(),a.data());
	fft.ifft(turned.data(),b.data());
	double mean=0, power=0;
	for (int i=0;i<n;i++) mean+=(a[i]=std::hypot(a[i],b[i]))/n;
	fft.fft(a.data(),s.data());
	for (int k=1;k<n/2;k++) {
		double hz=double(k)*rate/n;
		if (hz>=70 && hz<400) power+=2*std::norm(s[k]);
	}
	return 20*log10(sqrt(power)/n/mean);
}

// Three buzzing notes at once, panned apart. Rebuilding each partial keeps
// the pitch but flattens the texture between them, which sounds airy.
static void chord(int semitones)
{
	Audio x(8*rate);
	const double notes[]={220,277.6,329.1};
	for (int j=0;j<3;j++) for (int h=1;h*notes[j]<11000;h++) for (int i=0;i<4*rate;i++) {
		double v=.05/h*cos(tau*h*notes[j]*i/rate+j);
		x[2*i]+=v*(1-.25*j);
		x[2*i+1]+=v*(.5+.25*j);
	}
	double p=exp2(semitones/12.);
	auto y=shift(x,p,1), ref=shift(x,p,p);
	double low=pulse(y,2000,5000)-pulse(ref,2000,5000), high=pulse(y,5000,9000)-pulse(ref,5000,9000);
	printf("Chord %+d, texture %+.2f dB at 2-5 kHz, %+.2f dB at 5-9 kHz\n",semitones,low,high);
	assert(std::abs(low)<1.5 && std::abs(high)<1.5);
}

// Tones that ring on through the joins in the treble must not flutter.
static void ringing(int semitones)
{
	const double tones[]={1318.5,2657.6,3639.1,4857.6,7311};
	Audio x(8*rate);
	for (int i=0;i<4*rate;i++) {
		double sum=0;
		for (double hz:tones) sum+=.08*sin(tau*hz*i/rate+hz);
		x[2*i]=x[2*i+1]=sum*exp(-.5*i/rate);
	}
	double p=exp2(semitones/12.), worst=0;
	auto y=shift(x,p,1);
	constexpr int n=rate/50;
	for (double hz:tones) {
		double low=1e9, high=0;
		for (int t=rate;t+n<3*rate;t+=n/8) {
			Complex sum=0;
			for (int i=0;i<n;i++)
				sum+=(1-cos(tau*(i+.5)/n))*exp(.5*(t+i)/rate)*y[2*(t+i)]*std::polar(1.,-tau*hz*p*(t+i)/rate);
			low=std::min(low,std::abs(sum));
			high=std::max(high,std::abs(sum));
		}
		worst=std::max(worst,20*log10(high/low));
	}
	printf("Ringing tones %+d, level range %.2f dB\n",semitones,worst);
	assert(worst<1);
}

static void connected(const Audio &x,int semitones,double tempo)
{
	double p=exp2(semitones/12.);
	auto y=shift(x,p,tempo), ref=shift(x,p,p);
	double loss=pulse(y,2000,5000)-pulse(ref,2000,5000);
	printf("Connected notes %+d at %gx, pulse %+.2f dB\n",semitones,tempo,loss);
	assert(std::abs(loss)<1.5);
}

// The deepest dip of any held partial below its own median level.
static double dip(const Audio &x,double pitch)
{
	constexpr int n=rate/16;
	double worst=0;
	for (double hz:held) {
		vector<double> level;
		for (int t=rate;t+n<int(x.size()/2)-rate;t+=n/8) {
			Complex sum=0;
			for (int i=0;i<n;i++)
				sum+=(1-cos(tau*(i+.5)/n))*x[2*(t+i)]*std::polar(1.,-tau*hz*pitch*(t+i)/rate);
			level.push_back(std::abs(sum));
		}
		auto sorted=level;
		std::sort(sorted.begin(),sorted.end());
		for (double v:level) worst=std::min(worst,20*log10(v/sorted[sorted.size()/2]+1e-9));
	}
	return worst;
}

static void sustained(double level)
{
	double p=exp2(-3/12.);
	auto x=melody(level,true);
	double after=dip(shift(x,p,1),p), before=dip(shift(x,p,p),p);
	printf("Held notes, melody %.1f, worst dip %.2f dB, resampled %.2f\n",level,after,before);
	assert(after>before-1);
}

// A bright voice with vibrato. After the best common delay in each frame,
// compare the harmonics in one range with the exact shift.
static double vibrato(double hz,double cents,int semitones,double from,double to)
{
	double p=exp2(semitones/12.), depth=exp2(cents/1200)-1;
	auto cycles=[&](double t) { return hz*(t-depth/(tau*5.5)*cos(tau*5.5*t)); };
	int n=3*rate;
	Audio x(2*n);
	for (int i=0;i<n;i++) {
		double sum=0;
		for (int h=1;h*hz<12000;h++) sum+=cos(tau*h*cycles(double(i)/rate))/h;
		x[2*i]=x[2*i+1]=.12*sum;
	}
	auto y=shift(x,p,1);
	int window=lround(4*rate/(hz*p)), first=ceil(from/(hz*p)), last=to/(hz*p);
	double error=0, total=0;
	for (int t=rate/2;t+window<n-rate/2;t+=rate/50) {
		vector<Complex> z;
		for (int h=first;h<=last;h++) {
			Complex sum=0;
			for (int i=0;i<window;i++)
				sum+=(1-cos(tau*(i+.5)/window))*y[2*(t+i)]*std::polar(1.,-tau*h*p*cycles(double(t+i)/rate));
			z.push_back(sum);
		}
		double best=-1, delay=0;
		for (int j=0;j<4000;j++) {
			double sum=0;
			for (size_t h=0;h<z.size();h++) sum+=std::real(z[h]*std::polar(1.,-tau*(first+int(h))*j/4000));
			if (sum>best) { best=sum; delay=j/4000.; }
		}
		for (size_t h=0;h<z.size();h++) {
			error+=std::norm(z[h])*pow(std::arg(z[h]*std::polar(1.,-tau*(first+int(h))*delay)),2);
			total+=std::norm(z[h]);
		}
	}
	error=sqrt(error/total);
	printf("Vibrato %.0f Hz %+d, harmonics from %.0f Hz apart by %.3f rad\n",hz,semitones,from,error);
	return error;
}

// Side against mid energy in one band, in dB.
static double side(const Audio &x,double from,double to)
{
	int n=1;
	while (2*n<=int(x.size()/2)) n*=2;
	signalsmith::linear::RealFFT<double> fft(n);
	vector<double> a(n);
	vector<Complex> s(n/2);
	double power[2]={};
	for (int c=0;c<2;c++) {
		for (int i=0;i<n;i++) a[i]=x[2*i]+(c?-1:1)*x[2*i+1];
		fft.fft(a.data(),s.data());
		for (int k=1;k<n/2;k++) if (k*double(rate)/n>=from && k*double(rate)/n<to) power[c]+=std::norm(s[k]);
	}
	return 10*log10(power[1]/power[0]);
}

// Smooth noise shared by both channels, with a quieter independent part.
static void width(int semitones)
{
	double p=exp2(semitones/12.), mid=0, apart=0;
	unsigned seed=29;
	auto noise=[&]() {
		seed=1664525u*seed+1013904223u;
		return double(seed>>16)/32768-1;
	};
	Audio x(8*rate);
	for (size_t i=0;i<x.size();i+=2) {
		mid+=.02*(noise()-mid);
		apart+=.02*(noise()-apart);
		x[i]=.4*mid+.12*apart;
		x[i+1]=.4*mid-.12*apart;
	}
	auto y=shift(x,p,1), ref=shift(x,p,p);
	printf("Width %+d,",semitones);
	double worst=0;
	for (double hz:{500.,1000.,2000.,4000.,8000.}) {
		double change=side(y,hz,2*hz)-side(ref,hz,2*hz);
		printf(" %+.2f",change);
		worst=std::max(worst,std::abs(change));
	}
	puts(" dB per octave from 500 Hz");
	assert(worst<.5);
}

int main()
{
	auto tune=melody(1,false);
	for (int st:{-7,-3,-1,1,3}) connected(tune,st,1);
	connected(tune,-3,.75);
	for (double level:{.5,1.}) sustained(level);
	for (int st:{-3,3}) {
		chord(st);
		ringing(st);
		// Inside the treble, then across the join with the rebuilt band.
		assert(vibrato(250,60,st,3000,8000)<.3);
		assert(vibrato(125,35,st,3000,8000)<.3);
		assert(vibrato(250,60,st,700,2500)<.15);
		assert(vibrato(125,35,st,700,2500)<.15);
		width(st);
	}
	puts("Connected notes, chords, ringing tones, held notes, vibrato and stereo width passed");
}
