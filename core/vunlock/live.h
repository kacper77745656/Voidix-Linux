#ifndef VOIDIX_LIVE_H
#define VOIDIX_LIVE_H
#include <stddef.h>
#define LIVE_START "/usr/lib/voidix/live/start"
int live_find(const char *uuid, char *path, size_t n);
int live_mount(const char *dev, const char *root, char *err, size_t n);
#endif
