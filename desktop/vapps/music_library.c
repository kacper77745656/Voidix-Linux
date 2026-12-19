#include "music_library.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include <unistd.h>
#include <errno.h>

int music_file(const char *path)
{
	const char *ext=strrchr(path,'.');
	return ext && (!strcasecmp(ext,".wav") || !strcasecmp(ext,".flac") ||
	               !strcasecmp(ext,".mp3") || !strcasecmp(ext,".opus") || !strcasecmp(ext,".ogg"));
}

int library_add(struct library *lib,const char *path)
{
	if (!music_file(path) || strlen(path)>=PATH_MAX || strpbrk(path,"\r\n\t")) return -1;
	for (int i=0;i<lib->count;i++)
		if (!strcmp(lib->songs[i].path,path)) return i;
	if (lib->count>=TRACKS) return -1;
	struct song *s=&lib->songs[lib->count];
	*s=(struct song){.path=strdup(path)};
	if (!s->path) return -1;
	const char *base=strrchr(path,'/');
	snprintf(s->title,sizeof s->title,"%s",base?base+1:path);
	char *ext=strrchr(s->title,'.');
	if (ext && ext!=s->title) *ext=0;
	return lib->count++;
}

void library_remove(struct library *lib,int id)
{
	free(lib->songs[id].path);
	memmove(lib->songs+id,lib->songs+id+1,(--lib->count-id)*sizeof *lib->songs);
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

/* Private versioned file. An interrupted save leaves the previous library intact. */
int library_save(const struct library *lib)
{
	char temp[PATH_MAX+16];
	snprintf(temp,sizeof temp,"%s.XXXXXX",lib->path);
	int fd=mkstemp(temp);
	if (fd<0) return 0;
	FILE *f=fdopen(fd,"w");
	if (!f) { close(fd); unlink(temp); return 0; }
	fprintf(f,"V-Music 1\n");
	for (int i=0;i<lib->nlists;i++) fprintf(f,"P\t%s\n",lib->names[i]);
	for (int i=0;i<lib->count;i++) {
		const struct song *s=&lib->songs[i];
		fprintf(f,"S\t%d\t%" PRIx64 "\t%s\n",s->rating,s->lists,s->path);
	}
	int ok=!ferror(f) && !fflush(f) && !fsync(fd);
	if (fclose(f) || !ok || rename(temp,lib->path)) { unlink(temp); return 0; }
	return 1;
}

int library_open(struct library *lib,const char *home)
{
	if (snprintf(lib->path,sizeof lib->path,"%s/.vmusic-library",home)>=PATH_MAX ||
	    snprintf(lib->downloads,sizeof lib->downloads,"%s/Downloads",home)>=PATH_MAX) return 0;
	FILE *f=fopen(lib->path,"r");
	if (!f) return errno==ENOENT;
	char line[PATH_MAX+64];
	int ok=fgets(line,sizeof line,f) && !strcmp(line,"V-Music 1\n");
	while (ok && fgets(line,sizeof line,f)) {
		line[strcspn(line,"\r\n")]=0;
		if (!strncmp(line,"P\t",2) && !lib->count && lib->nlists<LISTS && strlen(line+2)<sizeof lib->names[0]) {
			strcpy(lib->names[lib->nlists++],line+2);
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
	ok=ok && !ferror(f);
	fclose(f);
	return ok;
}
