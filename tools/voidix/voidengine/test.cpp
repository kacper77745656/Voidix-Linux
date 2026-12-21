#include "pitch.h"
#include "meter.h"
#include <cassert>
#include <cstdio>
#include <algorithm>
#include <cmath>

using ve::Audio;
using ve::Method;
constexpr double tau=6.283185307179586;

static Audio tone(int rate, double hz)
{
	Audio x(rate);
	for (int i=0;i<rate;i++) x[i]=.45*sin(i*tau*hz/rate);
	return x;
}

static double pitch_error(const Audio &x, double expected)
{
	double first=0,last=0;
	int count=0;
	for (int i=12000;i<35000;i++) if (x[i]<0 && x[i+1]>=0) {
		last=i-x[i]/(x[i+1]-x[i]);
		if (!count++) first=last;
	}
	assert(count>10);
	return 1200*log2(48000*(count-1)/(last-first)/expected);
}

static void attacks(Method m, double ratio, double speed=1)
{
	Audio x(48000);
	int marks[]={7000,17121,28513,37079};
	for (int j:marks) x[j]=.8;
	auto y=ve::render(x,1,48000,ratio,speed,m);
	double total=0,near=0;
	for (float v:y) total+=v*v;
	for (int j:marks) {
		j=lround(j/speed);
		auto peak=std::max_element(y.begin()+j-144,y.begin()+j+145,[](float a,float b){
			return std::abs(a)<std::abs(b);
		});
		assert(std::abs(peak-y.begin()-j)<=1 && std::abs(*peak)>.2);
		for (int i=j-144;i<=j+144;i++) near+=y[i]*y[i];
	}
	assert(near>total*.99);
}

static void stereo(Method m, int rate)
{
	auto mono=tone(rate,311);
	mono.resize(rate/5+3);
	for (int sign:{1,-1,0}) {
		Audio x;
		for (float v:mono) { x.push_back(v); x.push_back(sign*v); }
		assert(ve::render(x,2,rate,1,1,m)==x);
		for (auto ratio:{.5,1.,1.189207115,2.}) for (auto speed:{.5,1.,2.}) {
			auto y=ve::render(x,2,rate,ratio,speed,m);
			assert(y.size()==size_t(2*lround(mono.size()/speed)));
			double power=0;
			for (size_t i=0;i<y.size();i+=2) {
				assert(std::isfinite(y[i]) && std::abs(y[i+1]-sign*y[i])<1e-6);
				power+=y[i]*y[i];
			}
			assert(power>.005*y.size());
		}
	}
}

static void vowel(Method m)
{
	Audio x(144000);
	double phase=0;
	for (int i=0;i<144000;i++) {
		double t=i/48000., v=0;
		phase+=tau*(180+6*sin(tau*5*t)+25*sin(tau*.8*t))/48000;
		for (int k=1;k<=26;k++) {
			double amplitude=.1/k+.05*exp(-.5*pow((180*k-800)/180.,2))
			                    +.035*exp(-.5*pow((180*k-2100)/250.,2));
			v+=amplitude*sin(k*phase);
		}
		x[i]=2.43*v;
	}
	auto y=ve::renderRaw(x,1,48000,exp2(3./12),1,m);
	int over=0, count=0;
	double sum=0,squares=0;
	for (int i=12000;i<132000;i++) over+=std::abs(y[i])>1;
	for (int start=12000;start<132000-1920;start+=240) {
		double power=0;
		for (int j=0;j<1920;j++) power+=y[start+j]*y[start+j]*(1-cos(tau*j/1920));
		double db=10*log10(power/1920);
		sum+=db;
		squares+=db*db;
		count++;
	}
	double sd=sqrt(squares/count-pow(sum/count,2));
	printf("Vowel +3 before headroom: %d over full scale, %.4f dB level variation\n",over,sd);
	assert(sd<.01);
	if (m==Method::waveform) assert(!over);
	else {
		double reduction=ve::protect(y,1);
		assert(reduction<3 && ve::peak4(y,1)<=-1);
		assert(y==ve::render(x,1,48000,exp2(3./12),1,m));
		printf("Vowel attenuation %.3f dB, protected peak %.3f dBTP\n",reduction,ve::peak4(y,1));
	}
}

static void headroom()
{
	// A peak between samples on one side must turn down both sides.
	Audio x(48000*2);
	for (int i=0;i<48000;i++) {
		x[2*i]=.1*cos(tau*i/40);
		x[2*i+1]=1.1*sin(tau*(i+.5)/4);
	}
	for (float v:x) assert(std::abs(v)<.8);
	assert(ve::peak4(x)>0);
	assert(ve::render(x,2,48000,1,1,Method::spectral)==x);
	auto original=x;
	double reduction=ve::protect(x,2);
	assert(reduction>1 && ve::peak4(x)<=-1);
	for (size_t i=0;i<x.size();i++)
		assert(std::abs(x[i]-original[i]*pow(10.,-reduction/20))<1e-7);

	// Simulate boost and overlap after timing. No blockwise gain changes.
	for (size_t i=0;i<x.size();i++) x[i]=4*x[i]+original[i];
	assert(ve::protect(x,2)>10 && ve::peak4(x)<=-1);
	for (float &v:x) v*=.5;
	auto quiet=x;
	assert(ve::protect(x,2)==0 && quiet==x);
	Audio silent(7);
	assert(ve::protect(silent,1)==0);
	auto linked=ve::render(original,2,48000,.5,.5,Method::spectral);
	assert(ve::peak4(linked)<=-1);
}

int main()
{
	headroom();
	for (auto m:{Method::waveform,Method::spectral}) {
		double maxError=0;
		for (int st:{-7,-3,3,7}) {
			double ratio=exp2(st/12.);
			attacks(m,ratio);
			for (double hz:{90,220,443,1800}) {
				auto y=ve::render(tone(48000,hz),1,48000,ratio,1,m);
				maxError=std::max(maxError,std::abs(pitch_error(y,hz*ratio)));
			}
		}
		printf("%s worst steady pitch error %.4f cents\n",m==Method::waveform?"Wave":"Phase",maxError);
		assert(maxError<1);
		vowel(m);
		for (double speed:{.5,1.,2.}) for (double ratio:{.5,1.,2.}) attacks(m,ratio,speed);
		for (int rate:{8000,44100,48000,96000,192000}) stereo(m,rate);
		for (int n:{1,2,119,600,2047}) {
			Audio silent(n);
			assert(ve::render(silent,1,48000,.5,1,m)==silent);
		}
		// A linked octave up should reject content above 12 kHz.
		auto y=ve::render(tone(48000,15000),1,48000,2,2,m);
		for (size_t i=256;i<y.size()-256;i++) assert(std::abs(y[i])<1e-5);
	}
	Audio stereo;
	for (float v:tone(48000,1000)) { stereo.push_back(v); stereo.push_back(v); }
	assert(std::abs(ve::loudness(stereo)-20*log10(.45))<.05);
	assert(std::abs(ve::peak4(stereo)-20*log10(.45))<.02);
	for (int i=0;i<48000;i++) stereo[2*i]=stereo[2*i+1]=.5*sin(tau*(i+.5)/4);
	assert(std::abs(ve::peak4(stereo)-20*log10(.5))<.1);
	puts("Timing, stereo, duration, silence, linked pitch, alias rejection and meter passed");
}
