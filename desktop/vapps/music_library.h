#ifndef MUSIC_LIBRARY_H
#define MUSIC_LIBRARY_H
#include <stdint.h>
#include <limits.h>
#define LISTS 64
#define TRACKS 16384
struct song {
	char *path;
	char title[256], artist[192], album[192], genre[96];
	char *cover;
	int64_t duration, added, played, modified;
	unsigned plays;
	int edited;
	double gain;
	int tagged,year,track;
	uint64_t lists;
	int rating;
	int marked;              /* chosen in the list, not saved */
};
/* A song taken out for good: its file is still there, and a watched folder must not bring it back. A file written later
   under the same name is another song. */
struct removed { char *path; int64_t modified; };
struct library {
	struct song songs[TRACKS];
	int count, nlists, folders;
	char roots[32][PATH_MAX];
	char names[LISTS][80];
	char downloads[PATH_MAX], path[PATH_MAX];
	int table[2*TRACKS], indexed;      /* finds a path: id+1, 0 empty */
	struct removed *removed;
	int nremoved, removed_changed;
};
int music_file(const char *path);
int music_project(const char *path);
int library_find(struct library *lib,const char *path);
int library_add(struct library *lib,const char *path);
int library_open(struct library *lib,const char *home);
int library_save(struct library *lib);
void library_drop(struct library *lib,const char *gone);
int library_remember(struct library *lib,int id);
int library_removed(const struct library *lib,const char *path);
void library_forget(struct library *lib,const char *path);
void playlist_remove(struct library *lib,int id);
#endif
