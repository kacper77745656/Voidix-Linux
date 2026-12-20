/* Per-render track state. No shared mutable state between playback and export. */
struct processor {
	double last[2], envelope[2];
	float *line;
	int kind,head;
};

static double insert_sample(struct processor *p,int kind,int ch,int channels,
                            double x,double amount,double time,int rate,int size)
{
	double wet=amount*.01;
	if (kind!=p->kind) {
		p->kind=kind; p->head=0;
		memset(p->last,0,sizeof p->last);
		memset(p->envelope,0,sizeof p->envelope);
		if (p->line) memset(p->line,0,2*size*sizeof(float));
	}
	if (!kind || !amount) return x;
	double *low=p->last+ch;
	switch (kind) {
	case CRUSH: {
		double levels=1u<<(15-(int)(wet*12));
		return round(x*levels)/levels;
	}
	case SATURATE: return tanh(x*(1+wet*5))/(1+wet*1.2);
	case LOWPASS:
		*low+=(x-*low)*(1-exp(-2*M_PI*18000*exp(-5*wet)/rate));
		return *low;
	case TONE_EQ:
		*low+=(x-*low)*(1-exp(-2*M_PI*900/rate));
		return x+(x-2*(*low))*(wet-.5)*1.5;
	case DYNAMICS: {
		double *env=p->envelope+ch,absolute=fabs(x);
		*env+=(absolute-*env)*(1-exp(-1./(rate*(absolute>*env?.004:.12))));
		double threshold=.8-.77*wet;
		return *env>threshold?x*pow(threshold / *env,.75):x;
	}
	default: break;
	}
	if (!p->line) return x;
	double seconds=kind==TAP_DELAY?.245:kind==AMBIENCE?(ch?.041:.037):
	               kind==CHORUS?.016+.004*sin(2*M_PI*.8*time+ch):
	               .01+.003*wet*sin(2*M_PI*.65*time)+.00035*wet*sin(2*M_PI*6.2*time);
	double offset=fmin(size-1,fmax(1,rate*seconds));
	int a=(p->head+size-(int)offset)%size,b=(a+size-1)%size;
	double frac=offset-floor(offset);
	double tap=p->line[2*a+ch]*(1-frac)+p->line[2*b+ch]*frac;
	double feedback=kind==TAP_DELAY?.42:kind==AMBIENCE?.76:0;
	p->line[2*p->head+ch]=x+tap*feedback;
	if (ch==channels-1) p->head=(p->head+1)%size;
	return kind==WOW?tap:x*(1-.3*wet)+tap*wet*.7;
}

static double automate(const struct strip *m,int parameter,Frame pos,Frame length,double fallback)
{
	if (!(m->enabled&(1u<<parameter)) || !length) return fallback;
	double at=fmin(POINTS-1,(double)pos*(POINTS-1)/length);
	int i=(int)at,j=i<POINTS-1?i+1:i;
	return m->curve[parameter][i]*(1-(at-i))+m->curve[parameter][j]*(at-i);
}
