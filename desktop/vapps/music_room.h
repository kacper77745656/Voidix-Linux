/* The room (reverb): eight delay lines that feed each other through an even mix (a feedback delay network, Jot 1991) behind
 * four short all-pass filters, which smear a sound before it goes round. The lengths have no common beat and sway by a sixth
 * of a millisecond, so nothing rings. Until 2027-01 it was one echo that fed itself: a click came back as a row of clicks.
 * Left goes into the even lines and comes out of them first, right into the odd ones: a sound keeps its side at first. */
enum { ROOM_LINES=8, SMEARS=4 };
typedef float eight __attribute__((vector_size(32)));
typedef int eight_int __attribute__((vector_size(32)));
struct room {
	int at,mask,size;                       /* frames of `line` and of each smear, a power of two */
	double rate,turn;
	float (*line)[ROOM_LINES];              /* all lines side by side, one frame after the other */
	float (*smear)[SMEARS*2];
	float length[ROOM_LINES];
	int step[SMEARS*2];
	eight feed,soft,held;                   /* what a line gives on, how much treble it loses, its filter's memory */
	float in_low[2],low,level;              /* no rumble goes in; the level that makes every size equally loud */
	int percent;
};

static void room_close(struct room *r)
{
	free(r->line); free(r->smear);
	*r=(struct room){0};
}

/* 0 to 100: half a second to five seconds until it has faded away. Only the fading changes, so turning the knob is smooth. */
static void room_size(struct room *r,int percent)
{
	double lasts=.5*pow(10,percent*.01),kept=0;
	r->percent=percent;
	for (int i=0;i<ROOM_LINES;i++) {
		double time=r->length[i]/r->rate,low=pow(10,-3*time/lasts),high=pow(10,-3*time/(lasts*.3));
		/* A filter of one pole that passes `low` at the bottom and `high` around 7 kHz. */
		double want=high/low,c=cos(2*M_PI*fmin(7000,.4*r->rate)/r->rate),q=want*want;
		double b=(1-q*c)/(1-q),pole=b-sqrt(fmax(0,b*b-1));
		r->soft[i]=pole; r->feed[i]=low;
		kept+=low*low/ROOM_LINES*(.62+.38*(1-pole)/(1+pole));      /* (the power of music lies low) */
	}
	r->level=sqrt(.35*(1-kept)/kept)*.5*pow(10,.12-.002*percent);      /* (the rest by measuring: 5 dB below the song) */
}

static int room_open(struct room *r,int rate)
{
	static const float lines[ROOM_LINES]={31.7f,36.1f,40.3f,45.7f,50.9f,57.1f,63.7f,71.3f};
	static const float smears[SMEARS*2]={4.77f,5.11f,3.60f,3.93f,12.73f,12.27f,9.31f,9.77f};
	room_close(r);
	for (r->size=1024;r->size<rate*.074+16;) r->size*=2;
	r->mask=r->size-1; r->rate=rate;
	r->line=calloc(r->size,sizeof *r->line);
	r->smear=calloc(r->size,sizeof *r->smear);
	if (!r->line || !r->smear) { room_close(r); return 0; }
	for (int i=0;i<ROOM_LINES;i++) r->length[i]=lines[i]*rate*.001f;
	for (int i=0;i<SMEARS*2;i++) r->step[i]=lround(smears[i]*rate*.001);
	r->low=1-exp(-2*M_PI*110/rate);
	room_size(r,45);
	return 1;
}

/* Silence: what it heard before is gone. */
static void room_empty(struct room *r)
{
	if (!r->line) return;
	memset(r->line,0,r->size*sizeof *r->line);
	memset(r->smear,0,r->size*sizeof *r->smear);
	r->held=(eight){0};
	r->in_low[0]=r->in_low[1]=0;
}

/* How far the lines sway by now, in frames. */
static void sway(const struct room *r,double turn,float *out)
{
	for (int i=0;i<ROOM_LINES;i++) out[i]=r->length[i]+r->rate*.00016*sin(turn*(1+.13*i)+i*.8);
}

/* `in` and `out`: n frames of left and right. For mono both are the same. */
static void room_run(struct room *r,const double *in,double *out,int n)
{
	float now[ROOM_LINES],then[ROOM_LINES],grow[ROOM_LINES];
	static const float keep[SMEARS]={.75f,.75f,.625f,.625f};
	sway(r,r->turn,now);
	r->turn+=2*M_PI*.43*n/r->rate;
	sway(r,r->turn,then);
	for (int i=0;i<ROOM_LINES;i++) grow[i]=(then[i]-now[i])/n;
	for (int k=0;k<n;k++,r->at=(r->at+1)&r->mask) {
		float side[2];
		float *smear=r->smear[r->at];
		for (int c=0;c<2;c++) {
			float x=in[2*k+c];
			r->in_low[c]+=(x-r->in_low[c])*r->low;
			x-=r->in_low[c];
			for (int s=0;s<SMEARS;s++) {
				int j=2*s+c;
				float was=r->smear[(r->at-r->step[j])&r->mask][j],v=x-keep[s]*was;
				smear[j]=v;
				x=was+keep[s]*v;
			}
			side[c]=x;
		}
		eight v;
		for (int i=0;i<ROOM_LINES;i++) {
			float back=now[i]+grow[i]*k;
			int whole=back;
			float part=back-whole,a=r->line[(r->at-whole)&r->mask][i],b=r->line[(r->at-whole-1)&r->mask][i];
			v[i]=a+(b-a)*part;
		}
		r->held=v+(r->held-v)*r->soft;
		v=r->held*r->feed;
		out[2*k]=(v[0]-v[2]+v[4]-v[6])*r->level;
		out[2*k+1]=(v[1]-v[3]+v[5]-v[7])*r->level;
		/* Everything to everything, in three steps (a Hadamard matrix). */
		eight a=__builtin_shuffle(v,(eight_int){0,0,2,2,4,4,6,6}),b=__builtin_shuffle(v,(eight_int){1,1,3,3,5,5,7,7});
		v=a+b*(eight){1,-1,1,-1,1,-1,1,-1};
		a=__builtin_shuffle(v,(eight_int){0,1,0,1,4,5,4,5}); b=__builtin_shuffle(v,(eight_int){2,3,2,3,6,7,6,7});
		v=a+b*(eight){1,1,-1,-1,1,1,-1,-1};
		a=__builtin_shuffle(v,(eight_int){0,1,2,3,0,1,2,3}); b=__builtin_shuffle(v,(eight_int){4,5,6,7,4,5,6,7});
		v=(a+b*(eight){1,1,1,1,-1,-1,-1,-1})*.35355339f;
		v+=(eight){side[0],side[1],side[0],side[1],-side[0],-side[1],side[0],side[1]};
		memcpy(r->line[r->at],&v,sizeof v);
	}
}
