#ifndef MUSIC_LIBRARY_H
#define MUSIC_LIBRARY_H
#include <stdint.h>
#include <limits.h>
#define LISTS 64
#define TRACKS 16384
struct song {
	char *path;
	char title[256];
	uint64_t lists;
	int rating;
};
struct library {
	struct song songs[TRACKS];
	int count, nlists;
	char names[LISTS][80];
	char downloads[PATH_MAX], path[PATH_MAX];
};
int music_file(const char *path);
int library_add(struct library *lib,const char *path);
int library_open(struct library *lib,const char *home);
int library_save(const struct library *lib);
void library_remove(struct library *lib,int id);
void playlist_remove(struct library *lib,int id);
#endif
