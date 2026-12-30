#include "music_library.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>

/* A song made in V-Media. */
int music_project(const char *path)
{
	const char *ext=strrchr(path,'.');
	return ext && !strcasecmp(ext,".vmedia");
}

int music_file(const char *path)
{
	const char *ext=strrchr(path,'.');
	return ext && (music_project(path) || !strcasecmp(ext,".wav") || !strcasecmp(ext,".flac") ||
	               !strcasecmp(ext,".mp3") || !strcasecmp(ext,".opus") || !strcasecmp(ext,".ogg") ||
	               !strcasecmp(ext,".m4a") || !strcasecmp(ext,".aac") || !strcasecmp(ext,".alac"));
}

/* The table's place of a path, or the empty one where it belongs. */
static int *place(struct library *lib,const char *path)
{
	unsigned at=2166136261u;
	for (const char *p=path;*p;p++) at=(at^(unsigned char)*p)*16777619u;
	for (at%=2*TRACKS;lib->table[at];at=(at+1)%(2*TRACKS))
		if (!strcmp(lib->songs[lib->table[at]-1].path,path)) break;
	return lib->table+at;
}

int library_find(struct library *lib,const char *path)
{
	if (!lib->indexed) {
		memset(lib->table,0,sizeof lib->table);
		for (int i=0;i<lib->count;i++) *place(lib,lib->songs[i].path)=i+1;
		lib->indexed=1;
	}
	return *place(lib,path)-1;
}

int library_add(struct library *lib,const char *path)
{
	if (!music_file(path) || strlen(path)>=PATH_MAX || strpbrk(path,"\r\n\t")) return -1;
	int known=library_find(lib,path);
	if (known>=0) return known;
	if (lib->count>=TRACKS) return -1;
	struct song *s=&lib->songs[lib->count];
	*s=(struct song){.path=strdup(path),.added=time(NULL)};
	if (!s->path) return -1;
	const char *base=strrchr(path,'/');
	snprintf(s->title,sizeof s->title,"%s",base?base+1:path);
	char *ext=strrchr(s->title,'.');
	if (ext && ext!=s->title) *ext=0;
	*place(lib,path)=++lib->count;
	return lib->count-1;
}

/* Takes out every song whose place in `gone` is set. The others move up. */
void library_drop(struct library *lib,const char *gone)
{
	int n=0;
	for (int i=0;i<lib->count;i++) {
		if (gone[i]) { free(lib->songs[i].cover); free(lib->songs[i].path); continue; }
		if (n!=i) lib->songs[n]=lib->songs[i];
		n++;
	}
	lib->count=n;
	lib->indexed=0;
}

void playlist_remove(struct library *lib,int id)
{
	uint64_t bit=UINT64_C(1)<<id;
	for (int i=0;i<lib->count;i++) {
		uint64_t mask=lib->songs[i].lists;
		lib->songs[i].lists=(mask&(bit-1)) | ((mask>>1)&~(bit-1));
	}
	memmove(lib->names+id,lib->names+id+1,(--lib->nlists-id)*sizeof *lib->names);
}

static int64_t modified(const char *path)
{
	struct stat st;
	return lstat(path,&st)?-1:(int64_t)st.st_mtim.tv_sec*1000000000+st.st_mtim.tv_nsec;
}

static int remember(struct library *lib,const char *path,int64_t time)
{
	struct removed *more=realloc(lib->removed,(lib->nremoved+1)*sizeof *more);
	if (!more) return 0;
	lib->removed=more;
	char *copy=strdup(path);
	if (!copy) return 0;
	lib->removed[lib->nremoved++]=(struct removed){copy,time};
	return 1;
}

/* Before a song is dropped that the user does not want back. */
int library_remember(struct library *lib,int id)
{
	const struct song *s=&lib->songs[id];
	int64_t time=modified(s->path);
	library_forget(lib,s->path);
	if (!remember(lib,s->path,time<0?s->modified:time)) return 0;
	return lib->removed_changed=1;
}

/* Is this the file of a song that was taken out? The time comes first: it is cheap and nearly always decides. */
int library_removed(const struct library *lib,const char *path)
{
	if (!lib->nremoved) return 0;
	int64_t time=modified(path);
	for (int i=0;i<lib->nremoved;i++)
		if (lib->removed[i].modified==time && !strcmp(lib->removed[i].path,path)) return 1;
	return 0;
}

void library_forget(struct library *lib,const char *path)
{
	for (int i=0;i<lib->nremoved;i++) if (!strcmp(lib->removed[i].path,path)) {
		free(lib->removed[i].path);
		lib->removed[i]=lib->removed[--lib->nremoved];
		lib->removed_changed=1;
		return;
	}
}

/* A file of its own beside the library, whose format older versions of V-Music would refuse with it. */
static int removed_save(struct library *lib)
{
	char path[PATH_MAX+16],temp[PATH_MAX+32];
	snprintf(path,sizeof path,"%s.removed",lib->path);
	snprintf(temp,sizeof temp,"%s.XXXXXX",path);
	int fd=mkstemp(temp);
	if (fd<0) return 0;
	FILE *f=fdopen(fd,"w");
	if (!f) { close(fd); unlink(temp); return 0; }
	for (int i=0;i<lib->nremoved;i++) fprintf(f,"%" PRId64 "\t%s\n",lib->removed[i].modified,lib->removed[i].path);
	int ok=!ferror(f) && !fflush(f) && !fsync(fd);
	if (fclose(f) || !ok || rename(temp,path)) { unlink(temp); return 0; }
	lib->removed_changed=0;
	return 1;
}

static int removed_open(struct library *lib)
{
	char path[PATH_MAX+16],line[PATH_MAX+32];
	snprintf(path,sizeof path,"%s.removed",lib->path);
	FILE *f=fopen(path,"r");
	if (!f) return errno==ENOENT;
	int ok=1;
	while (ok && fgets(line,sizeof line,f)) {
		int64_t time;
		int pos=0;
		line[strcspn(line,"\n")]=0;
		if (sscanf(line,"%" SCNd64 "\t%n",&time,&pos)==1 && line[pos]=='/') ok=remember(lib,line+pos,time);
	}
	ok=ok && !ferror(f);
	fclose(f);
	return ok;
}

/* Private versioned file. An interrupted save leaves the previous library intact. What was taken out is written first:
   should only that be saved, the song is merely still there. */
int library_save(struct library *lib)
{
	if (lib->removed_changed && !removed_save(lib)) return 0;
	char temp[PATH_MAX+16];
	snprintf(temp,sizeof temp,"%s.XXXXXX",lib->path);
	int fd=mkstemp(temp);
	if (fd<0) return 0;
	FILE *f=fdopen(fd,"w");
	if (!f) { close(fd); unlink(temp); return 0; }
	fprintf(f,"V-Music 2\n");
	for (int i=0;i<lib->folders;i++) fprintf(f,"D\t%s\n",lib->roots[i]);
	for (int i=0;i<lib->nlists;i++) fprintf(f,"P\t%s\n",lib->names[i]);
	for (int i=0;i<lib->count;i++) {
		const struct song *s=&lib->songs[i];
		fprintf(f,"S\t%d\t%" PRIx64 "\t%s\n",s->rating,s->lists,s->path);
	}
	for (int i=0;i<lib->count;i++) {
		const struct song *s=&lib->songs[i];
		fprintf(f,"M\t%d\t%" PRId64 "\t%" PRId64 "\t%u\t%d\t%s\t%s\t%s\t%s\n",
		        i,s->added,s->played,s->plays,s->edited,s->title,s->artist,s->album,s->cover?s->cover:"");
		if (s->tagged) fprintf(f,"T\t%d\t%" PRId64 "\t%" PRId64 "\t%.8g\t%d\t%d\t%s\n",i,s->modified,s->duration,s->gain,s->year,s->track,s->genre);
	}
	int ok=!ferror(f) && !fflush(f) && !fsync(fd);
	if (fclose(f) || !ok || rename(temp,lib->path)) { unlink(temp); return 0; }
	return 1;
}

int library_open(struct library *lib,const char *home)
{
	if (snprintf(lib->path,sizeof lib->path,"%s/.vmusic-library-v2",home)>=PATH_MAX ||
	    snprintf(lib->downloads,sizeof lib->downloads,"%s/Downloads",home)>=PATH_MAX) return 0;
	FILE *f=fopen(lib->path,"r");
	if (!f && errno==ENOENT) {
		char legacy[PATH_MAX];
		snprintf(legacy,sizeof legacy,"%s/.vmusic-library",home);
		f=fopen(legacy,"r");
	}
	if (!f) return errno==ENOENT && removed_open(lib);
	char line[PATH_MAX+1024];
	int ok=fgets(line,sizeof line,f) && (!strcmp(line,"V-Music 1\n") || !strcmp(line,"V-Music 2\n"));
	while (ok && fgets(line,sizeof line,f)) {
		line[strcspn(line,"\r\n")]=0;
		if (!strncmp(line,"P\t",2) && !lib->count && lib->nlists<LISTS && strlen(line+2)<sizeof lib->names[0]) {
			strcpy(lib->names[lib->nlists++],line+2);
			continue;
		}
		if (!strncmp(line,"D\t",2) && lib->folders<32 && strlen(line+2)<PATH_MAX) {
			strcpy(lib->roots[lib->folders++],line+2);
			continue;
		}
		if (!strncmp(line,"T\t",2)) {
			int id,pos=0;
			int64_t stamp,duration;
			double gain;
			char separator;
			if (sscanf(line,"T\t%d\t%" SCNd64 "\t%" SCNd64 "\t%lf%c%n",
			           &id,&stamp,&duration,&gain,&separator,&pos)!=5 || id<0 || id>=lib->count ||
			    separator!='\t' || duration<0 || !(gain>=-60 && gain<=60)) { ok=0; break; }
			struct song *song=lib->songs+id;
			song->modified=stamp; song->duration=duration; song->gain=gain;
			int prefix=0;
			if (sscanf(line+pos,"%d\t%d%c%n",&song->year,&song->track,&separator,&prefix)!=3 ||
			    separator!='\t') continue; /* Refresh pre-m88 entries. */
			snprintf(song->genre,sizeof song->genre,"%s",line+pos+prefix);
			song->tagged=1;
			continue;
		}
		if (!strncmp(line,"M\t",2)) {
			int id,pos=0,edited;
			char separator;
			int64_t added,played;
			unsigned plays;
			if (sscanf(line,"M\t%d\t%" SCNd64 "\t%" SCNd64 "\t%u\t%d%c%n",
			           &id,&added,&played,&plays,&edited,&separator,&pos)!=6 || separator!='\t' ||
			    id<0 || id>=lib->count || !pos) { ok=0; break; }
			struct song *song=&lib->songs[id];
			song->added=added; song->played=played; song->plays=plays;
			char *rest=line+pos;
			char *title=strsep(&rest,"\t"), *artist=strsep(&rest,"\t"), *album=strsep(&rest,"\t");
			if (!rest) { ok=0; break; }
			if (!song->edited) {
				song->edited=edited;
				snprintf(song->title,sizeof song->title,"%s",title);
				snprintf(song->artist,sizeof song->artist,"%s",artist);
				snprintf(song->album,sizeof song->album,"%s",album);
				if (*rest) song->cover=strdup(rest);
			}
			continue;
		}
		uint64_t mask;
		int stars,pos=0;
		if (sscanf(line,"S\t%1d\t%16" SCNx64 "\t%n",&stars,&mask,&pos)!=2 ||
		    stars<0 || stars>5 || !pos || (lib->nlists<64 && (mask>>lib->nlists))) { ok=0; break; }
		int id=library_add(lib,line+pos);
		if (id<0) { ok=0; break; }
		lib->songs[id].rating=stars;
		lib->songs[id].lists=mask;
	}
	ok=ok && !ferror(f) && removed_open(lib);
	fclose(f);
	return ok;
}
