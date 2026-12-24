// Synthetic fixtures from VoidEngine.md. Run separately from the fast checks.
#include "pitch.h"
#include "distance.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <complex>
#include <cstdio>
#include <string>
#include <signalsmith-linear/fft.h>

using ve::Audio;
using ve::Method;
using std::vector;
constexpr int rate=48000, sizeFFT=65536;
constexpr double tau=6.283185307179586;

static double moving(double t)
{
	return .0009*sin(tau*5*t)+.004*sin(tau*1.78*t);
}

struct Partial { double frequency, amplitude, phase; };

static vector<Partial> notes(bool chord)
{
	vector<Partial> parts;
	if (chord) {
		int j=0;
		for (double hz:{110.,164.81,220.,261.63,329.63,493.88}) {
			for (int k=1;k<=7;k++) parts.push_back({hz*k,.12/k,.1*k*j});
			j++;
		}
	} else {
		for (int k=1;k<=26;k++) {
			double hz=188.*k;
			parts.push_back({hz,.46/k+.18*exp(-.5*pow((hz-800)/180,2))
			                       +.11*exp(-.5*pow((hz-2100)/250,2)),0});
		}
	}
	return parts;
}

static Audio synth(const vector<Partial> &parts, bool vibrato)
{
	Audio x(3*rate);
	for (int i=0;i<3*rate;i++) {
		double t=double(i)/rate, u=t+(vibrato?moving(t):0), sum=0;
		for (auto p:parts) sum+=p.amplitude*sin(tau*p.frequency*u+p.phase);
		x[i]=.5*sum;
	}
	return x;
}

// Cache the inverse vibrato map. Only a single global lag is fitted.
// The limit in Hz selects only the band below the treble stage.
static double stray(const Audio &x, const vector<Partial> &parts, double pitch, bool vibrato, double limit=rate/2)
{
	signalsmith::linear::RealFFT<double> fft(sizeFFT);
	vector<double> block(sizeFFT), position(sizeFFT), window(sizeFFT);
	vector<std::complex<double>> spectrum(sizeFFT/2);
	vector<bool> expected(sizeFFT/2);
	for (int k=1;k<sizeFFT/2;k++)
		for (auto p:parts) if (std::abs(double(k)*rate/sizeFFT-p.frequency*pitch)<=4)
			expected[k]=true;
	for (int i=0;i<sizeFFT;i++) {
		double t=1.5+double(i-sizeFFT/2)/rate, u=t;
		if (vibrato) for (int j=0;j<15;j++) u=t-moving(u);
		position[i]=rate*u;
		window[i]=.5-.5*cos(tau*i/sizeFFT);
	}
	double best=1;
	int span=vibrato?24:0;
	for (int lag=-span;lag<=span;lag++) {
		for (int i=0;i<sizeFFT;i++) {
			int j=int(position[i])+lag*48;
			double f=position[i]-int(position[i]);
			double a=x[j-1],b=x[j],c=x[j+1],d=x[j+2];
			block[i]=window[i]*(b+.5*f*(c-a+f*(2*a-5*b+4*c-d+f*(3*(b-c)+d-a))));
		}
		fft.fft(block.data(),spectrum.data());
		double total=0, outside=0;
		for (int k=1;k<sizeFFT/2 && k*double(rate)/sizeFFT<limit;k++) {
			double power=std::norm(spectrum[k]);
			total+=power;
			if (!expected[k]) outside+=power;
		}
		assert(total>0 && std::isfinite(total));
		best=std::min(best,outside/total);
	}
	return best*100;
}

// Sustained chord in the mid channel, rapid hits in the side channel.
// Measure the processed hits directly without subtracting two renders.
static void hits(const Audio &chord, double pitch)
{
	Audio x(2*rate);
	for (int i=0;i<rate;i++) x[2*i]=x[2*i+1]=chord[i];
	vector<int> marks;
	for (int i=5000;i<43000;i+=7433) for (int offset:{0,811,1937}) {
		int j=i+offset;
		marks.push_back(j);
		x[2*j]+=.35;
		x[2*j+1]-=.35;
	}
	auto y=ve::render(x,2,rate,pitch,1,Method::spectral);
	double total=0, near=0, weakest=1;
	int worst=0;
	for (int i=0;i<rate;i++) {
		double v=(y[2*i]-y[2*i+1])*.5;
		total+=v*v;
	}
	for (int j:marks) {
		double peak=0;
		int at=0;
		for (int i=j-350;i<=j+350;i++) {
			double v=(y[2*i]-y[2*i+1])*.5;
			if (std::abs(v)>peak) { peak=std::abs(v); at=i; }
			if (std::abs(i-j)<=144) near+=v*v;
		}
		weakest=std::min(weakest,peak);
		worst=std::max(worst,std::abs(at-j));
	}
	assert(near>total*.93 && weakest>.12 && worst<=1);
	printf("Hits %.4f%% inside 3 ms, worst %d frames, weakest peak %.4f\n",100*near/total,worst,weakest);
}

// Compare the recombined sound with a linked pitch shift around each
// onset. A click in the side channel alone misses cancellation in a mix.
static void mixed(const Audio &chord, int semitones)
{
	double pitch=exp2(semitones/12.);
	Audio x(rate*2);
	for (int i=0;i<rate;i++) {
		x[2*i]=.7*chord[i];
		x[2*i+1]=.5*chord[i];
	}
	vector<int> centers;
	unsigned seed=17;
	for (int at=4800;at<42000;at+=6101) {
		for (int dt=-1440;dt<=1440;dt+=480) centers.push_back(at+dt);
		for (int i=0;i<4800;i++) {
			seed=1664525u*seed+1013904223u;
			double tick=(double(seed>>16)/32768-1)*exp(-i/140.);
			double t=double(i)/rate;
			double body=sin(tau*(130*t+1.2*(1-exp(-t*140))))*exp(-t*48);
			x[2*(at+i)]+=.23*tick+.27*body;
			x[2*(at+i)+1]+=.31*tick+.21*body;
		}
	}
	auto y=ve::renderRaw(x,2,rate,pitch,1,Method::spectral);
	auto ref=ve::renderRaw(x,2,rate,pitch,pitch,Method::spectral);
	auto error=ve::spectralDistance(y,ref,pitch,0,4096,centers);
	printf("Mixed hits %+d, long-window distance x100 %.4f\n",semitones,error.mean);
	assert(error.mean<5.);
}

// Repeated high-frequency noise bursts over a moving voice. A 1 ms energy
// peak is more meaningful here than the tallest individual sample.
static void bursts(const Audio &voice, double pitch)
{
	Audio x(2*rate);
	for (int i=0;i<rate;i++) x[2*i]=x[2*i+1]=voice[i];
	vector<int> marks;
	unsigned seed=123;
	for (int j=3600;j<44000;j+=1297) {
		marks.push_back(j);
		double last=0;
		for (int i=0;i<480;i++) {
			seed=1664525u*seed+1013904223u;
			double value=double(seed>>16)/32768-1;
			double v=.25*(value-last)*exp(-i/72.);
			x[2*(j+i)]+=v;
			x[2*(j+i)+1]-=v;
			last=value;
		}
	}
	auto y=ve::render(x,2,rate,pitch,1,Method::spectral);
	vector<double> energy(rate+1);
	for (int i=0;i<rate;i++) {
		double v=.5*(y[2*i]-y[2*i+1]);
		energy[i+1]=energy[i]+v*v;
	}
	int worst=0;
	double near=0, early=0;
	for (int j:marks) {
		int at=j;
		for (int t=j-480;t<=j+480;t++)
			if (energy[t+48]-energy[t]>energy[at+48]-energy[at]) at=t;
		worst=std::max(worst,std::abs(at-j));
		near+=energy[j+288]-energy[j-48];
		early+=energy[j-48]-energy[j-480];
	}
	assert(near>.98*energy.back() && early<.015*energy.back() && worst<=24);
	printf("Bursts %.3f%% near, %.3f%% early, worst %d frames\n",
	       100*near/energy.back(),100*early/energy.back(),worst);
}

// Two panned voices with opposite glides cross at one second. Invert their
// known pan matrix before measuring each trajectory, including the unison.
static double crossing(int semitones, double hz, double slope, double pan,
                       double offset, int frames=2*rate)
{
	double pitch=exp2(semitones/12.);
	auto phase=[=](int i,int side) {
		double t=double(i)/rate-double(frames)/(2*rate);
		return tau*(hz*t+(side?1:-1)*slope*t*t)+side*offset;
	};
	Audio x(frames*2);
	for (int i=0;i<frames;i++) for (int c=0;c<2;c++) {
		double v=0;
		for (int k=1;k<=8;k++) v+=.18/k*sin(k*phase(i,c));
		x[2*i+c]+=v;
		x[2*i+1-c]+=pan*v;
	}
	auto y=ve::render(x,2,rate,pitch,1,Method::spectral);
	double worst=0;
	for (int c=0;c<2;c++) for (int center=4800;center<=frames-4800;center+=480) {
		std::complex<double> sum=0;
		for (int j=-1200;j<1200;j++) {
			int i=center+j;
			double v=(y[2*i+c]-pan*y[2*i+1-c])/(1-pan*pan);
			double w=1+cos(tau*j/2400);
			sum+=v*w*std::polar(1.,pitch*phase(i,c));
		}
		double amplitude=std::abs(sum)/1200;
		assert(amplitude>0 && std::isfinite(amplitude));
		worst=std::max(worst,std::abs(20*log10(amplitude/.18)));
	}
	return worst;
}

// Whether one crossing dips depends on the phases at unison, so any single
// case is luck. Judge many: speeds, pans, lengths and phases.
static void crossings(bool full)
{
	vector<double> all;
	for (int st:{-3,-1,1,3}) {
		size_t first=all.size();
		for (double offset=0;offset<tau;offset+=full?.35:1.6) {
			all.push_back(crossing(st,240,60,.25,offset));
			all.push_back(crossing(st,185,35,.1,offset));
			all.push_back(crossing(st,330,90,.35,offset));
			all.push_back(crossing(st,215,45,.18,offset,rate));
			all.push_back(crossing(st,290,80,.3,offset,rate));
			all.push_back(crossing(st,380,105,.45,offset,rate));
		}
		printf("Crossings %+d, worst %.2f dB\n",st,*std::max_element(all.begin()+first,all.end()));
	}
	double mean=0;
	int dips=0;
	for (double v:all) { mean+=v/all.size(); dips+=v>2.5; }
	printf("Crossings, mean worst error %.2f dB, %d of %zu above 2.5 dB\n",mean,dips,all.size());
	assert(mean<1 && dips<=.03*all.size());
}

// Stray energy of held chords. One chord is luck as well.
static void chords()
{
	const double roots[][6]={{110,164.81,220,261.63,329.63,493.88},{130.81,196,261.63,329.63,392,587.33},
		{98,146.83,196,246.94,293.66,440},{87.31,174.61,220,261.63,349.23,523.25},
		{123.47,185,246.94,293.66,369.99,554.37},{146.83,220,293.66,349.23,440,659.26},
		{103.83,155.56,207.65,261.63,311.13,466.16},{116.54,174.61,233.08,277.18,349.23,698.46}};
	double total=0;
	for (int st:{-3,-1,1,3}) {
		double mean=0;
		for (auto &chord:roots) {
			vector<Partial> parts;
			for (int j=0;j<6;j++) for (int k=1;k<=7;k++) parts.push_back({chord[j]*k,.12/k,.1*k*j+.7*j*j});
			double p=exp2(st/12.);
			mean+=stray(ve::render(synth(parts,false),1,rate,p,1,Method::spectral),parts,p,false)/8;
		}
		printf("Eight chords %+d, stray %.3f%%\n",st,mean);
		assert(mean<3);
		total+=mean/4;
	}
	printf("Eight chords, mean %.3f%%\n",total);
	assert(total<1.9);
}

int main(int argc, char **argv)
{
	bool full=argc==2 && std::string(argv[1])=="--full";
	if (argc!=1 && !full) return 1;
	crossings(full);
	chords();
	for (bool chord:{false,true}) {
		auto parts=notes(chord);
		auto x=synth(parts,!chord);
		if (chord) for (int st:{-3,-1,1,3}) mixed(x,st);
		double total=0, below=0;
		printf("%s",chord?"Chord":"Vibrato");
		for (int st:{-7,-3,-1,1,3,7}) {
			double p=exp2(st/12.);
			auto y=ve::render(x,1,rate,p,1,Method::spectral);
			// A low error alone could reward dropping a chord tone.
			// Check the six fundamentals against the input amplitude.
			if (chord) for (size_t j=0;j<parts.size();j+=7) {
				std::complex<double> amplitude=0;
				for (int i=rate;i<2*rate;i++) {
					double w=1-cos(tau*i/rate);
					amplitude+=w*y[i]*std::polar(1.,tau*i*parts[j].frequency*p/rate);
				}
				assert(2*std::abs(amplitude)/rate>.025);
			}
			double error=stray(y,parts,p,!chord);
			printf(" %+d %.4f",st,error);
			// The treble follows the output clock within 5 ms at small
			// shifts, so its vibrato can lead or lag a little. The band
			// below stays exact.
			if (!chord && std::abs(st)==3) assert(error<1.5);
			total+=error;
			if (!chord) {
				double low=stray(y,parts,p,true,600*p);
				if (std::abs(st)==3) assert(low<.115);
				below+=low;
			}
		}
		printf(" mean %.4f%%\n",total/6);
		if (!chord) assert(total/6<1.5);
		if (!chord) {
			printf("Vibrato below the treble, mean %.4f%%\n",below/6);
			assert(below/6<.20);
		}
		for (int st:{-3,3}) {
			if (chord) hits(x,exp2(st/12.));
			else bursts(x,exp2(st/12.));
		}
	}
}
