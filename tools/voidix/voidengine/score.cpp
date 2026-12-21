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

// At 1x compare the broad spectral shape with the untransposed recording.
// This deliberately discards fine harmonic detail and overall level.
static void envelopeError(const Audio &input, const Audio &off, const Audio &on)
{
	if (input.size()!=off.size() || input.size()!=on.size())
		throw std::invalid_argument("Envelope comparison requires equal durations");
	constexpr int n=4096, bands=35;
	signalsmith::linear::RealFFT<double> fft(n);
	vector<std::complex<double>> spectrum(n/2);
	vector<double> window(n), block(n), power(n/2), a(bands), b(bands), c(bands);
	for (int j=0;j<n;j++) window[j]=.5-.5*cos(6.283185307179586*j/n);
	auto analyse=[&](const Audio &x,int start,vector<double> &shape) {
		std::fill(power.begin(),power.end(),0.);
		for (int ch=0;ch<2;ch++) {
			for (int j=0;j<n;j++) block[j]=window[j]*x[2*(start+j)+ch];
			fft.fft(block.data(),spectrum.data());
			for (int k=1;k<n/2;k++) power[k]+=std::norm(spectrum[k]);
		}
		double total=0;
		for (int i=0;i<bands;i++) {
			int center=300+100*i;
			double sum=0;
			for (int k=(center-300)*n/48000+1;k*48000<(center+300)*n;k++)
				sum+=power[k]*(1-std::abs(48000.*k/n-center)/300.);
			total+=shape[i]=sum;
		}
		double average=0;
		for (double &v:shape) {
			v=10*log10(v+total*1e-5+1e-20);
			average+=v;
		}
		for (double &v:shape) v-=average/bands;
		return total;
	};
	double before=0, after=0, weight=0, powerOff=0, change=0;
	for (int start=0;start+n<=int(input.size()/2);start+=n/2) {
		double w=sqrt(analyse(input,start,a));
		analyse(off,start,b);
		analyse(on,start,c);
		for (int i=0;i<bands;i++) {
			before+=w*pow(a[i]-b[i],2);
			after+=w*pow(a[i]-c[i],2);
			weight+=w;
		}
	}
	for (size_t i=0;i<on.size();i++) {
		powerOff+=off[i]*off[i];
		change+=pow(double(on[i])-off[i],2);
	}
	if (!(weight>0 && powerOff>0)) throw std::invalid_argument("Silent comparison");
	printf("%.5f %.5f %.6f\n",sqrt(before/weight),sqrt(after/weight),sqrt(change/powerOff));
}

int main(int argc, char **argv) try {
	if (argc==5 && std::string(argv[1])=="--envelope") {
		envelopeError(readClip(argv[2]),readClip(argv[3]),readClip(argv[4]));
		return 0;
	}
	if (argc!=4) throw std::invalid_argument("Usage: score CANDIDATE LINKED_REFERENCE SEMITONES or score --envelope INPUT OFF ON");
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
	fprintf(stderr,"Scoring failed (%s)\n",e.what());
	return 1;
}
