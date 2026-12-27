/* Waveforms of the arrangement. A thread reads each recording once and keeps the lowest and highest sample of every 64
   frames and of every 2048. Each zoom step and edit draws from those (until 2026-12-22 each one read all the audio in view
   again, and the controls waited for it). Closer than 64 frames to a pixel, the frames in view are read from the file. */
enum { WAVE_BIN=64, WAVE_GROUP=32, WAVES=SOURCES };
struct wave_range { int16_t low,high; };
struct wave {
	struct source s;                /* which recording: the file, its place in it and the layout. fd: only while reading */
	struct wave_range *fine,*coarse;
	Frame bins;
	_Atomic Frame ready;            /* bins that may be drawn */
	unsigned used;
	int complete;
};
static struct wave waves[WAVES],*wave_reading;
static pthread_t wave_thread;
static atomic_int wave_stop,wave_told;
static unsigned wave_clock;
static unsigned char *wave_pcm;
static size_t wave_pcm_size;

static int same_wave(const struct source *a,const struct source *b)
{
	return a->original.st_dev==b->original.st_dev && a->original.st_ino==b->original.st_ino &&
	       a->original.st_mtim.tv_sec==b->original.st_mtim.tv_sec && a->original.st_mtim.tv_nsec==b->original.st_mtim.tv_nsec &&
	       a->offset==b->offset && a->frames==b->frames && a->stride==b->stride && a->bits==b->bits;
}

/* The top 16 bits of a sample: enough for a picture. */
static inline int wave_sample(const unsigned char *end)
{
	int16_t v;
	memcpy(&v,end-2,2);
	return v;
}

static void *read_wave(void *ctx)
{
	struct wave *w=ctx;
	enum { CHUNK=WAVE_BIN*WAVE_GROUP*8 };
	const int step=w->s.bits/8,nc=w->s.channels;
	unsigned char *buf=malloc((size_t)CHUNK*w->s.stride);
	Frame told=0;
	for (Frame at=0;buf && at<w->s.frames && !wave_stop;) {
		int n=w->s.frames-at>CHUNK?CHUNK:(int)(w->s.frames-at);
		if (pread(w->s.fd,buf,(size_t)n*w->s.stride,w->s.offset+at*w->s.stride)!=(ssize_t)n*w->s.stride) break;
		for (int i=0;i<n;i+=WAVE_BIN) {
			int m=(n-i>WAVE_BIN?WAVE_BIN:n-i)*nc,low=32767,high=-32768;
			const unsigned char *p=buf+(size_t)i*w->s.stride+step;
			for (int k=0;k<m;k++,p+=step) {
				int v=wave_sample(p);
				if (v<low) low=v;
				if (v>high) high=v;
			}
			Frame bin=(at+i)/WAVE_BIN;
			struct wave_range *c=w->coarse+bin/WAVE_GROUP;
			w->fine[bin]=(struct wave_range){low,high};
			if (bin%WAVE_GROUP==0) *c=w->fine[bin];
			if (low<c->low) c->low=low;
			if (high>c->high) c->high=high;
		}
		at+=n;
		w->ready=(at+WAVE_BIN-1)/WAVE_BIN;
		/* A long recording appears in parts, each asked for once the last one was drawn. */
		if (at-told>w->s.frames/16 && !atomic_exchange(&wave_told,1)) {
			told=at;
			if (write(done[1],"w",1)!=1) break;
		}
	}
	free(buf);
	while (write(done[1],"W",1)<0 && errno==EINTR) {}
	return NULL;
}

static void drop_wave(struct wave *w)
{
	free(w->fine); free(w->coarse);
	*w=(struct wave){0};
}

/* The waveform of a recording. It starts to be read when it is not known yet. NULL: not now (one is read at a time). */
static struct wave *wave_of(const struct source *s)
{
	struct wave *oldest=NULL;
	for (int i=0;i<WAVES;i++) {
		struct wave *w=waves+i;
		if (w->fine && same_wave(&w->s,s)) { w->used=++wave_clock; return w; }
		if (w!=wave_reading && (!oldest || (oldest->fine && (!w->fine || w->used<oldest->used)))) oldest=w;
	}
	if (wave_reading || s->fd<0) return NULL;
	struct wave *w=oldest;
	drop_wave(w);
	w->s=*s;
	w->bins=(s->frames+WAVE_BIN-1)/WAVE_BIN;
	w->fine=malloc((size_t)w->bins*sizeof *w->fine);
	w->coarse=malloc((size_t)(w->bins/WAVE_GROUP+1)*sizeof *w->coarse);
	w->s.fd=fcntl(s->fd,F_DUPFD_CLOEXEC,3);
	w->used=++wave_clock;
	wave_stop=0;
	if (w->fine && w->coarse && w->s.fd>=0 && !pthread_create(&wave_thread,NULL,read_wave,w)) {
		wave_reading=w;
		return w;
	}
	if (w->s.fd>=0) close(w->s.fd);
	drop_wave(w);
	return NULL;
}

static void wave_finished(void)
{
	if (!wave_reading) return;
	pthread_join(wave_thread,NULL);
	close(wave_reading->s.fd);
	wave_reading->s.fd=-1;
	wave_reading->complete=wave_reading->ready==wave_reading->bins;
	wave_reading=NULL;
	wave_told=0;
}

static void free_waves(void)
{
	wave_stop=1;
	wave_finished();
	for (int i=0;i<WAVES;i++) drop_wave(waves+i);
	free(wave_pcm);
}

static void forget_wave(const struct source *s)
{
	for (int i=0;i<WAVES;i++)
		if (waves[i].fine && waves+i!=wave_reading && same_wave(&waves[i].s,s)) drop_wave(waves+i);
}

/* The lowest and highest sample for each of the pixels first..last-1. Pixel i shows the frames of the recording from
   at+i*step to at+(i+1)*step, kept within a..b (the part a clip plays). 0: nothing known yet. */
static int wave_columns(const struct source *s,double at,double step,int first,int last,Frame a,Frame b,struct wave_range *out)
{
	if (step>=WAVE_BIN) {
		const struct wave *w=wave_of(s);
		if (!w) return 0;
		Frame ready=w->ready;
		int unit=step>=2.*WAVE_BIN*WAVE_GROUP?WAVE_BIN*WAVE_GROUP:WAVE_BIN;
		const struct wave_range *bins=unit==WAVE_BIN?w->fine:w->coarse;
		if (unit!=WAVE_BIN) ready/=WAVE_GROUP;
		if (w->ready==w->bins) ready=(w->bins*WAVE_BIN+unit-1)/unit;
		for (int i=first;i<last;i++) {
			double from=fmax(a,at+i*step),to=fmin(b,at+(i+1)*step);
			Frame k=(Frame)(from/unit),end=(Frame)ceil(to/unit);
			struct wave_range r={0,0};
			if (end>ready) end=ready;
			if (to>from && k<end) for (r=bins[k++];k<end;k++) {
				if (bins[k].low<r.low) r.low=bins[k].low;
				if (bins[k].high>r.high) r.high=bins[k].high;
			}
			out[i]=r;
		}
		return 1;
	}
	Frame from=(Frame)fmax(a,floor(at+first*step)-1),to=(Frame)fmin(b,ceil(at+last*step)+2);
	if (to<=from) return 0;
	size_t need=(size_t)(to-from)*s->stride;
	if (need>wave_pcm_size) {
		unsigned char *p=realloc(wave_pcm,need);
		if (!p) return 0;
		wave_pcm=p; wave_pcm_size=need;
	}
	if (pread(s->fd,wave_pcm,need,s->offset+from*s->stride)!=(ssize_t)need) return 0;
	int bytes=s->bits/8;
	for (int i=first;i<last;i++) {
		double x0=fmax(from,at+i*step),x1=fmin(to-1,at+(i+1)*step);
		int low=32767,high=-32768;
		if (x1<x0) { out[i]=(struct wave_range){0,0}; continue; }
		for (int c=0;c<s->channels;c++) {
			const unsigned char *p=wave_pcm+(c+1)*bytes-from*s->stride;
			/* Between two frames the picture is a straight line. */
			for (int k=0;k<2;k++) {
				double x=k?x1:x0;
				Frame f=(Frame)x,next=f+1<to?f+1:f;
				int l=wave_sample(p+f*s->stride),v=l+(int)lround((wave_sample(p+next*s->stride)-l)*(x-f));
				if (v<low) low=v;
				if (v>high) high=v;
			}
			for (Frame f=(Frame)x0+1;f<=x1;f++) {
				int v=wave_sample(p+f*s->stride);
				if (v<low) low=v;
				if (v>high) high=v;
			}
		}
		out[i]=(struct wave_range){low,high};
	}
	return 1;
}

/* Columns of one colour, row by row: rows top[i]..end[i]-1 at x+i. */
static void wave_fill(struct vk_canvas *cv,int x,int n,const int *top,const int *end,uint32_t color)
{
	int y0=cv->h,y1=0;
	if (x<0 || n<1 || x+n>cv->w) return;
	for (int i=0;i<n;i++) {
		if (top[i]<y0) y0=top[i];
		if (end[i]>y1) y1=end[i];
	}
	if (y0<vk_top(cv)) y0=vk_top(cv);
	if (y1>vk_bottom(cv)) y1=vk_bottom(cv);
	struct vk_clip b={x,y0,x+n,y1},k;
	if (y0>=y1) return;
	if (cv->page && vk_note(cv,vk_number(vk_number(n,top,n*sizeof *top),end,n*sizeof *end),b,(struct vk_clip){0},color)) return;
	/* Eight pixels at a time: the waveform of a maximised window at scale 2 has three million of them. */
	typedef int lane8 __attribute__((vector_size(32),aligned(4),may_alias));
	const lane8 paint=(lane8){0}+(int)color;
	for (int part=0;vk_next(cv,&part,b,&k);) for (int y=k.y0;y<k.y1;y++) {
		uint32_t *row=vk_row(cv,y)+x;
		int i=k.x0-x,n=k.x1-x;
		for (;i+8<=n;i+=8) {
			lane8 *to=(lane8 *)(row+i),in=(y>=*(const lane8 *)(top+i)) & (y<*(const lane8 *)(end+i));
			*to=(*to&~in)|(paint&in);
		}
		for (;i<n;i++) if (y>=top[i] && y<end[i]) row[i]=color;
	}
}
