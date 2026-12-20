/* VMP1–3: little-endian 64-bit fields, then length-delimited names and inline PCM.
   VMP3 also stores independent instrument tracks without PCM payloads.
   No project-supplied path is opened. Validate all counts before using them. */
#include "arrange.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

void release_sources(struct session *d,int first,int end)
{
	for (int i=first;i<end;i++) {
		if (d->sources[i].fd>=0) close(d->sources[i].fd);
		d->sources[i].fd=-1;
	}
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
	FIELD(s->n,1,CLIPS);
	FIELD(s->bpm,40,240);
	FIELD(s->fx.disabled,0,31);
	FIELD(s->fx.tail,0,1);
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
		FIELD(seq->instrument,AUDIO_TRACK,SYNTH_TRACK);
		if (!seq->instrument) continue;
		FIELD(seq->octave,2,6);
		for (int k=0;k<BANKS*STEPS;k++) {
			if (seq->instrument==BEAT_TRACK) FIELD(seq->steps[k],0,7);
			else { FIELD(seq->steps[k],0,65528); if (seq->steps[k]&7) return 0; }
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

int project_save(const char *path,const struct session *d,const struct song *song)
{
	struct song s=*song;
	struct io io={open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600),1};
	if (io.fd<0) return errno==EEXIST?-1:0;
	int version=1;
	for (int i=ADVANCED;i<PARAMS;i++) if (s.fx.v[i]) version=2;
	for (int i=0;i<s.tracks;i++) if (s.sequence[i].instrument) version=3;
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
	       !memcmp(magic,"VMP",3) && magic[3]>='1' && magic[3]<='3' && metadata(io,&s,magic[3]-'0');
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
	for (int i=0;ok && i<s.n;i++) {
		struct clip c=s.clips[i];
		ok=c.start+c.len<=loaded.sources[c.track].frames;
	}
	ok=ok && lseek(io.fd,0,SEEK_CUR)==st.st_size;
	close(io.fd);
	if (!ok) { release_sources(&loaded,0,opened); return 0; }
	*d=loaded;
	*song=s;
	return 1;
}
