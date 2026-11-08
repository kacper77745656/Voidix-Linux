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
#include <dirent.h>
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

static void get_cmdline_arg(const char *name, char *out, size_t n)
{
	out[0] = 0;
	FILE *f = fopen("/proc/cmdline", "r");
	if (!f) return;
	char buf[4096];
	size_t len = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[len] = 0;
	size_t nl = strlen(name);
	for (char *tok = strtok(buf, " \n"); tok; tok = strtok(NULL, " \n"))
		if (!strncmp(tok, name, nl) && tok[nl] == '=') { snprintf(out, n, "%s", tok + nl + 1); return; }
}

static int find_disk(const char *uuid, char *path, size_t n)
{
	DIR *d = opendir("/sys/class/block");
	if (!d) return -1;
	struct dirent *e;
	int found = -1;
	while (found && (e = readdir(d))) {
		const char *nm = e->d_name;
		if (nm[0] == '.' || !strncmp(nm, "dm-", 3) || !strncmp(nm, "loop", 4) ||
		    !strncmp(nm, "ram", 3) || !strncmp(nm, "zram", 4)) continue;
		char p[300];
		snprintf(p, sizeof p, "/dev/%s", nm);
		int fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		if (luks2_probe(fd, uuid) == 1) { snprintf(path, n, "%s", p); found = 0; }
		close(fd);
	}
	closedir(d);
	return found;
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
		get_cmdline_arg("voidix.disk", uuid, sizeof uuid);
		if (!uuid[0] || find_disk(uuid, dev, sizeof dev)) return fail("The encrypted disk was not found.");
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
