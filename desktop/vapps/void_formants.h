// Optional envelope compensation for the offline spectral renderer.
#pragma once
#include "void_fft.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace ve {
class Formants {
	struct Peak { double hz, weight, narrow; }; // narrow: one over the width of a fit
	std::vector<Peak> peaks;
	std::vector<double> envelope, correction;
	double step, pitch, previous=0, confidence=0, motion=0;
	int limit;

	static double unit(double x) { return std::clamp(x,0.,1.); }

	// Fit one harmonic series to the joint spectrum. Subharmonics can
	// explain the same peaks, so require support on odd harmonics too.
	double fundamental(const std::vector<double> &power, double &score)
	{
		peaks.clear();
		double top=0, total=0;
		for (int k=2;k<=limit;k++) top=std::max(top,power[k]);
		if (top<1e-10) return 0;
		for (int k=2;k<=limit;k++) {
			if (power[k]<top*1e-4 || power[k]<=power[k-1] || power[k]<power[k+1]) continue;
			double l=log(power[k-1]+1e-20), m=log(power[k]), r=log(power[k+1]+1e-20);
			double hz=step*(k+.5*(l-r)/std::min(-1e-12,l+r-2*m));
			double weight=sqrt(power[k]*hz);
			peaks.push_back({hz,weight,1/(16+.006*hz)});
			total+=weight;
		}
		if (peaks.size()<5) return 0;
		// Recheck the fitted frequency between grid points. Even a
		// 1 Hz error can put upper harmonics outside the fit window.
		double best=0;
		for (int hz=85;hz<=450;hz+=2*lanes) {
			double tried[lanes], quality[lanes];
			for (int k=0;k<lanes;k++) tried[k]=hz+2*k;
			judge(tried,total,quality);
			for (int k=0;k<lanes && tried[k]<=450;k++) if (quality[k]>score) { best=tried[k]; score=quality[k]; }
		}
		if (!best) return 0;
		double tried[lanes], quality[lanes];
		best=fitted(best);
		for (double &hz:tried) hz=best;
		judge(tried,total,quality);
		if (quality[0]>score) { score=quality[0]; best=fitted(best); }
		return best;
	}

	static Pack unit(Pack x) { return least(most(x,all(0)),all(1)); }

	// How well the peaks fit the harmonics of several pitches.
	// Reward consecutive harmonics and penalize missing ones.
	void judge(const double *hz,double total,double *quality) const
	{
		const Pack f=load(hz), over=1/f, narrow=1/(.22*f), none=all(0), one=all(1);
		Pack matched=none, odd=none, count=none, pairs=none, last=none;
		for (auto &p:peaks) {
			Pack h=whole(p.hz*over+.5);
			Pack distance=size(p.hz-h*f)*most(narrow,all(p.narrow));
			Pack fit=unit(1.5-distance)*(1-.15*unit(distance));
			fit=h>0?fit:none;
			Pack part=fit*p.weight;
			matched+=part;
			odd+=whole(h*.5)*2!=h?part:none;
			auto hit=(fit>.5)&(h!=last);
			count+=hit?one:none;
			pairs+=hit&(last>0)&(h==last+1)?one:none;
			last=hit?h:last;
		}
		store(quality,matched/total*unit(odd/(.2*total))*unit((count-4)/3.)*unit(pairs/4.));
	}

	// The pitch that the peaks near its harmonics point to.
	double fitted(double hz) const
	{
		double matched=0, frequency=0;
		for (auto &p:peaks) {
			int h=int(p.hz/hz+.5);
			if (!h) continue;
			double distance=std::abs(p.hz-h*hz)*std::max(1/(.22*hz),p.narrow);
			double part=unit(1.5-distance)*(1-.15*unit(distance))*p.weight;
			frequency+=part*p.hz/h;
			matched+=part;
		}
		return frequency/matched;
	}

public:
	Formants(int rate, int size, double pitch)
		: envelope(size/2), correction(size/2), step(double(rate)/size), pitch(pitch),
		  limit(std::min(size/2-2,int(5000/step))) {}

	// Estimate the broad envelope on the original harmonics. Remove
	// the 1/f source tilt before comparing f with its destination p*f.
	bool update(const std::vector<double> &power, double dt)
	{
		double score=0;
		double f0=fundamental(power,score);
		bool stable=f0 && std::abs(f0-previous)<.07*f0;
		// Track small pitch movements per second of source time.
		// A jump to another note gives no evidence of vocal motion.
		double change=stable?unit(std::abs(f0-previous)/(f0*dt*.25)):0;
		motion+=(change-motion)*(1-exp(-dt/.025));
		previous=f0;
		double target=stable?unit((score-.67)/.23):0;
		int count=int(limit*step/std::max(85.,f0));
		bool voiced=target>0 && count>=5;
		if (voiced) {
			std::fill_n(envelope.begin(),count+1,0.);
			for (int k=1;k<=limit;k++) {
				int h=int(k*step/f0+.5);
				if (h<=count) envelope[h]+=power[k];
			}
			// A decaying harmonic string can be just as periodic as a
			// vowel. Require a broad resonance above both shoulders in
			// the tilt-corrected harmonic powers before changing tone.
			auto band=[&](int h) {
				double sum=0;
				for (int j=h-1;j<=h+1;j++) sum+=envelope[j]*j*j;
				return sum;
			};
			double prominence=1;
			for (double width:{500.,850.}) {
				int span=std::max(2,int(width/f0+.5));
				for (int h=2+span;h<count-span;h++) {
					double floor=std::max(band(h-span),band(h+span));
					prominence=std::max(prominence,band(h)/(floor+1e-20));
				}
			}
			// Fixed chords can line up with one harmonic grid. A held
			// vowel should also have energy on neighbouring harmonics.
			double total=1e-20, high=0, adjacent=0, last=0;
			for (int h=1;h<=count;h++) {
				double a=sqrt(envelope[h])*h;
				adjacent+=a*last;
				last=a;
				total+=a*a;
				high+=a*a*unit((h*f0-700)/600);
			}
			double held=unit((score-.93)/.05)*unit((adjacent/total-.50)/.24);
			target*=std::max(held,unit((motion-.12)/.32));
			// Bass-heavy material needs a stronger harmonic fit.
			target*=std::max(unit((score-.84)/.10),unit(2.8*high/total));
			target*=unit((prominence-1.25)/1.1);
			voiced=target>0;
			double peak=std::max(1e-20,*std::max_element(envelope.begin()+1,envelope.begin()+count+1));
			for (int h=1;h<=count;h++)
				envelope[h]=.5*log(envelope[h]+peak*1e-5)+log(h);
			double left=envelope[1];
			for (int h=1;h<count;h++) {
				double v=envelope[h];
				envelope[h]=.2*left+.6*v+.2*envelope[h+1];
				left=v;
			}
		}
		auto sample=[&](double h) {
			h=std::clamp(h,1.,double(count));
			int i=std::min(count-1,int(h));
			return envelope[i]+(h-i)*(envelope[i+1]-envelope[i]);
		};
		confidence+=(target-confidence)*(1-exp(-dt/.015));
		bool active=false;
		double smooth=1-exp(-dt/.012);
		for (int k=1;k<=limit;k++) {
			double gain=0;
			if (voiced) {
				double f=k*step, h=f/f0;
				// Fade near bass and the upper limit of either envelope.
				double edge=unit((count-std::max(h,h*pitch))/2)*unit((f-120)/220);
				double delta=sample(h*pitch)-sample(h);
				gain=edge*confidence*std::clamp(delta,-.69,.69); // about ±6 dB
			}
			correction[k]+=smooth*(gain-correction[k]);
			if (std::abs(correction[k])<1e-6) correction[k]=0;
			else active=true;
		}
		return active;
	}

	double gain(int k) const { return k<=limit?exp(correction[k]):1; }
};
}
