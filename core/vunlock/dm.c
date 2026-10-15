/* See dm.h. Kernel interface: include/uapi/linux/dm-ioctl.h. */
#define _GNU_SOURCE
#include "dm.h"
#include "crypto.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <linux/dm-ioctl.h>

static void init_io(struct dm_ioctl *io, size_t size, const char *name)
{
	memset(io, 0, sizeof *io);
	io->version[0] = DM_VERSION_MAJOR;
	io->version[1] = 0;
	io->version[2] = 0;
	io->data_size = size;
	io->data_start = sizeof *io;
	snprintf(io->name, sizeof io->name, "%s", name);
}

static int control(void)
{
	int fd = open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
	if (fd >= 0) return fd;
	/* devtmpfs normally creates it; make it if not (misc device 10:236). */
	mkdir("/dev/mapper", 0755);
	if (mknod("/dev/mapper/control", S_IFCHR | 0600, makedev(10, 236)) && errno != EEXIST) return -1;
	return open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
}

int dm_create_crypt(const char *name, const char *uuid, uint64_t sectors, const char *params,
		    char *path, size_t pathlen)
{
	int fd = control();
	if (fd < 0) return -1;
	struct dm_ioctl io;
	int r = -1;

	init_io(&io, sizeof io, name);
	if (ioctl(fd, DM_VERSION, &io)) goto out;

	init_io(&io, sizeof io, name);
	snprintf(io.uuid, sizeof io.uuid, "%s", uuid);
	if (ioctl(fd, DM_DEV_CREATE, &io)) goto out;
	unsigned minor = minor(io.dev);

	/* Table: header, one target spec, the parameter string (8-byte aligned). */
	size_t plen = strlen(params) + 1;
	size_t spec = (sizeof(struct dm_target_spec) + plen + 7) & ~(size_t)7;
	size_t total = sizeof(struct dm_ioctl) + spec;
	uint8_t *buf = calloc(1, total);
	if (!buf) goto remove;
	struct dm_ioctl *t = (struct dm_ioctl *)buf;
	init_io(t, total, name);
	t->target_count = 1;
	struct dm_target_spec *ts = (struct dm_target_spec *)(buf + sizeof *t);
	ts->sector_start = 0;
	ts->length = sectors;
	ts->next = spec;
	snprintf(ts->target_type, sizeof ts->target_type, "crypt");
	memcpy(buf + sizeof *t + sizeof *ts, params, plen);
	int lr = ioctl(fd, DM_TABLE_LOAD, buf);
	wipe(buf, total);          /* the table holds the volume key */
	free(buf);
	if (lr) goto remove;

	init_io(&io, sizeof io, name);   /* resume = make the loaded table live */
	if (ioctl(fd, DM_DEV_SUSPEND, &io)) goto remove;
	snprintf(path, pathlen, "/dev/dm-%u", minor);
	/* devtmpfs adds the node; wait briefly if it is not there yet. */
	for (int i = 0; i < 100 && access(path, F_OK); i++) usleep(10000);
	r = 0;
	goto out;
remove:
	{
		int e = errno;
		init_io(&io, sizeof io, name);
		ioctl(fd, DM_DEV_REMOVE, &io);
		errno = e;
	}
out:
	close(fd);
	return r;
}
