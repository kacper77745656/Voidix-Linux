/* Keep LAME optional. The base Voidix FFmpeg package only decodes MP3. */
#ifdef VMEDIA_LAME
#include <lame.h>
struct mp3_writer { lame_t encoder; int fd; const struct source *format; };
static int encode_mp3(void *ctx,const unsigned char *buf,int n)
{
	struct mp3_writer *w=ctx;
	const struct source *fmt=w->format;
	while (n>0) {
		float left[1024],right[1024];
		unsigned char data[9000];
		int frames=n>1024?1024:n;
		for (int i=0;i<frames;i++,buf+=fmt->stride) {
			left[i]=sample32(buf,fmt->bits)/2147483648.;
			right[i]=fmt->channels==1?left[i]:sample32(buf+fmt->bits/8,fmt->bits)/2147483648.;
		}
		int bytes=lame_encode_buffer_ieee_float(w->encoder,left,right,frames,data,sizeof data);
		if (bytes<0 || write(w->fd,data,bytes)!=bytes) return 0;
		n-=frames;
	}
	return 1;
}

static int write_mp3(const char *path,struct render *r)
{
	int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
	if (fd<0) return errno==EEXIST?-1:0;
	lame_t encoder=lame_init();
	struct mp3_writer w={encoder,fd,r->s};
	int ok=encoder && !lame_set_num_channels(encoder,r->s->channels) &&
	       !lame_set_in_samplerate(encoder,r->s->rate) && !lame_set_brate(encoder,192) &&
	       !lame_set_bWriteVbrTag(encoder,0) && !lame_init_params(encoder) && process_audio(r,encode_mp3,&w);
	unsigned char data[9000];
	int bytes=ok?lame_encode_flush(encoder,data,sizeof data):-1;
	ok=bytes>=0 && write(fd,data,bytes)==bytes && !fsync(fd);
	if (encoder) lame_close(encoder);
	if (close(fd)) ok=0;
	if (!ok) unlink(path);
	return ok;
}
#endif
