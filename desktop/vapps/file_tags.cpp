// Never let TagLib reopen a temporary pathname in the shared Downloads folder.
#include <taglib/fileref.h>
#include <taglib/tfilestream.h>
#include <taglib/tvariant.h>
#include <taglib/tag.h>
#include <unistd.h>
using namespace TagLib;

class AudioStream : public FileStream {
	const char *path;
public:
	AudioStream(int fd,const char *name):FileStream(dup(fd)),path(name) {}
	FileName name() const override { return path; }
};

extern "C" int write_tags(int fd,const char *path,const char *title,const char *artist,
                          const char *album,const char *data,unsigned size)
try {
	String t(title,String::UTF8),a(artist,String::UTF8),b(album,String::UTF8);
	ByteVector image(data,size);
	if (lseek(fd,0,SEEK_SET)<0) return 0;
	{
		AudioStream stream(fd,path);
		FileRef file(&stream,false);
		if (file.isNull() || !file.tag()) return 0;
		file.tag()->setTitle(t);
		file.tag()->setArtist(a);
		file.tag()->setAlbum(b);
		if (size) {
			VariantMap cover;
			cover["data"]=image;
			cover["mimeType"]=String((unsigned char)data[0]==0xff?"image/jpeg":"image/png");
			cover["pictureType"]=String("Front Cover");
			List<VariantMap> pictures;
			pictures.append(cover);
			for (auto &old:file.complexProperties("PICTURE"))
				if (old["pictureType"].toString()!="Front Cover") pictures.append(old);
			if (!file.setComplexProperties("PICTURE",pictures)) return 0;
		}
		if (!file.save()) return 0;
	}
	if (lseek(fd,0,SEEK_SET)<0) return 0;
	AudioStream stream(fd,path);
	FileRef check(&stream,false);
	if (check.isNull() || !check.tag() || check.tag()->title()!=t ||
	    check.tag()->artist()!=a || check.tag()->album()!=b) return 0;
	if (!size) return 1;
	for (auto &pic:check.complexProperties("PICTURE"))
		if (pic["data"].toByteVector()==image) return 1;
	return 0;
} catch (...) { return 0; }
