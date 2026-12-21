// Recreate the two local spectral distances in VoidEngine.md for the
// seven-second stereo fixtures. Reference and candidate have different clocks.
#include "meter.h"
#include <complex>
#include <cstdio>
#include <fstream>
#include <string>
#include <signalsmith-linear/fft.h>

using ve::Audio;
using std::vector;

static Audio readClip(const char *path)
{
	std::ifstream f(path,std::ios::binary|std::ios::ate);
	std::streamoff bytes=f.tellg();
	if (bytes<=0 || bytes>15*48000*8 || bytes%8)
		throw std::invalid_argument("Expected stereo float PCM up to 15 seconds");
	Audio x(bytes/sizeof(float));
	f.seekg(0);
	if (!f.read(reinterpret_cast<char *>(x.data()),bytes))
		throw std::runtime_error("Could not read clip");
	for (float v:x) if (!std::isfinite(v)) throw std::invalid_argument("Non-finite sample");
	return x;
}

static vector<double> envelope(const Audio &x)
{
	vector<double> e(x.size()/96);
	for (size_t i=0;i<e.size();i++) {
		double sum=0;
		for (int j=0;j<96;j++) sum+=x[i*96+j]*x[i*96+j];
		e[i]=sqrt(sum);
	}
	return e;
}

static int align(const Audio &x, const Audio &ref, double pitch)
{
	auto a=envelope(x), b=envelope(ref);
	double best=-1;
	int offset=0;
	for (int d=-35;d<=35;d++) {
		double ab=0, aa=0;
		for (int t=130;t<6600;t++) {
			double u=a.at(t+d), v=b.at(lround(t/pitch));
			aa+=u*u;
			ab+=u*v;
		}
		// Reference norm is constant across delays.
		double score=ab/sqrt(aa+1e-30);
		if (score>best) { best=score; offset=d; }
	}
	return offset*48;
}

struct Stats { double mean, p95; };
static Stats distance(const Audio &x, const Audio &ref, double pitch, int offset, int n)
{
	signalsmith::linear::RealFFT<double> fft(n);
	vector<std::complex<double>> spectrum(n/2);
	vector<double> window(n), block(n), a(n/2), b(n/2), power, errors;
	int bins=(n*19+47)/48;
	for (int i=0;i<n;i++) window[i]=.5-.5*cos(6.283185307179586*i/n);
	auto analyse=[&](const Audio &input,int center,vector<double> &m) {
		std::fill(m.begin(),m.end(),0.);
		for (int c=0;c<2;c++) {
			int start=2*center-n+c;
			for (int i=0;i<n;i++) block[i]=window[i]*input.at(start+2*i);
			fft.fft(block.data(),spectrum.data());
			for (int k=1;k<bins;k++) m[k]+=std::norm(spectrum[k]);
		}
	};
	double total=0;
	for (int t=6000;t<320000;t+=480) {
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
	vector<double> valid;
	for (size_t j=0;j<power.size();j++) if (power[j]>total*.001/power.size()) {
		valid.push_back(errors[j]);
		sum+=errors[j];
	}
	if (valid.empty()) throw std::invalid_argument("Silent reference");
	std::sort(valid.begin(),valid.end());
	return {sum/valid.size(),valid[valid.size()*95/100]};
}

int main(int argc, char **argv) try {
	if (argc!=4) throw std::invalid_argument("Usage: score CANDIDATE LINKED_REFERENCE SEMITONES");
	auto x=readClip(argv[1]), ref=readClip(argv[2]);
	double pitch=std::exp2(std::stod(argv[3])/12);
	if (!(pitch>=.5 && pitch<=2)) throw std::invalid_argument("Pitch outside player range");
	int offset=align(x,ref,pitch);
	auto shortWindow=distance(x,ref,pitch,offset,1024);
	auto longWindow=distance(x,ref,pitch,offset,4096);
	int over=0;
	for (double v:x) over+=std::abs(v)>1;
	printf("%d %.6f %.6f %.6f %.6f %d %.5f\n",offset/48,shortWindow.mean,shortWindow.p95,
	       longWindow.mean,longWindow.p95,over,ve::peak4(x));
} catch (const std::exception &e) {
	fprintf(stderr,"Scoring failed for seven-second stereo fixtures (%s)\n",e.what());
	return 1;
}
