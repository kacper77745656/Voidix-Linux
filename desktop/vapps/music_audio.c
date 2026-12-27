#include "music_audio.h"
#include <alsa/asoundlib.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <libavutil/opt.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

/* Local regular files only. No FFmpeg protocols or external URL opens. */
static int read_bytes(void *ctx, uint8_t *buf, int size)
{
	ssize_t n=read(*(int *)ctx,buf,size);
	return n>0 ? (int)n : n==0 ? AVERROR_EOF : AVERROR(errno);
}

static int64_t seek_bytes(void *ctx, int64_t offset, int whence)
{
	int fd=*(int *)ctx;
	if (whence==AVSEEK_SIZE) {
		struct stat st;
		return fstat(fd,&st) ? AVERROR(errno) : st.st_size;
	}
	off_t pos=lseek(fd,offset,whence & ~AVSEEK_FORCE);
	return pos<0 ? AVERROR(errno) : pos;
}

static void signal_ui(struct playback *p, char event)
{
	if (p->decoding || p->notify<0) return;
	while (write(p->notify,&event,1)<0 && errno==EINTR) {}
}

struct output {
	struct playback *p;
	snd_pcm_t *pcm;
	SwrContext *converter;
	AVStream *track;
	int rate, channels, format;
	int64_t target, sent, last;
	int32_t samples[1024*2];
	double floating[1024*2];
};

static int play_frame(struct output *o, AVFrame *f)
{
	struct playback *p=o->p;
	if (f->sample_rate!=o->rate || f->format!=o->format || f->ch_layout.nb_channels!=o->channels) return 0;
	int skip=0;
	if (o->target>0 && f->best_effort_timestamp!=AV_NOPTS_VALUE) {
		int64_t delta=av_sat_sub64(o->target,f->best_effort_timestamp);
		int64_t frames=av_rescale_q(delta,o->track->time_base,(AVRational){1,o->rate});
		if (frames>=f->nb_samples) return 1;
		if (frames>0) skip=frames;
	}
	o->target=0;
	int bytes=av_get_bytes_per_sample(f->format), planar=av_sample_fmt_is_planar(f->format);
	for (int i=skip;i<f->nb_samples && !p->stop;) {
		const uint8_t *in[2]={0};
		for (int c=0;c<(planar?o->channels:1);c++)
			in[c]=f->extended_data[c]+(size_t)i*bytes*(planar?1:o->channels);
		int n=f->nb_samples-i;
		if (n>1024) n=1024;
		uint8_t *buf=p->output?(uint8_t *)o->floating:(uint8_t *)o->samples;
		if (p->decoding) {
			int limit=1024LL*o->rate/p->output_rate;
			if (n>limit) n=limit?limit:1;
			int got=swr_convert(o->converter,&buf,1024,in,n);
			if (got<0 || write(p->output_fd,buf,got*4*o->channels)!=got*4*o->channels) return 0;
			o->sent+=got;
			i+=n;
			continue;
		}
		if (swr_convert(o->converter,&buf,n,in,n)!=n) return 0;
		if (p->output) {
			if (p->end>p->start) {
				int64_t left=av_rescale(p->end-p->start,o->rate,AV_TIME_BASE)-o->sent;
				if (left<=n) { n=left; p->reached_end=1; }
			}
			if (n && !p->output(p->context,o->floating,n,o->rate,o->channels)) return 0;
			o->sent+=n;
			if (p->reached_end) return 1;
			i+=n;
			continue;
		}
		for (int k=0;k<n && !p->stop;) {
			snd_pcm_sframes_t sent=snd_pcm_writei(o->pcm,o->samples+k*o->channels,n-k);
			if (sent<0 && snd_pcm_recover(o->pcm,sent,1)==0) continue;
			if (sent<=0) return 0;
			k+=sent;
			o->sent+=sent;
		}
		i+=n;
		snd_pcm_sframes_t delay=0;
		if (snd_pcm_delay(o->pcm,&delay)<0 || delay<0 || delay>o->sent) delay=0;
		int64_t pos=p->start+av_rescale(o->sent-delay,AV_TIME_BASE,o->rate);
		p->position=pos;
		/* Bound UI work even if a large number of small packets arrive. */
		if (pos-o->last>=80000) {
			o->last=pos;
			if (!atomic_exchange(&p->pending,1)) signal_ui(p,'+');
		}
	}
	return 1;
}

static int allowed(enum AVCodecID codec)
{
	switch (codec) {
	case AV_CODEC_ID_PCM_U8: case AV_CODEC_ID_PCM_S16LE: case AV_CODEC_ID_PCM_S24LE:
	case AV_CODEC_ID_PCM_S32LE: case AV_CODEC_ID_PCM_F32LE: case AV_CODEC_ID_PCM_F64LE:
	case AV_CODEC_ID_VORBIS: case AV_CODEC_ID_ALAC: case AV_CODEC_ID_AAC:
	case AV_CODEC_ID_MP3: case AV_CODEC_ID_OPUS: case AV_CODEC_ID_FLAC: return 1;
	default: return 0;
	}
}

void *music_play(void *data)
{
	struct playback *p=data;
	struct output o={.p=p};
	AVFormatContext *demux=NULL;
	AVCodecContext *dec=NULL;
	AVIOContext *io=NULL;
	AVPacket *packet=NULL;
	AVFrame *frame=NULL;
	struct stat st;
	p->error="File unavailable. Check Downloads.";
	int fd=open(p->path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
	if (fd<0 || fstat(fd,&st) || !S_ISREG(st.st_mode)) goto done;
	p->error="Cannot read this audio file.";
	demux=avformat_alloc_context();
	uint8_t *buffer=av_malloc(32768);
	if (!buffer || !demux) { av_free(buffer); goto done; }
	io=avio_alloc_context(buffer,32768,0,&fd,read_bytes,NULL,seek_bytes);
	if (!io) { av_free(buffer); goto done; }
	demux->pb=io;
	demux->flags|=AVFMT_FLAG_CUSTOM_IO;
	if (avformat_open_input(&demux,NULL,NULL,NULL)<0) goto done;
	if (p->probe==ONLY_HEADER) { p->inspect(p->context,demux,-1); p->error=NULL; goto done; }
	if (avformat_find_stream_info(demux,NULL)<0) goto done;
	const AVCodec *codec=NULL;
	int audio=av_find_best_stream(demux,AVMEDIA_TYPE_AUDIO,-1,-1,&codec,0);
	if (audio<0 || !allowed(codec->id)) goto done;
	o.track=demux->streams[audio];
	dec=avcodec_alloc_context3(codec);
	if (!dec || avcodec_parameters_to_context(dec,o.track->codecpar)<0) goto done;
	dec->pkt_timebase=o.track->time_base;
	if (avcodec_open2(dec,codec,NULL)<0) goto done;
	o.rate=dec->sample_rate;
	o.channels=dec->ch_layout.nb_channels;
	o.format=dec->sample_fmt;
	if (o.rate<1 || o.rate>768000 || o.channels<1 || o.channels>2) {
		p->error="Choose a mono or stereo recording.";
		goto done;
	}
	if (!p->output_rate || !p->decoding) p->output_rate=o.rate;
	p->channels=o.channels;
	if (swr_alloc_set_opts2(&o.converter,&dec->ch_layout,p->output?AV_SAMPLE_FMT_DBL:AV_SAMPLE_FMT_S32,p->output_rate,
	                        &dec->ch_layout,o.format,o.rate,0,NULL)<0) goto done;
	if (o.rate!=p->output_rate && (av_opt_set_int(o.converter,"filter_size",128,0)<0 ||
	    av_opt_set_double(o.converter,"cutoff",.97,0)<0 || av_opt_set_double(o.converter,"kaiser_beta",12,0)<0)) goto done;
	if (swr_init(o.converter)<0) goto done;
	p->duration=demux->duration>0 ? demux->duration : 0;
	if (p->probe) {
		if (p->inspect) p->inspect(p->context,demux,audio);
		p->error=NULL; goto done; }
	signal_ui(p,'+');
	if (p->start>0) {
		int64_t origin=o.track->start_time==AV_NOPTS_VALUE ? 0 : o.track->start_time;
		o.target=av_sat_add64(origin,av_rescale_q(p->start,AV_TIME_BASE_Q,o.track->time_base));
		if (av_seek_frame(demux,audio,o.target,AVSEEK_FLAG_BACKWARD)<0) {
			p->error="Cannot seek in this file.";
			goto done;
		}
		avcodec_flush_buffers(dec);
	}
	if (p->stop) goto done;
	if (!p->decoding && !p->output && (snd_pcm_open(&o.pcm,"default",SND_PCM_STREAM_PLAYBACK,0)<0 ||
	    snd_pcm_set_params(o.pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,
	                       o.channels,o.rate,1,200000)<0)) {
		p->error="Cannot start audio. Check the output device.";
		goto done;
	}
	packet=av_packet_alloc();
	frame=av_frame_alloc();
	if (!packet || !frame) goto done;
	while (!p->stop) {
		int rc=av_read_frame(demux,packet);
		if (rc<0 && rc!=AVERROR_EOF) goto done;
		if (rc>=0 && packet->stream_index!=audio) { av_packet_unref(packet); continue; }
		int eof=rc==AVERROR_EOF;
		rc=avcodec_send_packet(dec,eof?NULL:packet);
		av_packet_unref(packet);
		if (rc<0) goto done;
		while (!p->stop && (rc=avcodec_receive_frame(dec,frame))>=0) {
			if (!play_frame(&o,frame)) goto done;
			av_frame_unref(frame);
			if (p->reached_end) break;
		}
		if (p->reached_end) { p->error=NULL; break; }
		if (rc!=AVERROR(EAGAIN) && rc!=AVERROR_EOF) goto done;
		if (eof) {
			if (p->decoding) {
				uint8_t *out=(uint8_t *)o.samples;
				while (!p->stop) {
					int got=swr_convert(o.converter,&out,1024,NULL,0);
					if (got<0 || write(p->output_fd,out,got*4*o.channels)!=got*4*o.channels) goto done;
					if (!got) break;
					o.sent+=got;
				}
				if (o.sent && !p->stop) { p->frames=o.sent; p->error=NULL; }
			} else if (o.sent && !p->stop && (p->output || snd_pcm_drain(o.pcm)>=0)) p->error=NULL;
			break;
		}
	}
done:
	if (o.pcm) {
		/* The UI sees coalesced progress. Resume from what reached the
		 * mixer when the queue was dropped, including the last write. */
		if (p->stop && o.sent) {
			snd_pcm_sframes_t delay=0;
			if (!snd_pcm_delay(o.pcm,&delay) && delay>=0 && delay<=o.sent)
				p->position=p->start+av_rescale(o.sent-delay,AV_TIME_BASE,o.rate);
		}
		if (p->stop || p->error) snd_pcm_drop(o.pcm);
		snd_pcm_close(o.pcm);
	}
	swr_free(&o.converter);
	av_frame_free(&frame);
	av_packet_free(&packet);
	avcodec_free_context(&dec);
	avformat_close_input(&demux);
	if (io) { av_freep(&io->buffer); avio_context_free(&io); }
	if (fd>=0) close(fd);
	if (!p->output) signal_ui(p,'!');
	return NULL;
}
