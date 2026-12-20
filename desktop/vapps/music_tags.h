/* Local media inspection through the same restricted IO as playback. */
#include <libavformat/avformat.h>
#include <libavutil/replaygain.h>

struct inspection {
	struct song *song;
	struct vk_image *image;
	int art;
};

static struct vk_image *decode_cover(const uint8_t *buf,size_t size)
{
	if (size<8 || size>16*1024*1024) return NULL;
	char error[128];
	struct vk_image *full=buf[0]==0xff?vk_jpeg_decode(buf,size,4096,error,sizeof error):
	                                     vk_png_decode(buf,size,error,sizeof error);
	if (!full) return NULL;
	struct vk_image *image=vk_image_scaled(full,192,192);
	vk_image_free(full);
	return image;
}

static struct vk_image *file_cover(const char *path)
{
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
	if (fd<0) return NULL;
	struct stat st;
	struct vk_image *image=NULL;
	if (!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size>0 && st.st_size<=16*1024*1024) {
		uint8_t *data=malloc(st.st_size);
		if (data && read(fd,data,st.st_size)==st.st_size) image=decode_cover(data,st.st_size);
		free(data);
	}
	close(fd);
	return image;
}

static void inspect_tags(void *data,void *format,int stream)
{
	struct inspection *info=data;
	AVFormatContext *ctx=format;
	if (info->art) {
		for (unsigned i=0;i<ctx->nb_streams && !info->image;i++) {
			AVPacket *pic=&ctx->streams[i]->attached_pic;
			if (pic->size) info->image=decode_cover(pic->data,pic->size);
		}
		return;
	}
	struct song *s=info->song;
	AVStream *track=ctx->streams[stream];
	const char *keys[]={"title","artist","album","genre","replaygain_track_gain"};
	char *fields[]={s->title,s->artist,s->album,s->genre};
	size_t sizes[]={sizeof s->title,sizeof s->artist,sizeof s->album,sizeof s->genre};
	for (int i=s->edited?3:0;i<5;i++) {
		const AVDictionaryEntry *tag=av_dict_get(track->metadata,keys[i],NULL,0);
		if (!tag) tag=av_dict_get(ctx->metadata,keys[i],NULL,0);
		if (!tag || !*tag->value) continue;
		if (i==4) {
			double gain=strtod(tag->value,NULL);
			if (isfinite(gain) && fabs(gain)<=60) s->gain=gain;
		} else {
			snprintf(fields[i],sizes[i],"%s",tag->value);
			for (char *p=fields[i];*p;p++) if (strchr("\r\n\t",*p)) *p=' ';
		}
	}
	const AVPacketSideData *side=av_packet_side_data_get(track->codecpar->coded_side_data,
		track->codecpar->nb_coded_side_data,AV_PKT_DATA_REPLAYGAIN);
	if (side && side->size>=sizeof(AVReplayGain)) {
		AVReplayGain gain;
		memcpy(&gain,side->data,sizeof gain);
		if (gain.track_gain!=INT32_MIN && abs(gain.track_gain)<=6000000) s->gain=gain.track_gain/100000.;
	}
}

static struct vk_image *inspect_song(struct song *s,int art)
{
	if (!art) {
		struct stat st;
		if (lstat(s->path,&st) || !S_ISREG(st.st_mode)) return NULL;
		int64_t stamp=(int64_t)st.st_mtim.tv_sec*1000000000+st.st_mtim.tv_nsec;
		if (s->tagged && s->modified==stamp) return NULL;
		s->modified=stamp;
		s->gain=0;
		s->genre[0]=0;
		if (!s->edited) {
			s->artist[0]=s->album[0]=0;
			const char *base=strrchr(s->path,'/');
			snprintf(s->title,sizeof s->title,"%s",base?base+1:s->path);
			char *ext=strrchr(s->title,'.');
			if (ext && ext!=s->title) *ext=0;
		}
	}
	if (art && s->cover) return file_cover(s->cover);
	struct inspection info={.song=s,.art=art};
	struct playback probe={.notify=-1,.probe=1,.inspect=inspect_tags,.context=&info};
	snprintf(probe.path,sizeof probe.path,"%s",s->path);
	music_play(&probe);
	if (!art) { s->duration=probe.duration; s->tagged=!probe.error; }
	return info.image;
}

static struct cover_slot {
	int key;
	struct vk_image *image;
} covers[48];

static void reset_covers(void)
{
	for (int i=0;i<48;i++) {
		if (covers[i].image) vk_image_free(covers[i].image);
		covers[i]=(struct cover_slot){0};
	}
}

static struct vk_image *artwork(int id)
{
	static unsigned hand;
	if (id<0) return NULL;
	for (int i=0;i<48;i++) if (covers[i].key==id+1) return covers[i].image;
	struct cover_slot *slot=&covers[hand++%48];
	if (slot->image) vk_image_free(slot->image);
	slot->key=id+1;
	return slot->image=inspect_song(&lib.songs[id],1);
}
