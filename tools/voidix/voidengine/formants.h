// Optional envelope compensation for the offline spectral renderer.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace ve {
class Formants {
	struct Peak { double hz, weight; };
	std::vector<Peak> peaks;
	std::vector<double> envelope, correction;
	double step, pitch, previous=0, confidence=0;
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
			peaks.push_back({hz,weight});
			total+=weight;
		}
		if (peaks.size()<5) return 0;
		double best=0;
		for (int hz=85;hz<=450;hz+=2) {
			double matched=0, odd=0, frequency=0;
			int count=0, last=0, pairs=0;
			for (auto p:peaks) {
				int h=int(p.hz/hz+.5);
				if (!h) continue;
				double width=std::min(.22*hz,16+.006*p.hz);
				double distance=std::abs(p.hz-h*hz)/width;
				double fit=unit(1.5-distance)*(1-.15*unit(distance));
				frequency+=fit*p.weight*p.hz/h;
				matched+=fit*p.weight;
				if (h%2) odd+=fit*p.weight;
				if (fit>.5 && h!=last) {
					count++;
					if (last && h==last+1) pairs++;
					last=h;
				}
			}
			// Reward consecutive harmonics and penalize missing ones.
			double quality=matched/total*unit(odd/(.2*total))*unit((count-4)/3.)*unit(pairs/4.);
			if (quality>score) { best=frequency/matched; score=quality; }
		}
		return best;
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
		previous=f0;
		double target=stable?unit((score-.65)/.25):0;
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
		confidence+=(target-confidence)*(1-exp(-dt/(target>confidence ? .025 : .012)));
		bool active=false;
		double smooth=1-exp(-dt/(voiced ? .016 : .008));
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
