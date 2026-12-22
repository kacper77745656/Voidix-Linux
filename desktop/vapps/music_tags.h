/* Local media inspection through the same restricted IO as playback. */
#include <libavformat/avformat.h>
#include <libavutil/replaygain.h>

struct inspection {
	struct song *song;
	struct vk_image *image;
	int art;
};

/* The middle square of a cover, `side` pixels wide. */
static struct vk_image *decode_cover(const uint8_t *buf,size_t size,int side)
{
	if (size<8 || size>16*1024*1024) return NULL;
	char error[128];
	struct vk_image *full=buf[0]==0xff?vk_jpeg_decode(buf,size,4096,error,sizeof error):
	                                     vk_png_decode(buf,size,error,sizeof error);
	if (!full) return NULL;
	if (full->w!=full->h) {
		int n=full->w<full->h?full->w:full->h,x=(full->w-n)/2,y=(full->h-n)/2;
		for (int j=0;j<n;j++) memmove(full->pix+(size_t)j*n,full->pix+(size_t)(y+j)*full->w+x,(size_t)n*4);
		full->w=full->h=n;
	}
	struct vk_image *image=vk_image_scaled(full,side,side);
	vk_image_free(full);
	return image;
}

static struct vk_image *file_cover(const char *path,int side)
{
	int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
	if (fd<0) return NULL;
	struct stat st;
	struct vk_image *image=NULL;
	if (!fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_size>0 && st.st_size<=16*1024*1024) {
		uint8_t *data=malloc(st.st_size);
		if (data && read(fd,data,st.st_size)==st.st_size) image=decode_cover(data,st.st_size,side);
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
			if (pic->size) info->image=decode_cover(pic->data,pic->size,info->art);
		}
		return;
	}
	struct song *s=info->song;
	AVStream *track=ctx->streams[stream];
	const char *keys[]={"title","artist","album","genre","replaygain_track_gain","date","track","year"};
	char *fields[]={s->title,s->artist,s->album,s->genre};
	size_t sizes[]={sizeof s->title,sizeof s->artist,sizeof s->album,sizeof s->genre};
	for (int i=s->edited?3:0;i<8;i++) {
		const AVDictionaryEntry *tag=av_dict_get(track->metadata,keys[i],NULL,0);
		if (!tag) tag=av_dict_get(ctx->metadata,keys[i],NULL,0);
		if (!tag || !*tag->value) continue;
		if (i>=5) {
			long number=strtol(tag->value,NULL,10);
			if (number>0 && number<100000) {
				if (i==6) s->track=number;
				else s->year=number;
			}
		} else if (i==4) {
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

/* Reads a song's tags, or with `art` its cover at that many pixels. */
static struct vk_image *inspect_song(struct song *s,int art)
{
	if (!art) {
		struct stat st;
		if (lstat(s->path,&st) || !S_ISREG(st.st_mode)) return NULL;
		int64_t stamp=(int64_t)st.st_mtim.tv_sec*1000000000+st.st_mtim.tv_nsec;
		if (s->tagged && s->modified==stamp) return NULL;
		s->modified=stamp;
		s->gain=0; s->year=s->track=0;
		s->genre[0]=0;
		if (!s->edited) {
			s->artist[0]=s->album[0]=0;
			const char *base=strrchr(s->path,'/');
			snprintf(s->title,sizeof s->title,"%s",base?base+1:s->path);
			char *ext=strrchr(s->title,'.');
			if (ext && ext!=s->title) *ext=0;
		}
	}
	if (art && s->cover) return file_cover(s->cover,art);
	struct inspection info={.song=s,.art=art};
	struct playback probe={.notify=-1,.probe=1,.inspect=inspect_tags,.context=&info};
	snprintf(probe.path,sizeof probe.path,"%s",s->path);
	music_play(&probe);
	if (!art) { s->duration=probe.duration; s->tagged=!probe.error; }
	if (!s->artist[0]) strcpy(s->artist,"Unknown artist");
	if (!s->album[0]) strcpy(s->album,"Unknown album");
	return info.image;
}

/* Covers at the sizes they are shown in (until 2026-12-22 all were kept at 192 pixels and stretched). Past 12 MB the
   ones not shown for longest go, but none that this picture uses. */
static struct cover_slot { int id,side; unsigned shown; struct vk_image *image; } *covers;
static int cover_count,cover_room;
static size_t cover_bytes;
static unsigned cover_picture;          /* counts the pictures drawn */

static void drop_cover(int i)
{
	if (covers[i].image) {
		cover_bytes-=(size_t)covers[i].side*covers[i].side*4;
		vk_image_free(covers[i].image);
	}
	covers[i]=covers[--cover_count];
}

static void reset_covers(void)
{
	while (cover_count) drop_cover(cover_count-1);
}

/* NULL: the song has no cover (remembered too). */
static struct vk_image *artwork(int id,int side)
{
	if (id<0 || side<1) return NULL;
	for (int i=0;i<cover_count;i++)
		if (covers[i].id==id && (covers[i].side==side || !covers[i].image)) {
			covers[i].shown=cover_picture;
			return covers[i].image;
		}
	while (cover_count>=256 || cover_bytes>12*1024*1024) {
		int old=-1;
		for (int i=0;i<cover_count;i++)
			if (covers[i].shown!=cover_picture && (old<0 || (int)(covers[i].shown-covers[old].shown)<0)) old=i;
		if (old<0) break;
		drop_cover(old);
	}
	struct vk_image *image=inspect_song(&lib.songs[id],side);
	if (cover_count==cover_room) {
		int room=cover_room?2*cover_room:32;
		struct cover_slot *more=realloc(covers,room*sizeof *more);
		if (!more) { if (image) vk_image_free(image); return NULL; }
		covers=more; cover_room=room;
	}
	covers[cover_count++]=(struct cover_slot){id,side,cover_picture,image};
	if (image) cover_bytes+=(size_t)side*side*4;
	return image;
}

int write_tags(int,const char *,const char *,const char *,const char *,const char *,unsigned);

static int save_tags(struct song *s,const char *title,const char *artist,const char *album,const char *cover)
{
	char temp[PATH_MAX+32],buffer[65536],*image=NULL;
	struct stat before,after,tmp;
	int src=-1,dst=-1,pic=-1,ok=0;
	unsigned size=0;
	snprintf(temp,sizeof temp,"%s.XXXXXX",s->path);
	src=open(s->path,O_RDWR|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
	if (src<0 || fstat(src,&before) || !S_ISREG(before.st_mode) || before.st_nlink!=1 ||
	    s->modified!=(int64_t)before.st_mtim.tv_sec*1000000000+before.st_mtim.tv_nsec) goto done;
	if (*cover) {
		pic=open(cover,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);
		if (pic<0 || fstat(pic,&after) || !S_ISREG(after.st_mode) ||
		    after.st_size<8 || after.st_size>16*1024*1024) goto done;
		size=after.st_size;
		image=malloc(size);
		if (!image || read(pic,image,size)!=size) goto done;
		struct vk_image *test=decode_cover((uint8_t *)image,size,8);
		if (!test) goto done;
		vk_image_free(test);
	}
	dst=mkstemp(temp);
	if (dst<0) goto done;
	for (;;) {
		ssize_t n=read(src,buffer,sizeof buffer);
		if (!n) break;
		if (n<0 || write(dst,buffer,n)!=n) goto done;
	}
	if (!write_tags(dst,s->path,title,artist,album,image,size) ||
	    fchmod(dst,before.st_mode&0777) || fsync(dst) || fstat(dst,&tmp) ||
	    lstat(temp,&after) || tmp.st_dev!=after.st_dev || tmp.st_ino!=after.st_ino ||
	    lstat(s->path,&after) || before.st_dev!=after.st_dev || before.st_ino!=after.st_ino ||
	    before.st_ctim.tv_sec!=after.st_ctim.tv_sec || before.st_ctim.tv_nsec!=after.st_ctim.tv_nsec ||
	    rename(temp,s->path)) goto done;
	ok=1;
done:
	if (src>=0) close(src);
	if (pic>=0) close(pic);
	if (dst>=0) { close(dst); if (!ok) unlink(temp); }
	free(image);
	return ok;
}
