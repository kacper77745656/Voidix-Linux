// Local spectral shape for 48 kHz stereo fixtures. Compare on the source
// clock, mapping frame centers into the linked pitch reference.
#pragma once
#include "pitch.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <stdexcept>
#include <signalsmith-linear/fft.h>

namespace ve {
struct SpectralDistance { double mean, p95; };
inline SpectralDistance spectralDistance(const Audio &x, const Audio &ref, double pitch,
                                         int offset, int n, const std::vector<int> &centers)
{
	signalsmith::linear::RealFFT<double> fft(n);
	std::vector<std::complex<double>> spectrum(n/2);
	std::vector<double> window(n), block(n), a(n/2), b(n/2), power, errors;
	int bins=(n*19+47)/48;
	for (int i=0;i<n;i++) window[i]=.5-.5*cos(6.283185307179586*i/n);
	auto analyse=[&](const Audio &input,int center,std::vector<double> &m) {
		std::fill(m.begin(),m.end(),0.);
		for (int c=0;c<2;c++) {
			int start=2*center-n+c;
			for (int i=0;i<n;i++) block[i]=window[i]*input.at(start+2*i);
			fft.fft(block.data(),spectrum.data());
			for (int k=1;k<bins;k++) m[k]+=std::norm(spectrum[k]);
		}
	};
	double total=0;
	for (int t:centers) {
		analyse(x,t+offset,a);
		analyse(ref,lround(t/pitch),b);
		double ab=0, aa=0, bb=0;
		for (int k=1;k<bins;k++) {
			aa+=a[k];
			bb+=b[k];
			ab+=sqrt(a[k]*b[k]);
		}
		total+=bb;
		power.push_back(bb);
		errors.push_back(100*(1-ab/sqrt(aa*bb+1e-60)));
	}
	double sum=0;
	std::vector<double> valid;
	for (size_t j=0;j<power.size();j++) if (power[j]>total*.001/power.size()) {
		valid.push_back(errors[j]);
		sum+=errors[j];
	}
	if (valid.empty()) throw std::invalid_argument("Silent reference");
	std::sort(valid.begin(),valid.end());
	return {sum/valid.size(),valid[valid.size()*95/100]};
}
}
