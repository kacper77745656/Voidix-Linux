/* VMP1–9: little-endian 64-bit fields, then length-delimited names and inline PCM.
   VMP3 also stores independent instrument tracks without PCM payloads.
   No project-supplied path is opened. Validate all counts before using them.
   VME1–9: the same without the PCM, for the autosave (edits_save). */
#include "arrange.h"
#include <errno.h>
#include <stdlib.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

void release_sources(struct session *d,int first,int end)
{
	for (int i=first;i<end;i++) {
		if (d->sources[i].fd>=0) close(d->sources[i].fd);
		d->sources[i].fd=-1;
		free(d->hits[i]);
		d->hits[i]=NULL;
		d->hit_len[i]=0;
	}
}

/* Cache the first second of an imported drum sample outside the render loop. */
int cache_hit(struct session *d,int id)
{
	if (id<0 || id>=TRACKS || d->sources[id].fd<0) return 0;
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

struct io { int fd,writing; };
static int data(struct io io,void *p,size_t n)
{
	return (io.writing?write(io.fd,p,n):read(io.fd,p,n))==(ssize_t)n;
}

static int metadata(struct io io,struct song *s,int version)
{
	static const int lo[ADVANCED]={50,-12,-99,0,-36,-100,0,0,-12,-12,-12,200,0,0,30,0,-48,1,1,10};
	static const int hi[ADVANCED]={200,12,99,1,12,100,5000,5000,12,12,12,2500,100,90,500,80,0,12,100,500};
	Frame v;
#define FIELD(x,min,max) do { v=(x); if (!data(io,&v,8) || v<(min) || v>(max)) return 0; (x)=v; } while (0)
	FIELD(s->tracks,1,TRACKS);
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
				FIELD(q->pad_sound[d],0,PADS+s->tracks);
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
			FIELD(m->frozen_from,0,i);
			FIELD(m->enabled,0,(1<<LANES)-1);
			for (int j=0;j<LANES;j++) if (m->enabled&(1u<<j)) {
				if (!data(io,m->curve[j],POINTS)) return 0;
				for (int k=0;k<POINTS;k++) if (m->curve[j][k]>100) return 0;
			}
		}
	}
	extent(s);
	FIELD(s->a,0,s->length);
	FIELD(s->b,s->a,s->length);
	return 1;
}

static int header(struct io io,struct source *src,char *name)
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

/* The oldest format that holds the song. */
static int version_of(const struct song *s)
{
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

int project_save(const char *path,const struct session *d,const struct song *song)
{
	struct song s=*song;
	struct io io={open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600),1};
	if (io.fd<0) return errno==EEXIST?-1:0;
	int version=version_of(&s);
	char magic[]="VMP1";
	magic[3]='0'+version;
	int ok=write(io.fd,magic,4)==4 && metadata(io,&s,version);
	for (int i=0;ok && i<s.tracks;i++) {
		struct source src=d->sources[i];
		char name[256];
		memcpy(name,d->names[i],256);
		ok=header(io,&src,name);
		if (s.sequence[i].instrument) continue;
		Frame bytes=src.frames*src.stride;
		unsigned char buf[65536];
		for (Frame p=0;ok && p<bytes;) {
			int n=bytes-p>65536?65536:bytes-p;
			ok=pread(src.fd,buf,n,src.offset+p)==n && data(io,buf,n);
			p+=n;
		}
		struct stat st;
		ok=ok && !fstat(src.fd,&st) && st.st_size==src.original.st_size &&
		   st.st_mtim.tv_sec==src.original.st_mtim.tv_sec && st.st_mtim.tv_nsec==src.original.st_mtim.tv_nsec;
	}
	ok=ok && !fsync(io.fd);
	if (close(io.fd)) ok=0;
	if (!ok) unlink(path);
	return ok;
}

/* Everything but the recordings: `from` names the track of a full copy that has the one of each track. */
int edits_save(const char *path,const struct session *d,const struct song *song,const int from[TRACKS])
{
	struct song s=*song;
	struct io io={open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600),1};
	if (io.fd<0) return 0;
	int version=version_of(&s);
	char magic[]="VME1";
	magic[3]='0'+version;
	int ok=data(io,magic,4) && metadata(io,&s,version);
	for (int i=0;ok && i<s.tracks;i++) {
		struct source src=d->sources[i];
		char name[256];
		int64_t id=from[i];
		memcpy(name,d->names[i],256);
		ok=data(io,&id,8) && header(io,&src,name);
	}
	ok=ok && !fsync(io.fd);
	if (close(io.fd)) ok=0;
	if (!ok) unlink(path);
	return ok;
}

static int clips_fit(const struct song *s,const struct session *d)
{
	for (int i=0;i<s->n;i++) {
		struct clip c=s->clips[i];
		if (!s->sequence[c.track].instrument && c.start+c.len>d->sources[c.track].frames) return 0;
	}
	return 1;
}

static int load_hits(const struct song *s,struct session *d)
{
	for (int i=0;i<s->tracks;i++) for (int pad=0;pad<PADS;pad++) {
		int id=s->sequence[i].pad_sound[pad]-PADS-1;
		if (id>=0 && !cache_hit(d,id)) return 0;
	}
	return 1;
}

/* The newest edits on top of the full copy they were made from. The recordings are shared with it. */
int edits_load(const char *path,const struct session *full,int tracks,struct session *d,struct song *song)
{
	struct io io={open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK),0};
	if (io.fd<0) return 0;
	struct stat st;
	char magic[4];
	struct song s={0};
	struct session loaded={0};
	int opened=0;
	int ok=!fstat(io.fd,&st) && S_ISREG(st.st_mode) && data(io,magic,4) &&
	       !memcmp(magic,"VME",3) && magic[3]>='1' && magic[3]<='9' && metadata(io,&s,magic[3]-'0');
	for (int i=0;ok && i<s.tracks;i++) {
		struct source *src=loaded.sources+i;
		int64_t id;
		ok=data(io,&id,8) && header(io,src,loaded.names[i]) && src->rate==loaded.sources[0].rate;
		if (!ok) break;
		src->fd=-1;
		if (!s.sequence[i].instrument) {
			const struct source *f=id>=0 && id<tracks?full->sources+id:NULL;
			ok=f && f->fd>=0 && f->frames==src->frames && f->stride==src->stride && f->bits==src->bits && f->rate==src->rate;
			if (!ok) break;
			*src=*f;
			ok=(src->fd=fcntl(f->fd,F_DUPFD_CLOEXEC,3))>=0;
		}
		opened++;
	}
	ok=ok && clips_fit(&s,&loaded) && load_hits(&s,&loaded) && lseek(io.fd,0,SEEK_CUR)==st.st_size;
	close(io.fd);
	if (!ok) { release_sources(&loaded,0,opened); return 0; }
	*d=loaded;
	*song=s;
	return 1;
}

int project_load(const char *path,struct session *d,struct song *song)
{
	struct io io={open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK),0};
	if (io.fd<0) return 0;
	struct stat st;
	char magic[4];
	struct song s={0};
	struct session loaded={0};
	int opened=0;
	int ok=!fstat(io.fd,&st) && S_ISREG(st.st_mode) && data(io,magic,4) &&
	       !memcmp(magic,"VMP",3) && magic[3]>='1' && magic[3]<='9' && metadata(io,&s,magic[3]-'0');
	for (int i=0;ok && i<s.tracks;i++) {
		struct source *src=loaded.sources+i;
		if (!header(io,src,loaded.names[i]) || src->rate!=loaded.sources[0].rate) { ok=0; break; }
		if (s.sequence[i].instrument) {
			src->fd=-1;
			opened++;
			continue;
		}
		src->offset=lseek(io.fd,0,SEEK_CUR);
		Frame bytes=src->frames*src->stride;
		if (src->offset<0 || bytes>st.st_size-src->offset || lseek(io.fd,bytes,SEEK_CUR)<0 ||
		    (src->fd=fcntl(io.fd,F_DUPFD_CLOEXEC,3))<0) { ok=0; break; }
		src->original=st;
		opened++;
	}
	ok=ok && clips_fit(&s,&loaded) && load_hits(&s,&loaded) && lseek(io.fd,0,SEEK_CUR)==st.st_size;
	close(io.fd);
	if (!ok) { release_sources(&loaded,0,opened); return 0; }
	*d=loaded;
	*song=s;
	return 1;
}
