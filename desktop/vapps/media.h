#ifndef VFILES_MEDIA_H
#define VFILES_MEDIA_H

#include <limits.h>
#include <sys/types.h>

#define MEDIA_DIR "/run/voidix-media"
struct media {
	char device[128], mountpoint[192], label[128], type[24];
	dev_t dev;
	unsigned long long seq;
	int mounted, readonly;
};

extern struct media *media;
extern int media_count;
void media_scan(void);
struct media *media_for(const char *path);
int media_mount(struct media *m);
int media_eject(struct media *m);
int media_watch(void);
int media_event(int fd);
/* Open the mounted volume for a file operation, keeping it busy until close. */
int media_pin(const char *path);
#endif
