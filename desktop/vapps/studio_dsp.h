/* fmin, fmax and round as plain comparisons: as calls into libm they were a good part of the work (2026-12-27). */
static inline double least(double a,double b) { return a<b?a:b; }
static inline double most(double a,double b) { return a>b?a:b; }
/* The nearest whole number, halves away from 0 like round() (the constant is the last one before 0.5). */
static inline double nearest(double x) { return (double)(int64_t)(x+(x<0?-0.49999999999999994:0.49999999999999994)); }

/* Per-render track state. No shared mutable state between playback and export. */
struct processor {
	double last[2], envelope[2];
	float *line;
	int kind,head;
	double made,k[3];                            /* what the effect works with at the amount `made` (0: nothing yet) */
};

static double insert_sample(struct processor *p,int kind,int ch,int channels,
                            double x,double amount,double time,int rate,int size)
{
	double wet=amount*.01;
	if (kind!=p->kind) {
		p->kind=kind; p->head=0; p->made=0;
		memset(p->last,0,sizeof p->last);
		memset(p->envelope,0,sizeof p->envelope);
		if (p->line) memset(p->line,0,2*size*sizeof(float));
	}
	if (!kind || !amount) return x;
	double *low=p->last+ch,*k=p->k;
	if (p->made!=amount) {
		p->made=amount;
		switch (kind) {
		case CRUSH: k[0]=1u<<(15-(int)(wet*12)); break;
		case SATURATE: k[0]=1+wet*5; k[1]=1+wet*1.2; break;
		case LOWPASS: k[0]=1-exp(-2*M_PI*18000*exp(-5*wet)/rate); break;
		case TONE_EQ: k[0]=1-exp(-2*M_PI*900/rate); break;
		case DYNAMICS: k[0]=1-exp(-1./(rate*.004)); k[1]=1-exp(-1./(rate*.12)); k[2]=.8-.77*wet; break;
		}
	}
	switch (kind) {
	case CRUSH: return nearest(x*k[0])/k[0];
	case SATURATE: return tanh(x*k[0])/k[1];
	case LOWPASS:
		*low+=(x-*low)*k[0];
		return *low;
	case TONE_EQ:
		*low+=(x-*low)*k[0];
		return x+(x-2*(*low))*(wet-.5)*1.5;
	case DYNAMICS: {
		double *env=p->envelope+ch,absolute=fabs(x);
		*env+=(absolute-*env)*(absolute>*env?k[0]:k[1]);
		return *env>k[2]?x*pow(k[2] / *env,.75):x;
	}
	default: break;
	}
	if (!p->line) return x;
	double seconds=kind==TAP_DELAY?.245:kind==AMBIENCE?(ch?.041:.037):
	               kind==CHORUS?.016+.004*sin(2*M_PI*.8*time+ch):
	               .01+.003*wet*sin(2*M_PI*.65*time)+.00035*wet*sin(2*M_PI*6.2*time);
	double offset=least(size-1,most(1,rate*seconds));
	int whole=(int)offset,a=p->head-whole;
	if (a<0) a+=size;
	int b=a?a-1:size-1;
	double frac=offset-whole;
	double tap=p->line[2*a+ch]*(1-frac)+p->line[2*b+ch]*frac;
	double feedback=kind==TAP_DELAY?.42:kind==AMBIENCE?.76:0;
	p->line[2*p->head+ch]=x+tap*feedback;
	if (ch==channels-1 && ++p->head==size) p->head=0;
	return kind==WOW?tap:x*(1-.3*wet)+tap*wet*.7;
}

static double automate(const struct strip *m,int parameter,Frame pos,Frame length,double fallback)
{
	if (!(m->enabled&(1u<<parameter)) || !length) return fallback;
	double at=least(POINTS-1,(double)pos*(POINTS-1)/length);
	int i=(int)at,j=i<POINTS-1?i+1:i;
	return m->curve[parameter][i]*(1-(at-i))+m->curve[parameter][j]*(at-i);
}
