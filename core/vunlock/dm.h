/* Setting up a dm-crypt device through the kernel's device-mapper
   interface (what cryptsetup does, without libdevmapper). */
#ifndef VOIDIX_DM_H
#define VOIDIX_DM_H
#include <stdint.h>
#include <stddef.h>

/* Create and activate a one-target "crypt" device. Writes /dev/dm-N into
   path. Returns 0 or -1 (errno set). */
int dm_create_crypt(const char *name, const char *uuid, uint64_t sectors, const char *params,
		    char *path, size_t pathlen);

#endif
