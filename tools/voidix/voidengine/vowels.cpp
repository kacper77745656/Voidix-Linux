#include "pitch.h"
#include "meter.h"
#include <cassert>
#include <complex>
#include <cstdio>
#include <string>

using ve::Audio;
constexpr double tau=6.283185307179586;
constexpr int rate=48000;

struct Vowel { double first, second, third; };

static double shape(double hz, Vowel v)
{
	auto bell=[&](double center, double width) {
		double t=(hz-center)/width;
		return exp(-.5*t*t);
	};
	return 1+5*bell(v.first,150)+4*bell(v.second,205)+2.5*bell(v.third,250);
}

static Audio synth(double f0,Vowel v)
{
	Audio x(rate);
	for (int i=0;i<rate;i++) {
		double phase=tau*f0*i/rate;
		for (int k=1;k*f0<=6500;k++)
			x[i]+=.050/k*shape(k*f0,v)*sin(k*phase);
	}
	return x;
}

// Compare the output partial amplitudes with an analytic
// target that moves the fundamental while retaining all three resonances.
// Fit one global level, so attenuation alone cannot improve the score.
static double error(const Audio &x, double hz, Vowel v)
{
	double sum=0, squares=0;
	int count=0;
	for (int k=1;k*hz<=3900;k++) {
		std::complex<double> dot=0;
		for (int i=0;i<rate/2;i++) {
			double w=1-cos(tau*2*i/rate);
			dot+=w*x[i+rate/4]*std::polar(1.,tau*k*hz*i/rate);
		}
		double amp=4*std::abs(dot)/rate;
		double db=20*log10(amp*k/(.05*shape(k*hz,v)));
		sum+=db;
		squares+=db*db;
		count++;
	}
	return sqrt(squares/count-pow(sum/count,2));
}

// Use the raw tap so the final peak guard cannot mask spillover.
static void spill(double pitch)
{
	Audio hiss(rate), string(rate), chord(rate), stack(2*rate);
	unsigned random=421;
	double previous=0;
	for (int i=0;i<rate;i++) {
		random=1664525u*random+1013904223u;
		double noise=double(random>>16)/32768-1;
		hiss[i]=.15*(noise-previous);
		previous=noise;
		double t=double(i)/rate;
		for (int k=1;k<=30;k++)
			string[i]+=.2/k*sin(k*2.1)*sin(tau*147*k*t)*exp(-t*(2+.21*k));
		// A perfect fifth and a bright octave stop create an apparent
		// harmonic series with strong peaks on every fourth partial.
		for (int k=1;k<=12;k++) {
			double phase=tau*215*k*t;
			chord[i]+=.12/k*(sin(phase+.3*k)+.35*sin(1.5*phase+.3*k));
			if (4*215*k<=9500) chord[i]+=.12*.8/k*sin(4*phase+.3*k);
		}
	}
	double notes[]={147,185,220};
	for (int j=0;j<3;j++) {
		auto voice=synth(notes[j],{730,1340,2600});
		for (int i=0;i<rate;i++) {
			stack[2*i]+=voice[i]*(1-.35*j);
			stack[2*i+1]+=voice[i]*(.3+.35*j);
		}
	}
	auto compare=[&](const Audio &x, int channels) {
		auto off=ve::renderRaw(x,channels,rate,pitch,1,ve::Method::spectral);
		auto on=ve::renderRaw(x,channels,rate,pitch,1,ve::Method::spectral,true);
		double delta=0, power=0;
		for (size_t i=0;i<x.size();i++) {
			delta+=pow(double(on[i])-off[i],2);
			power+=off[i]*off[i];
		}
		return sqrt(delta/power);
	};
	double h=compare(hiss,1), g=compare(string,1), c=compare(chord,1), v=compare(stack,2);
	assert(h<.002 && g<.02 && c<.01 && v<.02);
	printf("Relative RMS change, hiss %.6f, string %.6f, chord %.6f, stack %.6f\n",h,g,c,v);
}

static void routing()
{
	auto m=ve::Method::spectral;
	auto x=synth(188,{780,1420,2700});
	assert(ve::render(x,1,rate,1,1,m,true)==x);
	for (double p:{.5,1.,2.}) {
		assert(ve::render(x,1,rate,p,p,m,true)==ve::render(x,1,rate,p,p,m));
		assert(ve::render(x,1,rate,1,p,m,true)==ve::render(x,1,rate,1,p,m));
	}
	for (int r:{8000,44100,48000,96000,192000}) {
		Audio silence(67);
		assert(ve::render(silence,1,r,1.2,1,m,true)==silence);
		Audio stereo;
		for (int i=0;i<r/6;i++) {
			float v=x[int(double(i)*rate/r)]*4;
			stereo.push_back(v);
			stereo.push_back(-v);
		}
		auto y=ve::render(stereo,2,r,1.2,.75,m,true);
		assert(y.size()==size_t(2*lround((r/6)/.75)));
		for (size_t i=0;i<y.size();i+=2) assert(std::abs(y[i]+y[i+1])<1e-6);
		assert(ve::peak4(y)<=-1);
	}
}

int main(int argc, char **argv)
{
	bool full=argc==2 && std::string(argv[1])=="--full";
	if (argc!=1 && !full) return 1;
	routing();
	for (int st:{-3,3}) spill(exp2(st/12.));
	Vowel vowels[]={{780,1420,2700},{380,2200,2950},{530,980,2440}};
	for (int st:{-7,-3,-1,1,3,7}) {
		if (!full && std::abs(st)!=3) continue;
		double p=exp2(st/12.), before=0, after=0;
		int count=0;
		for (double f0:{124.,188.,272.}) for (auto v:vowels) {
			if (!full && f0!=188) continue;
			auto x=synth(f0,v);
			auto m=ve::Method::spectral;
			double off=error(ve::renderRaw(x,1,rate,p,1,m),f0*p,v);
			double on=error(ve::renderRaw(x,1,rate,p,1,m,true),f0*p,v);
			// Single cases near one semitone change little either way.
			assert(on<1.15*off);
			before+=off;
			after+=on;
			count++;
		}
		printf("Vowels %+d, harmonic envelope RMS %.3f to %.3f dB (%d cases)\n",
		       st,before/count,after/count,count);
		assert(after<.7*before);
	}
}
