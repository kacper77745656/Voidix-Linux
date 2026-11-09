/* vdiskpw: change the disk password.
   Reads two lines on standard input: the current password and the new one.
   Finds the encrypted partition from the boot option voidix.disk=UUID (or take
   the device as the first argument, for tests), replaces the keyslot the
   current password opens with one for the new password, and proves the new
   one works before the old keyslot is removed.
   Prints one line (a sentence for the person) and exits 0 on success, non-zero
   with the reason otherwise. Must run as root. */
#define _GNU_SOURCE
#include "../luks/crypto.h"
#include "../luks/luks2.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fail(const char *msg)
{
	printf("%s\n", msg);
	return 1;
}

/* One line without its newline; returns the length or -1. */
static int read_line(char *buf, size_t max)
{
	size_t n = 0;
	for (;;) {
		char c;
		ssize_t r = read(0, &c, 1);
		if (r < 0) return -1;
		if (r == 0) { if (!n) return -1; break; }
		if (c == '\n') break;
		if (n + 1 >= max) return -1;
		buf[n++] = c;
	}
	buf[n] = 0;
	return (int)n;
}

int main(int argc, char **argv)
{
	char oldpw[256], newpw[256], dev[300] = "", err[200] = "";
	int ol = read_line(oldpw, sizeof oldpw), nl = ol < 0 ? -1 : read_line(newpw, sizeof newpw);
	if (ol <= 0 || nl <= 0) return fail("The passwords could not be read.");
	if (nl < 8) return fail("The new password must be at least 8 characters.");
	if (argc > 1) snprintf(dev, sizeof dev, "%s", argv[1]);
	else {
		char uuid[64];
		luks2_boot_option("voidix.disk", uuid, sizeof uuid);
		if (!uuid[0] || luks2_find(uuid, dev, sizeof dev)) return fail("The encrypted disk was not found.");
	}
	if (crypto_init()) return fail("The encryption library could not start.");
	int fd = open(dev, O_RDWR | O_CLOEXEC);
	if (fd < 0) return fail("The disk could not be opened for writing.");
	int r = luks2_change_password(fd, oldpw, ol, newpw, nl, err, sizeof err);
	close(fd);
	wipe(oldpw, sizeof oldpw);
	wipe(newpw, sizeof newpw);
	if (r == 0) { printf("The disk password was changed.\n"); return 0; }
	return fail(err[0] ? err : "The password was not changed.");
}
