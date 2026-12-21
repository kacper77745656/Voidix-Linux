// Offline comparisons. Loudness requires stereo 48 kHz. K-weighting and gated loudness
// follow ITU-R BS.1770. The 4x peak estimate uses a windowed sinc.
#pragma once
#include "pitch.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ve {
struct Section {
	double b0,b1,b2,a1,a2,z1=0,z2=0;
	double apply(double x) {
		double y=b0*x+z1;
		z1=b1*x-a1*y+z2;
		z2=b2*x-a2*y;
		return y;
	}
};

inline double loudness(const Audio &x)
{
	std::vector<double> blocks(x.size()/9600);
	for (int c=0;c<2;c++) {
		Section shelf{1.53512485958697,-2.69169618940638,1.19839281085285,-1.69065929318241,.73248077421585};
		Section hp{1,-2,1,-1.99004745483398,.99007225036621};
		for (size_t i=0;i<blocks.size()*4800;i++) {
			double v=hp.apply(shelf.apply(x[2*i+c]));
			blocks[i/4800]+=v*v/4800;
		}
	}
	auto gated=[&](double threshold) {
		double sum=0;
		int count=0;
		for (size_t i=3;i<blocks.size();i++) {
			double e=(blocks[i]+blocks[i-1]+blocks[i-2]+blocks[i-3])*.25;
			if (e>threshold) { sum+=e; count++; }
		}
		if (!count) throw std::runtime_error("Need at least 400 ms of audible material");
		return sum/count;
	};
	double floor=pow(10.,(-70+.691)/10);
	return -.691+10*log10(gated(std::max(floor,gated(floor)*.1)));
}

inline double peak4(const Audio &x, int channels=2)
{
	if ((channels!=1 && channels!=2) || x.size()%channels)
		throw std::invalid_argument("Expected mono or stereo frames");
	constexpr int radius=32;
	constexpr double pi=3.141592653589793;
	double peak=0;
	for (float v:x) {
		if (!std::isfinite(v)) throw std::invalid_argument("Non-finite input");
		peak=std::max(peak,std::abs(double(v)));
	}
	int n=x.size()/channels;
	for (int p=1;p<=3;p++) {
		double h[2*radius], sum=0;
		for (int k=0;k<2*radius;k++) {
			double t=(k-radius+1-p*.25)*pi, a=t/radius;
			sum+=h[k]=sin(t)/t*(.42+.5*cos(a)+.08*cos(2*a));
		}
		for (int i=0;i<n;i++) {
			int first=i-radius+1;
			double l=0,r=0;
			for (int k=std::max(0,-first);k<std::min(2*radius,n-first);k++) {
				l+=h[k]*x[channels*(first+k)];
				if (channels==2) r+=h[k]*x[2*(first+k)+1];
			}
			peak=std::max({peak,std::abs(l/sum),std::abs(r/sum)});
		}
	}
	return 20*log10(peak);
}
}
