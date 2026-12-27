// Numbers side by side, and a real Fourier transform for powers of two. Own
// code. The transform takes the even and odd samples as one complex signal
// through radix-4 Stockham passes and then takes their spectra apart.
#pragma once
#include <immintrin.h>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ve {
#ifdef __AVX2__
using Pack=__m256d;
constexpr int lanes=4;
static inline Pack load(const double *p) { return _mm256_loadu_pd(p); }
static inline void store(double *p,Pack v) { _mm256_storeu_pd(p,v); }
static inline Pack all(double v) { return _mm256_set1_pd(v); }
static inline Pack root(Pack v) { return _mm256_sqrt_pd(v); }
static inline Pack least(Pack a,Pack b) { return _mm256_min_pd(a,b); }
static inline Pack most(Pack a,Pack b) { return _mm256_max_pd(a,b); }
static inline Pack whole(Pack v) { return _mm256_cvtepi32_pd(_mm256_cvttpd_epi32(v)); } // towards zero
static inline Pack reversed(Pack v) { return _mm256_permute4x64_pd(v,0x1b); }
static inline Pack lower(Pack a,Pack b) { return _mm256_permute2f128_pd(a,b,0x20); }
static inline Pack upper(Pack a,Pack b) { return _mm256_permute2f128_pd(a,b,0x31); }
static inline Pack evens(Pack a,Pack b) { return _mm256_unpacklo_pd(a,b); }
static inline Pack odds(Pack a,Pack b) { return _mm256_unpackhi_pd(a,b); }
// Pairs from memory to separate first and second halves and back.
static inline void unzip(const double *p,Pack &r,Pack &i)
{
	Pack a=load(p), b=load(p+4), x=lower(a,b), y=upper(a,b);
	r=evens(x,y); i=odds(x,y);
}
static inline void zip(double *p,Pack r,Pack i)
{
	Pack x=evens(r,i), y=odds(r,i);
	store(p,lower(x,y)); store(p+4,upper(x,y));
}
// The first number of each, then the second of each and so on.
static inline void weave(double *p,Pack a,Pack b,Pack c,Pack d)
{
	Pack w=evens(a,b), x=odds(a,b), y=evens(c,d), z=odds(c,d);
	store(p,lower(w,y)); store(p+4,lower(x,z));
	store(p+8,upper(w,y)); store(p+12,upper(x,z));
}
// Samples: one channel, or side c of two.
using Few=__m128;
static inline Few few(const float *p) { return _mm_loadu_ps(p); }
static inline Few few(const float *p,int c)
{
	__m128 a=_mm_loadu_ps(p), b=_mm_loadu_ps(p+4);
	return c?_mm_shuffle_ps(a,b,0xdd):_mm_shuffle_ps(a,b,0x88);
}
static inline Pack exact(Few v) { return _mm256_cvtps_pd(v); }
static inline Few rounded(Pack v) { return _mm256_cvtpd_ps(v); }
static inline void put(float *p,Few v) { _mm_storeu_ps(p,v); }
static inline void put(float *p,Few l,Few r) { _mm_storeu_ps(p,_mm_unpacklo_ps(l,r)); _mm_storeu_ps(p+4,_mm_unpackhi_ps(l,r)); }
// Each number twice: the first half and the second half of v.
static inline Pack twice(Pack v) { return _mm256_permute4x64_pd(v,0x50); }
static inline Pack twiceLast(Pack v) { return _mm256_permute4x64_pd(v,0xfa); }
#else
using Pack=__m128d;
constexpr int lanes=2;
static inline Pack load(const double *p) { return _mm_loadu_pd(p); }
static inline void store(double *p,Pack v) { _mm_storeu_pd(p,v); }
static inline Pack all(double v) { return _mm_set1_pd(v); }
static inline Pack root(Pack v) { return _mm_sqrt_pd(v); }
static inline Pack least(Pack a,Pack b) { return _mm_min_pd(a,b); }
static inline Pack most(Pack a,Pack b) { return _mm_max_pd(a,b); }
static inline Pack whole(Pack v) { return _mm_cvtepi32_pd(_mm_cvttpd_epi32(v)); }
static inline Pack reversed(Pack v) { return _mm_shuffle_pd(v,v,1); }
static inline Pack evens(Pack a,Pack b) { return _mm_unpacklo_pd(a,b); }
static inline Pack odds(Pack a,Pack b) { return _mm_unpackhi_pd(a,b); }
static inline void unzip(const double *p,Pack &r,Pack &i)
{
	Pack a=load(p), b=load(p+2);
	r=evens(a,b); i=odds(a,b);
}
static inline void zip(double *p,Pack r,Pack i) { store(p,evens(r,i)); store(p+2,odds(r,i)); }
static inline void weave(double *p,Pack a,Pack b,Pack c,Pack d)
{
	store(p,evens(a,b)); store(p+2,evens(c,d));
	store(p+4,odds(a,b)); store(p+6,odds(c,d));
}
using Few=__m128;
static inline Few few(const float *p) { return _mm_castsi128_ps(_mm_loadl_epi64((const __m128i *)p)); }
static inline Few few(const float *p,int c)
{
	__m128 a=_mm_loadu_ps(p);
	return c?_mm_shuffle_ps(a,a,0xdd):_mm_shuffle_ps(a,a,0x88);
}
static inline Pack exact(Few v) { return _mm_cvtps_pd(v); }
static inline Few rounded(Pack v) { return _mm_cvtpd_ps(v); }
static inline void put(float *p,Few v) { _mm_storel_epi64((__m128i *)p,_mm_castps_si128(v)); }
static inline void put(float *p,Few l,Few r) { _mm_storeu_ps(p,_mm_unpacklo_ps(l,r)); }
static inline Pack twice(Pack v) { return evens(v,v); }
static inline Pack twiceLast(Pack v) { return odds(v,v); }
#endif
static inline Pack size(Pack v) { return most(v,-v); }
static inline double largest(Pack v) { double a=v[0]; for (int k=1;k<lanes;k++) if (v[k]>a) a=v[k]; return a; }
// The same for a single number, for what is left at the end of a row.
static inline double root(double v) { return std::sqrt(v); }
static inline double least(double a,double b) { return a<b?a:b; }
static inline double most(double a,double b) { return a>b?a:b; }
template<class V> static inline V get(const double *p) { if constexpr (sizeof(V)==8) return *p; else return load(p); }
static inline void set(double *p,double v) { *p=v; }
static inline void set(double *p,Pack v) { store(p,v); }

// A spectrum with separate real and imaginary parts, several in a row.
struct Bins {
	std::vector<double> r, i;
	explicit Bins(size_t n=0) : r(n),i(n) {}
	void resize(size_t n) { r.resize(n); i.resize(n); }
};

class Fourier {
	int count, half;
	std::vector<double> room, turns, cosine, sine;
	double *part[4];            // real and imaginary parts, twice

	struct Point { Pack r, i; };
	struct Turn { Pack c1, s1, c2, s2, c3, s3; };
	static inline Point turned(Point p,Pack c,Pack s) { return {p.r*c-p.i*s,p.i*c+p.r*s}; }

	// Four points become four, turned by one, two and three steps.
	template<bool turning> static inline void cross(const double *xr,const double *xi,ptrdiff_t from,
	                                                double *yr,double *yi,ptrdiff_t to,const Turn *t) {
		ptrdiff_t from3=from*3, to3=to*3;
		Pack ar=load(xr), cr=load(xr+2*from), br=load(xr+from), dr=load(xr+from3);
		Pack ai=load(xi), ci=load(xi+2*from), bi=load(xi+from), di=load(xi+from3);
		Pack er=ar+cr, fr=ar-cr, gr=br+dr, hr=br-dr, ei=ai+ci, fi=ai-ci, gi=bi+di, hi=bi-di;
		store(yr,er+gr); store(yi,ei+gi);
		Point u={fr+hi,fi-hr}, v={er-gr,ei-gi}, w={fr-hi,fi+hr};
		if (turning) { u=turned(u,t->c1,t->s1); v=turned(v,t->c2,t->s2); w=turned(w,t->c3,t->s3); }
		store(yr+to,u.r); store(yi+to,u.i);
		store(yr+2*to,v.r); store(yi+2*to,v.i);
		store(yr+to3,w.r); store(yi+to3,w.i);
	}

	// One pass over blocks of `size` points, each of them `stride` numbers.
	static void pass(int size,ptrdiff_t stride,const double *xr,const double *xi,double *yr,double *yi,const double *turn) {
		ptrdiff_t quarter=size/4, jump=quarter*stride;
		for (ptrdiff_t q=0;q<stride;q+=lanes) cross<false>(xr+q,xi+q,jump,yr+q,yi+q,stride,nullptr);
		for (ptrdiff_t p=1;p<quarter;p++) {
			xr+=stride; xi+=stride; yr+=4*stride; yi+=4*stride; turn+=6;
			const Turn t={all(turn[0]),all(turn[1]),all(turn[2]),all(turn[3]),all(turn[4]),all(turn[5])};
			if (stride==lanes) cross<true>(xr,xi,jump,yr,yi,lanes,&t);
			else for (ptrdiff_t q=0;q<stride;q+=lanes) cross<true>(xr+q,xi+q,jump,yr+q,yi+q,stride,&t);
		}
	}

	// The first pass, where neighbours belong to different blocks. `get` reads points.
	template<class Get> void first(Get get,double *yr,double *yi) const {
		int quarter=half/4;
		const double *turn=turns.data();
		for (int p=0;p<quarter;p+=lanes,yr+=4*lanes,yi+=4*lanes,turn+=6*lanes) {
			Point a=get(p), b=get(p+quarter), c=get(p+2*quarter), d=get(p+3*quarter);
			Pack er=a.r+c.r, ei=a.i+c.i, fr=a.r-c.r, fi=a.i-c.i, gr=b.r+d.r, gi=b.i+d.i, hr=b.r-d.r, hi=b.i-d.i;
			Point u=turned({fr+hi,fi-hr},load(turn),load(turn+lanes)),
			      v=turned({er-gr,ei-gi},load(turn+2*lanes),load(turn+3*lanes)),
			      w=turned({fr-hi,fi+hr},load(turn+4*lanes),load(turn+5*lanes));
			weave(yr,er+gr,u.r,v.r,w.r);
			weave(yi,ei+gi,u.i,v.i,w.i);
		}
	}

	// The passes after the first. Returns where the result is.
	int rest() const {
		const double *turn=turns.data()+half/4*6;
		int size=half/4, stride=4, at=0;
		for (;size>=4;size/=4,stride*=4,at^=2) {
			pass(size,stride,part[at],part[at+1],part[at^2],part[(at^2)+1],turn);
			turn+=size/4*6;
		}
		if (size==2) {
			for (int c=0;c<2;c++) {
				const double *x=part[at+c];
				double *y=part[(at^2)+c];
				for (int q=0;q<stride;q+=lanes) {
					Pack a=load(x+q), b=load(x+q+stride);
					store(y+q,a+b); store(y+q+stride,a-b);
				}
			}
			at^=2;
		}
		return at;
	}

	// Spectra as pairs or as two rows.
	struct Pairs {
		double *p;
		void put(int k,Pack r,Pack i) const { zip(p+2*k,r,i); }
		void put(int k,double r,double i) const { p[2*k]=r; p[2*k+1]=i; }
		Point take(int k) const { Point z; unzip(p+2*k,z.r,z.i); return z; }
		double real(int k) const { return p[2*k]; }
		double imag(int k) const { return p[2*k+1]; }
	};
	struct Rows {
		double *r, *i;
		void put(int k,Pack a,Pack b) const { store(r+k,a); store(i+k,b); }
		void put(int k,double a,double b) const { r[k]=a; i[k]=b; }
		Point take(int k) const { return {load(r+k),load(i+k)}; }
		double real(int k) const { return r[k]; }
		double imag(int k) const { return i[k]; }
	};

	template<class To> void forward(const double *time,const To &to) const {
		first([&](int p) { Point z; unzip(time+2*p,z.r,z.i); return z; },part[0],part[1]);
		int at=rest(), k=1;
		const double *r=part[at], *i=part[at+1];
		to.put(0,r[0]+i[0],r[0]-i[0]);
		const Pack h=all(.5);
		for (;k+lanes<=half/2;k+=lanes) {
			int m=half-k-lanes+1;
			Pack c=load(&cosine[k]), s=load(&sine[k]);
			Pack ar=load(r+k), ai=load(i+k), br=reversed(load(r+m)), bi=reversed(load(i+m));
			Pack xr=(ar+br)*h, xi=(ai-bi)*h;
			Point t=turned({(ar-br)*h,(ai+bi)*h},c,s);
			to.put(k,xr+t.r,xi+t.i);
			to.put(m,reversed(xr-t.r),reversed(t.i-xi));
		}
		for (;k<=half/2;k++) {
			int m=half-k;
			double xr=(r[k]+r[m])*.5, xi=(i[k]-i[m])*.5, er=(r[k]-r[m])*.5, ei=(i[k]+i[m])*.5;
			double tr=er*cosine[k]-ei*sine[k], ti=ei*cosine[k]+er*sine[k];
			to.put(k,xr+tr,xi+ti);
			to.put(m,xr-tr,ti-xi);
		}
	}

	template<class From> void backward(const From &in,double *time) const {
		double *r=part[2], *i=part[3];
		r[0]=in.real(0)+in.imag(0); i[0]=in.real(0)-in.imag(0);
		int k=1;
		for (;k+lanes<=half/2;k+=lanes) {
			int m=half-k-lanes+1;
			Point a=in.take(k), b=in.take(m);
			b.r=reversed(b.r); b.i=reversed(b.i);
			Pack xr=a.r+b.r, xi=a.i-b.i;
			Point t=turned({a.r-b.r,a.i+b.i},load(&cosine[k]),-load(&sine[k]));
			store(r+k,xr+t.r); store(i+k,xi+t.i);
			store(r+m,reversed(xr-t.r)); store(i+m,reversed(t.i-xi));
		}
		for (;k<=half/2;k++) {
			int m=half-k;
			double xr=in.real(k)+in.real(m), xi=in.imag(k)-in.imag(m), er=in.real(k)-in.real(m), ei=in.imag(k)+in.imag(m);
			double tr=er*cosine[k]+ei*sine[k], ti=ei*cosine[k]-er*sine[k];
			r[k]=xr+tr; i[k]=xi+ti;
			r[m]=xr-tr; i[m]=ti-xi;
		}
		// With real and imaginary parts swapped the same passes turn the other way.
		first([&](int p) { return Point{load(i+p),load(r+p)}; },part[0],part[1]);
		int at=rest();
		for (int p=0;p<half;p+=lanes) zip(time+2*p,load(part[at+1]+p),load(part[at]+p));
	}

public:
	// n is a power of two, 32 or more.
	explicit Fourier(int n) : count(n),half(n/2),cosine(half/2+1),sine(half/2+1) {
		int gap=half+20;            // keeps the four parts apart in the cache
		room.resize(4*gap+4);
		double *start=room.data();
		while (uintptr_t(start)%32) start++;
		for (int k=0;k<4;k++) part[k]=start+k*gap;
		const double tau=6.283185307179586;
		for (int size=half;size>=4;size/=4) {
			int group=size==half?lanes:1;
			for (int p=0;p<size/4;p+=group) for (int step=1;step<=3;step++) for (int side=0;side<2;side++)
				for (int k=0;k<group;k++) {
					double angle=-tau*step*(p+k)/size;
					turns.push_back(side?std::sin(angle):std::cos(angle));
				}
		}
		// Includes the factor -i for the odd samples.
		for (int k=0;k<=half/2;k++) {
			double angle=-tau*k/n-tau/4;
			cosine[k]=std::cos(angle);
			sine[k]=std::sin(angle);
		}
	}
	Fourier(const Fourier &)=delete;
	int size() const { return count; }

	// The first half of the spectrum. The real value at half the sample rate
	// goes to the imaginary part of the first bin.
	void fft(const double *time,std::complex<double> *freq) const { forward(time,Pairs{reinterpret_cast<double *>(freq)}); }
	void fft(const double *time,double *r,double *i) const { forward(time,Rows{r,i}); }
	// The way back, times size().
	void ifft(const std::complex<double> *freq,double *time) const {
		backward(Pairs{const_cast<double *>(reinterpret_cast<const double *>(freq))},time);
	}
	void ifft(const double *r,const double *i,double *time) const {
		backward(Rows{const_cast<double *>(r),const_cast<double *>(i)},time);
	}
};
}
