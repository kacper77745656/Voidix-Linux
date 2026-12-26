/* vluks: makes and opens encrypted disks (LUKS2) for the installer.
     vluks format DEVICE       make an empty encrypted volume; prints its UUID. Everything on DEVICE is lost
     vluks test DEVICE         does the password open it?
     vluks open DEVICE NAME    open it as a device-mapper disk; prints its path (/dev/dm-N)
     vluks close NAME          close it again
   The password is read from standard input (one line, without its newline), never from the command line, where every
   program could see it. DEVICE may also be a plain file (format and test). Prints a sentence for the person on standard
   error and exits 1 when something goes wrong, 2 when the password is wrong. Must run as root for real disks. */
#define _GNU_SOURCE
#include "../luks/crypto.h"
#include "../luks/luks2.h"
#include "../vunlock/dm.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static int fail(const char *msg)
{
	fprintf(stderr, "%s\n", msg);
	return 1;
}

static int fail_errno(const char *msg)
{
	fprintf(stderr, "%s (%s)\n", msg, strerror(errno));
	return 1;
}

/* One line from standard input without its newline; its length, or -1 if it is empty or too long. */
static int read_password(char *buf, size_t max)
{
	size_t n = 0;
	for (;;) {
		char c;
		ssize_t r = read(0, &c, 1);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) return -1;
		if (r == 0 || c == '\n') break;
		if (n + 1 >= max) return -1;
		buf[n++] = c;
	}
	buf[n] = 0;
	return n ? (int)n : -1;
}

/* Open a disk (only if nothing else uses it: O_EXCL on a block device) or a file, and say how big it is. */
static int open_disk(const char *path, int flags, struct stat *st, uint64_t *bytes)
{
	if (stat(path, st)) return -1;
	int fd = open(path, flags | O_CLOEXEC | (S_ISBLK(st->st_mode) ? O_EXCL : 0));
	if (fd < 0) return -1;
	*bytes = (uint64_t)st->st_size;
	if (S_ISBLK(st->st_mode) && ioctl(fd, BLKGETSIZE64, bytes)) { close(fd); return -1; }
	return fd;
}

/* Without udev only /dev/dm-N exists. The name must be free of anything that has a meaning in a path. */
static int good_name(const char *s)
{
	return *s && strlen(s) < 64 && strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == strlen(s);
}

static int do_format(const char *dev, const char *pw, int len)
{
	struct stat st;
	uint64_t bytes;
	char uuid[40], err[200] = "";
	int fd = open_disk(dev, O_RDWR, &st, &bytes);
	if (fd < 0) return fail_errno("The disk could not be opened. Something may still be using it.");
	/* VLUKS_MEMORY (KiB) and VLUKS_PASSES make it quicker for tests on files; a real disk always gets the full strength. */
	const char *m = getenv("VLUKS_MEMORY"), *t = getenv("VLUKS_PASSES");
	int weak = S_ISREG(st.st_mode);
	int r = luks2_format(fd, bytes, pw, (size_t)len, "voidix", weak && m ? (unsigned)atoi(m) : 0, weak && t ? (unsigned)atoi(t) : 0,
			     uuid, err, sizeof err);
	if (close(fd) && !r) return fail_errno("The disk could not be written.");
	if (r) return fail(err[0] ? err : "The encrypted disk could not be made.");
	printf("%s\n", uuid);
	return 0;
}

static int do_open(const char *dev, const char *name, const char *pw, int len)
{
	struct stat st;
	uint64_t bytes, sectors;
	struct luks2 h;
	uint8_t key[LUKS2_MAX_KEY];
	char err[200] = "", num[32], table[512], dmuuid[160], hex[40], path[64];
	int fd = open_disk(dev, O_RDONLY, &st, &bytes);
	if (fd < 0) return fail_errno("The disk could not be opened. Something may still be using it.");
	if (luks2_read(fd, &h, err, sizeof err)) { close(fd); return fail(err); }
	int kl = luks2_unlock(fd, &h, pw, (size_t)len, key, NULL);
	close(fd);
	if (kl == 0) { fail("The password is wrong."); return 2; }
	if (kl < 0) return fail("The password could not be checked. There may be too little memory.");
	if (!name) { wipe(key, sizeof key); printf("%s\n", h.uuid); return 0; }
	if (!S_ISBLK(st.st_mode)) { wipe(key, sizeof key); return fail("Only a disk can be opened, not a file."); }
	size_t j = 0;
	for (const char *p = h.uuid; *p && j < sizeof hex - 1; p++) if (*p != '-') hex[j++] = *p;
	hex[j] = 0;
	snprintf(dmuuid, sizeof dmuuid, "CRYPT-LUKS2-%s-%s", hex, name);
	snprintf(num, sizeof num, "%u:%u", major(st.st_rdev), minor(st.st_rdev));
	int r = luks2_dm_table(&h, key, (unsigned)kl, num, bytes, LUKS2_DM_DISCARDS | LUKS2_DM_NO_QUEUES, table, sizeof table, &sectors);
	wipe(key, sizeof key);
	if (!r) r = dm_create_crypt(name, dmuuid, sectors, table, path, sizeof path);
	int e = errno;
	wipe(table, sizeof table);
	errno = e;
	if (r) return fail_errno("The encrypted disk could not be set up.");
	printf("%s\n", path);
	return 0;
}

static int do_close(const char *name)
{
	int fd = open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
	if (fd < 0) return fail_errno("The encrypted disk could not be closed.");
	int r = -1;
	for (int i = 0; i < 50; i++) {                 /* a last reader (blkid, the kernel's own scan) may need a moment */
		struct dm_ioctl io = { .version = { DM_VERSION_MAJOR, 0, 0 }, .data_size = sizeof io, .data_start = sizeof io };
		snprintf(io.name, sizeof io.name, "%s", name);
		r = ioctl(fd, DM_DEV_REMOVE, &io);
		if (!r || errno != EBUSY) break;
		usleep(100000);
	}
	int e = errno;
	close(fd);
	errno = e;
	return r ? fail_errno("The encrypted disk could not be closed.") : 0;
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "";
	int fmt = !strcmp(cmd, "format") && argc == 3, test = !strcmp(cmd, "test") && argc == 3;
	int op = !strcmp(cmd, "open") && argc == 4 && good_name(argv[3]);
	if (!strcmp(cmd, "close") && argc == 3 && good_name(argv[2])) return do_close(argv[2]);
	if (!fmt && !op && !test) {
		fprintf(stderr, "usage: vluks format DEVICE | test DEVICE | open DEVICE NAME | close NAME   (the password on standard input)\n");
		return 1;
	}
	static char pw[512];
	mlockall(MCL_CURRENT);                         /* the password and the keys stay out of swap */
	int len = read_password(pw, sizeof pw);
	if (len < 0) return fail("The password could not be read.");
	int r = crypto_init() ? fail("The encryption library could not start.") :
		fmt ? do_format(argv[2], pw, len) : do_open(argv[2], op ? argv[3] : NULL, pw, len);
	wipe(pw, sizeof pw);
	return r;
}
