/* VMP1–9: little-endian 64-bit fields, then length-delimited names and inline PCM.
   VMP3 also stores independent instrument tracks without PCM payloads.
   Up to 9 each row has one recording, which all its clips play. VMPA (10) lists the recordings by themselves, each once.
   Rows, clips and drum pads give a place in that list. A song is written as the oldest format that holds it.
   No project-supplied path is opened. Validate all counts before using them.
   VME1–9, A: the same without the PCM, for the autosave (edits_save). */
#include "arrange.h"
#include <errno.h>
#include <stdlib.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { NEWEST=10 };
static const char versions[]="0123456789A";

void empty_session(struct session *d)
{
	memset(d,0,sizeof *d);
	for (int i=0;i<SOURCES;i++) d->sources[i].fd=-1;
}

void release_source(struct session *d,int i)
{
	if (d->sources[i].fd>=0) close(d->sources[i].fd);
	d->sources[i]=(struct source){.fd=-1};
	free(d->hits[i]);
	d->hits[i]=NULL;
	d->hit_len[i]=0;
	d->names[i][0]=0;
}

void release_sources(struct session *d)
{
	for (int i=0;i<SOURCES;i++) release_source(d,i);
}

/* Cache the first second of an imported drum sample outside the render loop. */
int cache_hit(struct session *d,int id)
{
	if (id<0 || id>=SOURCES || d->sources[id].fd<0) return 0;
	if (d->hits[id]) return 1;
	struct source *src=&d->sources[id];
	int n=src->frames<src->rate?src->frames:src->rate;
	float *v=calloc(n+1,sizeof *v);
	if (!v) return 0;
	unsigned char buf[8192];
	for (int i=0;i<n;) {
		int count=n-i<1024?n-i:1024;
		int bytes=count*src->stride;
		if (pread(src->fd,buf,bytes,src->offset+i*src->stride)!=bytes) { free(v); return 0; }
		for (int j=0;j<count;j++,i++)
			for (int c=0;c<src->channels;c++)
				v[i]+=sample32(buf+j*src->stride+c*src->bits/8,src->bits)/(2147483648.*src->channels);
	}
	d->hit_len[id]=n;
	d->hits[id]=v;
	return 1;
}

/* The file through a buffer: a song has some ten thousand fields of eight bytes, and each was a system call. */
struct io { int fd,writing; int at,have; unsigned char buf[16384]; };
static int put_out(struct io *io)
{
	int n=io->at;
	io->at=0;
	return write(io->fd,io->buf,n)==n;
}

static int data(struct io *io,void *p,size_t n)
{
	unsigned char *b=p;
	if (io->writing) {
		if (io->at+n>sizeof io->buf && !put_out(io)) return 0;
		if (n>sizeof io->buf) return write(io->fd,b,n)==(ssize_t)n;
		memcpy(io->buf+io->at,b,n);
		io->at+=n;
		return 1;
	}
	while (n) {
		if (io->at==io->have) {
			ssize_t got=read(io->fd,io->buf,sizeof io->buf);
			io->at=0;
			io->have=got>0?got:0;
			if (got<=0) return 0;
		}
		size_t k=(size_t)(io->have-io->at)<n?(size_t)(io->have-io->at):n;
		memcpy(b,io->buf+io->at,k);
		io->at+=k; b+=k; n-=k;
	}
	return 1;
}

/* Where in the file the next field is. */
static Frame place_in(const struct io *io) { return lseek(io->fd,0,SEEK_CUR)-(io->have-io->at); }
static int skip(struct io *io,Frame bytes)
{
	Frame to=place_in(io)+bytes;
	io->at=io->have=0;
	return lseek(io->fd,to,SEEK_SET)==to;
}

/* `count`: how many recordings the file has. */
static int metadata(struct io *io,struct song *s,int version,int *count)
{
	static const int lo[ADVANCED]={50,-12,-99,0,-36,-100,0,0,-12,-12,-12,200,0,0,30,0,-48,1,1,10};
	static const int hi[ADVANCED]={200,12,99,1,12,100,5000,5000,12,12,12,2500,100,90,500,80,0,12,100,500};
	Frame v;
#define FIELD(x,min,max) do { v=(x); if (!data(io,&v,8) || v<(min) || v>(max)) return 0; (x)=v; } while (0)
	FIELD(s->tracks,1,TRACKS);
	if (version>=10) FIELD(*count,0,SOURCES);
	else *count=s->tracks;
	FIELD(s->n,0,CLIPS);                            /* 0: every row is empty (possible since 2026-12-22) */
	FIELD(s->bpm,40,240);
	FIELD(s->fx.disabled,0,31);
	FIELD(s->fx.tail,0,1);
	int stride=version>=8?PATTERN_STEPS:version>=4?32:STEPS;
	int seen=0;
	for (int i=0;i<4;i++) {
		FIELD(s->fx.order[i],1,4);
		seen|=1<<s->fx.order[i];
	}
	if (seen!=30) return 0;
	for (int i=0;i<ADVANCED;i++) FIELD(s->fx.v[i],lo[i],hi[i]);
	if (version>=2) {
		FIELD(s->fx.v[ADVANCED],0,1);
		for (int i=EQ_FIRST;i<PARAMS;i++) FIELD(s->fx.v[i],-12,12);
	}
	for (int i=0;i<BANKS*STEPS;i++) FIELD(s->steps[i],0,65535);
	for (int i=0;i<BARS;i++) FIELD(s->bars[i],0,BANKS-1);
	if (version>=3) for (int i=0;i<s->tracks;i++) {
		struct sequence *seq=&s->sequence[i];
		FIELD(seq->instrument,AUDIO_TRACK,(version>=4?REED_TRACK:SYNTH_TRACK));
		if (!seq->instrument) continue;
		FIELD(seq->octave,(version>=4?1:2),6);
		int patterns=version>=4?PATTERNS:BANKS;
		for (int j=0;j<patterns*stride;j++) {
			int k=j/stride*PATTERN_STEPS+j%stride;
			if (seq->instrument==BEAT_TRACK) FIELD(seq->steps[k],0,(version>=4?63:7));
			else { FIELD(seq->steps[k],0,(version>=4?INT64_MAX:65528)); if (seq->steps[k]&7) return 0; }
		}
		for (int k=0;k<BARS;k++) FIELD(seq->bars[k],0,BANKS-1);
	}
	for (int i=0;i<=TRACKS;i++) {
		struct strip *m=&s->mixer[i];
		FIELD(m->gain,-60,12);
		FIELD(m->pan,-100,100);
		FIELD(m->send,0,100);
		FIELD(m->mute,0,1);
		FIELD(m->solo,0,1);
		for (int k=0;k<STEPS;k++) FIELD(m->automation[k],-100,0);
	}
	for (int i=0;i<s->n;i++) {
		struct clip *c=&s->clips[i];
		FIELD(c->track,0,s->tracks-1);
		FIELD(c->at,0,MAX_FRAMES);
		FIELD(c->start,0,MAX_FRAMES);
		FIELD(c->len,1,MAX_FRAMES-c->at);
		FIELD(c->fadein,0,c->len);
		FIELD(c->fadeout,0,c->len);
		FIELD(c->gain,-36,12);
	}
	if (version>=4) {
		FIELD(s->beats,0,4);
		if (s->beats==1) return 0;
		FIELD(s->master,-60,12);
		for (int i=0;i<s->tracks;i++) {
			struct sequence *q=&s->sequence[i];
			FIELD(s->color[i],0,TRACKS);
			if (!data(io,s->title[i],sizeof s->title[i]) || s->title[i][47]) return 0;
			FIELD(s->mixer[i].room,0,100);
			FIELD(q->kit,0,2);
			if (version>=7) {
				FIELD(q->patch,0,0xfffffff);
				FIELD(q->strum,0,2);
				FIELD(q->stagger,0,60);
				FIELD(q->humanize,0,40);
				if (q->patch && !q->instrument) return 0;
			}
			for (int d=0;d<PADS;d++) {
				FIELD(q->pad_gain[d],-60,12);
				FIELD(q->pad_pitch[d],-12,12);
				FIELD(q->pad_sound[d],0,PADS+*count);
			}
			for (int b=0;b<PATTERNS;b++) FIELD(q->length[b],0,stride);
			FIELD(q->swing,0,60);
			FIELD(q->brightness,0,100);
			if (!q->instrument) continue;
			if (version>=5 && q->instrument!=BEAT_TRACK) {
				for (int j=0;j<PATTERNS*stride;j++) {
					int k=j/stride*PATTERN_STEPS+j%stride;
					FIELD(q->ties[k],0,INT64_MAX);
					uint64_t common=k%PATTERN_STEPS?q->steps[k-1]&q->steps[k]:0;
					if (q->ties[k]&~common) return 0;
				}
			}
			for (int b=0;b<PATTERNS;b++)
				if (!data(io,q->velocity+b*PATTERN_STEPS,stride)) return 0;
			for (int k=0;k<PATTERNS*PATTERN_STEPS;k++) if (q->velocity[k]>127) return 0;
		}
		for (int i=0;i<s->n;i++) {
			struct clip *c=&s->clips[i];
			FIELD(c->pattern,0,PATTERNS);
			if (version>=6) {
				FIELD(c->color,0,TRACKS);
				if (!data(io,c->title,sizeof c->title) || c->title[47]) return 0;
			}
			if (c->pattern && !s->sequence[c->track].instrument) return 0;
			if (c->start>MAX_FRAMES-c->len) return 0;
		}
	}
	if (version>=8) {
		FIELD(s->tonic,0,11);
		for (int i=0;i<s->tracks;i++) for (int k=0;k<PADS;k++) {
			FIELD(s->sequence[i].lane_swing[k],0,60);
			FIELD(s->sequence[i].lane_patch[k],0,0xfffffff);
		}
	}
	if (version>=9) {
		for (int k=0;k<2;k++) FIELD(s->returns[k],-60,12);
		for (int i=0;i<s->tracks;i++) {
			struct sequence *q=s->sequence+i;
			struct strip *m=s->mixer+i;
			FIELD(q->shape,0,3); FIELD(q->attack,0,100); FIELD(q->release,0,100);
			FIELD(q->lfo,0,100); FIELD(q->cutoff,0,100); FIELD(q->tune,-12,12); FIELD(q->offset,0,100);
			for (int j=0;j<SLOTS;j++) {
				FIELD(m->chain[j].kind,0,WOW);
				FIELD(m->chain[j].amount,0,100);
				FIELD(m->chain[j].bypass,0,1);
			}
			FIELD(m->frozen_from,0,(version>=10?s->tracks:i));
			if (m->frozen_from==i+1) return 0;
			FIELD(m->enabled,0,(1<<LANES)-1);
			for (int j=0;j<LANES;j++) if (m->enabled&(1u<<j)) {
				if (!data(io,m->curve[j],POINTS)) return 0;
				for (int k=0;k<POINTS;k++) if (m->curve[j][k]>100) return 0;
			}
		}
	}
	if (version>=10) {
		FIELD(s->format.rate,1,768000);
		FIELD(s->format.channels,1,2);
		FIELD(s->format.bits,16,32);
		if (s->format.bits%8) return 0;
	}
	for (int i=0;i<s->tracks;i++) {
		if (io->writing && version<10) break;
		if (version<10) s->own[i]=i;
		else if (!s->sequence[i].instrument) FIELD(s->own[i],0,*count-1);
		if (!io->writing) s->key[i]=new_key();
	}
	for (int i=0;i<s->n;i++) {
		struct clip *c=s->clips+i;
		if (io->writing && version<10) break;
		if (version<10) c->source=c->track;
		else if (!s->sequence[c->track].instrument) FIELD(c->source,0,*count-1);
	}
	extent(s);
	FIELD(s->a,0,s->length);
	FIELD(s->b,s->a,s->length);
	return 1;
}

static int header(struct io *io,struct source *src,char *name)
{
	Frame v,n=strlen(name);
	FIELD(n,1,255);
	if (!data(io,name,n) || memchr(name,0,n) || memchr(name,'/',n)) return 0;
	name[n]=0;
	FIELD(src->channels,1,2);
	FIELD(src->rate,1,768000);
	FIELD(src->bits,16,32);
	if (src->bits%8) return 0;
	src->stride=src->channels*src->bits/8;
	FIELD(src->frames,1,MAX_FRAMES);
	return 1;
}
#undef FIELD

/* Whether each row has one recording, as the formats up to 9 have it. */
static int simple(const struct session *d,const struct song *s)
{
	int rows=0;                             /* a bit for each audio row */
	for (int i=0;i<s->tracks;i++) {
		if (s->mixer[i].frozen_from>i) return 0;
		if (!s->sequence[i].instrument) rows|=1<<i;
	}
	const struct source *first=d->sources+s->own[0];
	if ((rows&1) && (first->channels!=s->format.channels || first->bits!=s->format.bits)) return 0;
	for (int i=0;i<s->n;i++) {
		const struct clip *c=s->clips+i;
		if ((rows>>c->track&1) && c->source!=s->own[c->track]) return 0;
	}
	for (int i=0;i<s->tracks;i++) for (int k=0;k<PADS;k++) {
		int id=s->sequence[i].pad_sound[k]-PADS-1,found=id<0;
		for (int j=0;j<s->tracks;j++) found|=(rows>>j&1) && s->own[j]==id;
		if (!found) return 0;
	}
	return 1;
}

static int place(const int *list,int n,int id)
{
	for (int i=0;i<n;i++) if (list[i]==id) return i;
	return -1;
}

/* The recordings a project file of the song holds, in their order there. -1: the place of an instrument's row, which old
   formats have. */
int project_list(const struct session *d,const struct song *s,int list[SOURCES])
{
	int n=0,old=simple(d,s);
	for (int i=0;i<s->tracks;i++) {
		int id=s->sequence[i].instrument?-1:s->own[i];
		if (old || (id>=0 && place(list,n,id)<0)) list[n++]=id;
	}
	if (old) return n;
	for (int i=0;i<s->n && n<SOURCES;i++) {
		const struct clip *c=s->clips+i;
		if (!s->sequence[c->track].instrument && place(list,n,c->source)<0) list[n++]=c->source;
	}
	for (int i=0;i<s->tracks;i++) for (int k=0;k<PADS && n<SOURCES;k++) {
		int id=s->sequence[i].pad_sound[k]-PADS-1;
		if (id>=0 && place(list,n,id)<0) list[n++]=id;
	}
	return n;
}

/* The oldest format that holds the song. */
static int version_of(const struct session *d,const struct song *s)
{
	if (!simple(d,s)) return NEWEST;
	int version=1;
	for (int i=ADVANCED;i<PARAMS;i++) if (s->fx.v[i]) version=2;
	for (int i=0;i<s->tracks;i++) if (s->sequence[i].instrument || s->title[i][0] || s->color[i] || s->mixer[i].room) version=4;
	if (s->master || s->beats) version=4;
	for (int i=0;i<s->tracks;i++) for (int k=0;k<PATTERNS*PATTERN_STEPS;k++)
		if (s->sequence[i].ties[k]) version=5;
	for (int i=0;i<s->n;i++) if (s->clips[i].color || s->clips[i].title[0]) version=6;
	for (int i=0;i<s->tracks;i++) {
		const struct sequence *q=s->sequence+i;
		if (q->patch || q->strum || q->stagger || q->humanize) version=7;
	}
	if (s->tonic) version=8;
	for (int i=0;i<s->tracks;i++) {
		const struct sequence *q=s->sequence+i;
		for (int k=0;k<PADS;k++) if (q->lane_swing[k] || q->lane_patch[k]) version=8;
		for (int b=0;b<PATTERNS;b++) {
			if (q->length[b]>32) version=8;
			for (int k=b*PATTERN_STEPS+32;k<(b+1)*PATTERN_STEPS;k++)
				if (q->steps[k] || q->velocity[k]) version=8;
		}
	}
	if (s->returns[0] || s->returns[1]) version=9;
	for (int i=0;i<s->tracks;i++) {
		const struct sequence *q=s->sequence+i;
		if (q->shape || q->attack || q->release || q->lfo || q->cutoff || q->tune || q->offset || s->mixer[i].enabled || s->mixer[i].frozen_from) version=9;
		for (int j=0;j<SLOTS;j++) if (s->mixer[i].chain[j].kind) version=9;
	}
	return version;
}

/* `from` NULL: the whole project. Else its edits, where `from` tells which recording of a full copy each one is. */
static int save(const char *path,const struct session *d,const struct song *song,const int *from)
{
	static const struct source none={.fd=-1,.frames=1};
	int list[SOURCES],n=project_list(d,song,list),version=version_of(d,song);
	struct song s=*song;
	for (int i=0;i<s.tracks;i++) {
		s.own[i]=s.sequence[i].instrument?0:place(list,n,s.own[i]);
		for (int k=0;k<PADS;k++) {
			int *sound=s.sequence[i].pad_sound+k;
			if (*sound>PADS) *sound=PADS+1+place(list,n,*sound-PADS-1);
		}
	}
	for (int i=0;i<s.n;i++) s.clips[i].source=s.sequence[s.clips[i].track].instrument?0:place(list,n,s.clips[i].source);
	struct io io;
	io.fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0664);  /* (as every export: V-Music is another user) */
	io.writing=1; io.at=io.have=0;
	if (io.fd<0) return errno==EEXIST?-1:0;
	char magic[]={'V','M',from?'E':'P',versions[version]};
	int ok=data(&io,magic,4) && metadata(&io,&s,version,&n);
	for (int i=0;ok && i<n;i++) {
		int id=list[i];
		struct source src=id<0?none:d->sources[id];
		char name[256];
		snprintf(name,sizeof name,"%s",id<0?"Instrument":d->names[id]);
		if (id<0) { src.rate=s.format.rate; src.channels=s.format.channels; src.bits=s.format.bits; }
		if (from) {
			int64_t in=id<0?-1:from[id];
			ok=data(&io,&in,8);
		}
		ok=ok && header(&io,&src,name);
		if (id<0 || from) continue;
		Frame bytes=src.frames*src.stride;
		unsigned char buf[65536];
		for (Frame p=0;ok && p<bytes;) {
			int n=bytes-p>65536?65536:bytes-p;
			ok=pread(src.fd,buf,n,src.offset+p)==n && data(&io,buf,n);
			p+=n;
		}
		struct stat st;
		ok=ok && !fstat(src.fd,&st) && st.st_size==src.original.st_size &&
		   st.st_mtim.tv_sec==src.original.st_mtim.tv_sec && st.st_mtim.tv_nsec==src.original.st_mtim.tv_nsec;
	}
	ok=ok && put_out(&io) && !fsync(io.fd);
	if (close(io.fd)) ok=0;
	if (!ok) unlink(path);
	return ok;
}

int project_save(const char *path,const struct session *d,const struct song *song)
{
	return save(path,d,song,NULL);
}

int edits_save(const char *path,const struct session *d,const struct song *song,const int from[SOURCES])
{
	return save(path,d,song,from)==1;
}

static int fits(const struct song *s,struct session *d)
{
	for (int i=0;i<s->tracks;i++) {
		if (!s->sequence[i].instrument && d->sources[s->own[i]].fd<0) return 0;
		for (int pad=0;pad<PADS;pad++) {
			int id=s->sequence[i].pad_sound[pad]-PADS-1;
			if (id>=0 && !cache_hit(d,id)) return 0;
		}
	}
	for (int i=0;i<s->n;i++) {
		struct clip c=s->clips[i];
		if (!s->sequence[c.track].instrument && (d->sources[c.source].fd<0 || c.start+c.len>d->sources[c.source].frames)) return 0;
	}
	return 1;
}

/* `full` NULL: a project. Else the edits made to that one, whose recordings the result shares. */
static int load(const char *path,const struct session *full,struct session *d,struct song *song)
{
	struct io io;
	io.fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK); io.writing=io.at=io.have=0;
	if (io.fd<0) return 0;
	struct stat st;
	char magic[5]={0};
	struct song s={0};
	struct session loaded;
	int n=0,version=0;
	empty_session(&loaded);
	int ok=!fstat(io.fd,&st) && S_ISREG(st.st_mode) && data(&io,magic,4) && !memcmp(magic,full?"VME":"VMP",3);
	if (ok) for (version=NEWEST;version && versions[version]!=magic[3];) version--;
	ok=version && metadata(&io,&s,version,&n);
	for (int i=0;ok && i<n;i++) {
		struct source src={.fd=-1};
		int64_t id=-1;
		ok=(!full || data(&io,&id,8)) && header(&io,&src,loaded.names[i]);
		if (!ok) break;
		if (version<10 && !i) s.format=(struct source){.fd=-1,.rate=src.rate,.channels=src.channels,.bits=src.bits};
		if (src.rate!=s.format.rate) { ok=0; break; }
		if (version<10 && s.sequence[i].instrument) { loaded.names[i][0]=0; continue; }
		if (full) {
			const struct source *f=id>=0 && id<SOURCES?full->sources+id:NULL;
			ok=f && f->fd>=0 && f->frames==src.frames && f->stride==src.stride && f->bits==src.bits && f->rate==src.rate;
			if (!ok) break;
			src=*f;
			src.fd=fcntl(f->fd,F_DUPFD_CLOEXEC,3);
		} else {
			src.offset=place_in(&io);
			src.original=st;
			Frame bytes=src.frames*src.stride;
			if (src.offset<0 || bytes>st.st_size-src.offset || !skip(&io,bytes)) { ok=0; break; }
			src.fd=fcntl(io.fd,F_DUPFD_CLOEXEC,3);
		}
		ok=src.fd>=0;
		loaded.sources[i]=src;
	}
	s.format.fd=-1;
	s.format.stride=s.format.channels*s.format.bits/8;
	ok=ok && fits(&s,&loaded) && place_in(&io)==st.st_size;
	close(io.fd);
	if (!ok) { release_sources(&loaded); return 0; }
	*d=loaded;
	*song=s;
	return 1;
}

int project_load(const char *path,struct session *d,struct song *song)
{
	return load(path,NULL,d,song);
}

/* The newest edits on top of the full copy they were made from. The recordings are shared with it. */
int edits_load(const char *path,const struct session *full,struct session *d,struct song *song)
{
	return load(path,full,d,song);
}
