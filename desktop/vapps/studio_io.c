#include "studio_io.h"
#include "rec_flac.h"
#include "vaudio/proto.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>

int midi_input_open(void)
{
	const char *path=getenv("VAUDIO_SOCKET");
	struct sockaddr_un addr={.sun_family=AF_UNIX};
	snprintf(addr.sun_path,sizeof addr.sun_path,"%s",path?path:VA_SOCKET);
	int sock=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0);
	if (sock<0) return -1;
	struct timeval timeout={.tv_usec=250000};
	setsockopt(sock,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout);
	struct va_msg msg={VA_MIDI_INPUT,VA_VERSION,0};
	struct iovec iov={&msg,sizeof msg};
	char ctl[CMSG_SPACE(sizeof(int))]={0};
	struct msghdr reply={.msg_iov=&iov,.msg_iovlen=1,.msg_control=ctl,.msg_controllen=sizeof ctl};
	int fd=-1;
	if (!connect(sock,(struct sockaddr *)&addr,sizeof addr) &&
	    send(sock,&msg,sizeof msg,MSG_NOSIGNAL)==sizeof msg &&
	    recvmsg(sock,&reply,MSG_CMSG_CLOEXEC)==sizeof msg && msg.type==VA_OK) {
		struct cmsghdr *c=CMSG_FIRSTHDR(&reply);
		if (c && c->cmsg_type==SCM_RIGHTS && c->cmsg_level==SOL_SOCKET && c->cmsg_len==CMSG_LEN(sizeof fd))
			memcpy(&fd,CMSG_DATA(c),sizeof fd);
	}
	close(sock);
	return fd;
}

struct flac_writer {
	struct flac stream;
	const struct source *format;
	int fd,used;
	int16_t pcm[FLAC_BLOCK*2];
};

static int flush_block(struct flac_writer *out)
{
	uint8_t encoded[FLAC_MAX_FRAME];
	size_t n=flac_frame(&out->stream,out->pcm,out->used,encoded);
	out->used=0;
	return n && write(out->fd,encoded,n)==(ssize_t)n;
}

static int encode(void *ctx,const unsigned char *buf,int n)
{
	struct flac_writer *out=ctx;
	const struct source *fmt=out->format;
	for (int i=0;i<n;i++,buf+=fmt->stride) {
		int16_t *p=out->pcm+2*out->used;
		p[0]=sample32(buf,fmt->bits)>>16;
		p[1]=fmt->channels==1?p[0]:sample32(buf+fmt->bits/8,fmt->bits)>>16;
		if (++out->used==FLAC_BLOCK && !flush_block(out)) return 0;
	}
	return 1;
}

int write_flac(const char *path,struct render *audio)
{
	struct flac_writer out={.format=audio->s};
	out.fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
	if (out.fd<0) return errno==EEXIST?-1:0;
	out.stream.rate=audio->s->rate;
	uint8_t header[42]={'f','L','a','C',128,0,0,34};
	int ok=write(out.fd,header,sizeof header)==sizeof header && process_audio(audio,encode,&out) &&
	       (!out.used || flush_block(&out)) && out.stream.samples<(1ULL<<36);
	flac_streaminfo(&out.stream,header+8);
	ok=ok && pwrite(out.fd,header,sizeof header,0)==sizeof header && !fsync(out.fd);
	if (close(out.fd)) ok=0;
	if (!ok) unlink(path);
	return ok;
}

static int varint(const unsigned char **cursor,const unsigned char *end)
{
	int n=0;
	for (int i=0;i<4 && *cursor<end;i++) {
		int byte=*(*cursor)++;
		n=n*128+(byte&127);
		if (byte<128) return n;
	}
	return -1;
}

static const int drums[PADS]={36,38,42,39,46,49};

/* Read note attacks from standard MIDI files onto eight sixteenth-note banks. */
static int parse_midi(unsigned char *buf,size_t len,struct sequence *seq,int *bpm,int *beats)
{
	if (len<14 || memcmp(buf,"MThd\0\0\0\6\0",9) || buf[9]>1) return 0;
	int tracks=buf[10]*256+buf[11], division=buf[12]*256+buf[13];
	if (!division || division>=32768) return 0;
	const unsigned char *p=buf+14,*limit=buf+len;
	int bars=0,kind=0;
	for (int track=0;track<tracks;track++) {
		if (limit-p<8 || memcmp(p,"MTrk",4)) return 0;
		uint32_t size;
		memcpy(&size,p+4,4);
		p+=8;
		if (ntohl(size)>limit-p) return 0;
		const unsigned char *end=p+ntohl(size);
		int status=0, held[16][128]={0};
		int64_t tick=0;
		while (p<end) {
			int delta=varint(&p,end);
			if (delta<0 || p>=end) return 0;
			tick+=delta;
			if (*p>=128) status=*p++;
			if (status==255 || status==240 || status==247) {
				if (p>=end) return 0;
				int type=status==255?*p++:-1;
				int n=varint(&p,end);
				if (n<0 || n>end-p) return 0;
				if (!tick && type==81 && n==3) {
					int us=p[0]*65536+p[1]*256+p[2];
					if (us>=250000 && us<=1500000) *bpm=(60000000+us/2)/us;
				}
				if (!tick && type==88 && n==4 && p[1]==2 && p[0]>=2 && p[0]<=4) *beats=p[0];
				p+=n;
				status=0;
				continue;
			}
			if (status<128 || status>=240) return 0;
			int bytes=(status&224)==192?1:2;
			if (end-p<bytes || p[0]>=128 || (bytes==2 && p[1]>=128)) return 0;
			int key=p[0],velocity=bytes==2?p[1]:0;
			p+=bytes;
			int64_t step=(tick*4+division/2)/division;
			int count=*beats*4, channel=status&15;
			if ((status&240)==128 || ((status&240)==144 && !velocity)) {
				int k=held[channel][key]-1;
				held[channel][key]=0;
				if (k<0) continue;
				int bar=k/PATTERN_STEPS;
				uint64_t bit=1ULL<<(key-24+DRUMS);
				for (int i=k+1;i<bar*PATTERN_STEPS+count && bar*count+i%PATTERN_STEPS<step;i++) {
					if (seq->steps[i]&bit) break;
					seq->steps[i]|=bit;
					seq->ties[i]|=bit;
				}
				continue;
			}
			if ((status&240)!=144) continue;
			if (step>=PATTERNS*count) continue;
			int drum=(status&15)==9;
			int bit=key-24+DRUMS;
			if (drum) {
				for (bit=0;bit<PADS && drums[bit]!=key;bit++) {}
				if (bit==PADS) continue;
			} else if (key<24 || key>=24+PITCHES) continue;
			if (!kind) kind=drum?BEAT_TRACK:PIANO_TRACK;
			if (drum!=(kind==BEAT_TRACK)) continue;
			int bar=step/count, k=bar*PATTERN_STEPS+step%count;
			if (!drum) held[channel][key]=k+1;
			seq->ties[k]&=~(1ULL<<bit);
			seq->steps[k]|=1ULL<<bit;
			seq->velocity[k]=velocity;
			if (bar>=bars) bars=bar+1;
		}
	}
	seq->instrument=kind;
	seq->octave=1;
	return bars;
}

int read_midi(const char *path,struct sequence *seq,int *bpm,int *beats)
{
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW);
	if (fd<0) return 0;
	struct stat st;
	int bars=0;
	if (!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size>=14 && st.st_size<=4*1024*1024) {
		unsigned char *data=malloc(st.st_size);
		if (data && read(fd,data,st.st_size)==st.st_size) bars=parse_midi(data,st.st_size,seq,bpm,beats);
		free(data);
	}
	close(fd);
	return bars;
}

static void put_delta(FILE *f,unsigned ticks)
{
	unsigned char bytes[5];
	int n=0;
	bytes[n++]=ticks&127;
	while ((ticks>>=7)) bytes[n++]=128|(ticks&127);
	while (n) fputc(bytes[--n],f);
}

static void release_notes(FILE *f,int channel,unsigned *last,unsigned *off,unsigned until)
{
	for (;;) {
		int key=-1;
		for (int i=0;i<128;i++)
			if (off[i] && off[i]<=until && (key<0 || off[i]<off[key])) key=i;
		if (key<0) return;
		put_delta(f,off[key]-*last);
		*last=off[key]; off[key]=0;
		fputc(128+channel,f); fputc(key,f); fputc(0,f);
	}
}

static int midi_track(FILE *f,const struct song *s,int rate,int id)
{
	const struct sequence *seq=&s->sequence[id];
	long header=ftell(f);
	fwrite("MTrk\0\0\0\0",1,8,f);
	int channel=seq->instrument==BEAT_TRACK?9:id;
	int tempo=60000000/s->bpm;
	unsigned char meta[]={0,255,81,3,tempo>>16,tempo>>8,tempo,0,255,88,4,bar_beats(s),2,24,8};
	fwrite(meta,1,sizeof meta,f);
	unsigned last=0,off[128]={0};
	for (int j=0;j<s->n;j++) {
		const struct clip *c=&s->clips[j];
		if (c->track!=id) continue;
		Frame limit=((c->at+c->len)*s->bpm*8+rate/2)/rate;
		Frame unit=(Frame)rate*15;
		Frame first=c->start*s->bpm/unit;
		if (beat_frame(rate,s->bpm,first)<c->start) first++;
		for (Frame step=first;;step++) {
			Frame frame=beat_frame(rate,s->bpm,step);
			if (frame>=c->start+c->len) break;
			Frame at=c->at+frame-c->start;
			int count=bar_beats(s)*4;
			int pattern=c->pattern?c->pattern-1:(int)seq->bars[step/count%BARS];
			int k=pattern*PATTERN_STEPS+step%pattern_steps(s,seq,pattern);
			uint64_t mask=seq->steps[k];
			if (step!=first) mask&=~seq->ties[k];
			if (!mask) continue;
			Frame tick=(at*s->bpm*8+rate/2)/rate;
			if (step%2) tick+=seq->swing*120/100;
			if (tick>=limit) break;
			if (tick>0x0fffffff || tick<last) return 0;
			int velocity=seq->velocity[k]?seq->velocity[k]:100;
			release_notes(f,channel,&last,off,tick);
			for (uint64_t bits=mask;bits;bits&=bits-1) {
				int bit=__builtin_ctzll(bits);
				if (channel==9 && bit>=PADS) return 0;
				int key=channel==9?drums[seq->pad_sound[bit] && seq->pad_sound[bit]<=PADS?seq->pad_sound[bit]-1:bit]:12*(seq->octave+1)+bit-DRUMS;
				if (key>127 || off[key]) continue;
				int end=pattern*PATTERN_STEPS+pattern_steps(s,seq,pattern),n=1;
				while (k+n<end && (seq->ties[k+n]&(1ULL<<bit))) n++;
				put_delta(f,tick-last);
				last=tick;
				fputc(144+channel,f); fputc(key,f); fputc(velocity,f);
				Frame stop=tick+(channel==9?42:n*120-1);
				off[key]=stop<limit?stop:limit>tick?limit:tick+1;
			}
		}
	}
	release_notes(f,channel,&last,off,UINT32_MAX);
	fwrite("\0\xff\x2f\0",1,4,f);
	long end=ftell(f);
	if (end<0 || end-header>INT32_MAX || fseek(f,header+4,SEEK_SET)) return 0;
	uint32_t size=htonl(end-header-8);
	return fwrite(&size,4,1,f)==1 && !fseek(f,end,SEEK_SET);
}

int write_midi(const char *path,const struct song *song,int rate)
{
	struct song s=*song;
	int tracks=0;
	for (int i=0;i<s.tracks;i++) if (s.sequence[i].instrument) tracks++;
	if (!tracks || s.length>rate*60LL*60*4) return 0;
	for (int i=1;i<s.n;i++) {
		struct clip c=s.clips[i];
		int j=i;
		while (j && s.clips[j-1].at>c.at) { s.clips[j]=s.clips[j-1]; j--; }
		s.clips[j]=c;
	}
	int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
	if (fd<0) return errno==EEXIST?-1:0;
	FILE *f=fdopen(fd,"wb");
	if (!f) { close(fd); unlink(path); return 0; }
	unsigned char header[]={'M','T','h','d',0,0,0,6,0,1,0,tracks,1,224};
	int ok=fwrite(header,1,sizeof header,f)==sizeof header;
	for (int i=0;ok && i<s.tracks;i++) if (s.sequence[i].instrument) ok=midi_track(f,&s,rate,i);
	ok=ok && !ferror(f) && !fflush(f) && !fsync(fd);
	if (fclose(f)) ok=0;
	if (!ok) unlink(path);
	return ok;
}
