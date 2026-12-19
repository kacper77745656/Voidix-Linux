#include "editwav.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>

static uint32_t le(const unsigned char *p, int n)
{
	uint32_t x = 0;
	while (n) x = (x << 8) | p[--n];
	return x;
}

int32_t sample32(const unsigned char *p, int bits)
{
	return (int32_t)(le(p, bits/8) << (32-bits));
}

static int parse(struct source *s)
{
	unsigned char h[28];
	Frame end = s->original.st_size;
	if (!S_ISREG(s->original.st_mode) || pread(s->fd,h,12,0)!=12 || memcmp(h+8,"WAVE",4)) return 0;
	int big = !memcmp(h,"RF64",4);
	if (!big) {
		Frame size = (Frame)le(h+4,4)+8;
		if (memcmp(h,"RIFF",4) || size>end) return 0;
		end = size;
	}
	Frame bytes = 0;
	for (Frame pos=12; pos<=end-8;) {
		if (pread(s->fd,h,8,pos)!=8) return 0;
		pos += 8;
		Frame len = le(h+4,4);
		if (!memcmp(h,"data",4)) {
			if (big && len==UINT32_MAX) len = bytes;
			if (!s->stride || len<=0 || len>end-pos || len%s->stride) return 0;
			s->offset = pos;
			s->frames = len/s->stride;
			return 1;
		}
		if (len>end-pos) return 0;
		if (big && !memcmp(h,"ds64",4)) {
			if (len<28 || pread(s->fd,h,28,pos)!=28) return 0;
			bytes = (uint64_t)le(h+12,4)<<32 | le(h+8,4);
		} else if (!memcmp(h,"fmt ",4)) {
			if (len<16 || pread(s->fd,h,16,pos)!=16 || le(h,2)!=1) return 0;
			s->channels = le(h+2,2);
			s->rate = le(h+4,4);
			s->stride = le(h+12,2);
			s->bits = le(h+14,2);
			if (s->channels<1 || s->channels>2 || s->rate<1 || s->rate>768000 ||
			    (s->bits!=16 && s->bits!=24 && s->bits!=32) ||
			    s->stride!=s->channels*s->bits/8) return 0;
		}
		if (len==end-pos) break;
		pos += len+(len&1);
	}
	return 0;
}

int wav_read(struct source *s, const char *path)
{
	*s = (struct source){ .fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC) };
	if (s->fd<0) return 0;
	if (!fstat(s->fd,&s->original) && parse(s)) return 1;
	close(s->fd);
	s->fd = -1;
	return 0;
}

static int append(struct cut *out, const struct cut *in, Frame a, Frame b)
{
	for (int i=0; i<in->n && b>0; i++) {
		struct span p = in->parts[i];
		Frame start = a>0 ? a : 0, stop = b<p.count ? b : p.count;
		if (stop>start) {
			if (out->n==129) return 0;
			out->parts[out->n++] = (struct span){p.start+start,stop-start};
			out->length += stop-start;
		}
		a -= p.count;
		b -= p.count;
	}
	return 1;
}

int slice(struct cut *out, const struct cut *in, Frame a, Frame b, int remove)
{
	*out = (struct cut){0};
	if (a<0 || a>=b || b>in->length) return 0;
	if (!remove) return append(out,in,a,b);
	out->a = out->b = a;
	return append(out,in,0,a) && append(out,in,b,in->length) && out->length;
}

static int unchanged(const struct source *s)
{
	struct stat st;
	return !fstat(s->fd,&st) && st.st_size==s->original.st_size &&
	       st.st_mtim.tv_sec==s->original.st_mtim.tv_sec &&
	       st.st_mtim.tv_nsec==s->original.st_mtim.tv_nsec;
}

int stream(const struct source *s, const struct cut *c, Frame a, Frame b,
           int (*sink)(void *, const unsigned char *, int), void *ctx)
{
	struct cut range;
	unsigned char buf[8192];
	if (!unchanged(s) || !slice(&range,c,a,b,0)) return 0;
	for (int i=0; i<range.n; i++) {
		struct span p = range.parts[i];
		while (p.count) {
			int n = p.count>1024 ? 1024 : (int)p.count;
			int bytes = n*s->stride;
			if (pread(s->fd,buf,bytes,s->offset+p.start*s->stride)!=bytes ||
			    !sink(ctx,buf,n)) return 0;
			p.start += n;
			p.count -= n;
		}
	}
	return unchanged(s);
}

static void put(unsigned char *p, uint64_t x, int n)
{
	while (n--) { *p++ = x; x >>= 8; }
}

struct output { int fd, stride; };
static int copy_pcm(void *ctx, const unsigned char *buf, int n)
{
	struct output *o = ctx;
	return write(o->fd,buf,n*o->stride)==n*o->stride;
}

int write_wave(const struct source *s, Frame frames, const char *path, wave_render render, void *ctx)
{
	uint64_t bytes = (uint64_t)frames*s->stride;
	int big = bytes+36+(bytes&1)>UINT32_MAX;
	int len = big ? 80 : 44;
	uint64_t size = bytes+len-8+(bytes&1);
	unsigned char h[80] = {0}, *f = h+len-32;
	memcpy(h,big?"RF64":"RIFF",4);
	put(h+4,big?UINT32_MAX:size,4);
	memcpy(h+8,"WAVE",4);
	if (big) {
		memcpy(h+12,"ds64",4);
		put(h+16,28,4);
		put(h+20,size,8);
		put(h+28,bytes,8);
		put(h+36,frames,8);
	}
	memcpy(f,"fmt ",4);
	put(f+4,16,4);
	put(f+8,1,2);
	put(f+10,s->channels,2);
	put(f+12,s->rate,4);
	put(f+16,s->rate*s->stride,4);
	put(f+20,s->stride,2);
	put(f+22,s->bits,2);
	memcpy(f+24,"data",4);
	put(f+28,big?UINT32_MAX:bytes,4);
	struct output o = {open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0664),s->stride};
	if (o.fd<0) return errno==EEXIST ? -1 : 0;
	int ok = write(o.fd,h,len)==len && render(ctx,copy_pcm,&o) &&
	         (!(bytes&1) || write(o.fd,"",1)==1) && !fsync(o.fd);
	if (close(o.fd)) ok = 0;
	if (!ok) unlink(path);
	return ok;
}

struct raw { const struct source *s; const struct cut *c; };
static int original(void *ctx, wave_sink sink, void *out)
{
	struct raw *r=ctx;
	return stream(r->s,r->c,0,r->c->length,sink,out);
}

int export_wave(const struct source *s, const struct cut *c, const char *path)
{
	return write_wave(s,c->length,path,original,&(struct raw){s,c});
}
