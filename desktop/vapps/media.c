/* Removable volumes are discovered from sysfs. The Files app owns these
 * mounts; users mount a volume by opening it or dropping files onto it. */
#define _GNU_SOURCE
#include "media.h"
#include <blkid/blkid.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/netlink.h>
#include <mntent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

struct media *media;
int media_count;

static int lock_mounts(void);

static int below(const char *dir, const char *p)
{
	size_t n = strlen(dir);
	return !strncmp(dir, p, n) && (p[n] == 0 || p[n] == '/');
}

static int usb_or_removable(const char *disk)
{
	for (const char *p = disk; (p = strstr(p, "/usb")); p++) {
		const char *q = p + 4;
		if (*q >= '0' && *q <= '9' && q[strspn(q, "0123456789")] == '/') return 1;
	}
	char p[PATH_MAX];
	if (snprintf(p, sizeof p, "%s/removable", disk) >= (int)sizeof p) return 0;
	FILE *f = fopen(p, "re");
	if (!f) return 0;
	int removable = fgetc(f) == '1';
	fclose(f);
	return removable;
}

static int has_children(const char *dir, int partitions)
{
	DIR *d = opendir(dir);
	if (!d) return 0;
	struct dirent *e;
	int found = 0;
	while (!found && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		if (!partitions) found = 1;
		else {
			char p[PATH_MAX];
			if (snprintf(p, sizeof p, "%s/%s/partition", dir, e->d_name) < (int)sizeof p)
				found = !access(p, F_OK);
		}
	}
	closedir(d);
	return found;
}

static int eligible(const char *name)
{
	char p[PATH_MAX], disk[PATH_MAX], link[256];
	if (snprintf(link, sizeof link, "/sys/class/block/%s", name) >= (int)sizeof link ||
	    !realpath(link, disk)) return 0;
	if (snprintf(p, sizeof p, "%s/holders", disk) >= (int)sizeof p || has_children(p, 0)) return 0;
	if (snprintf(p, sizeof p, "%s/partition", disk) >= (int)sizeof p) return 0;
	if (!access(p, F_OK)) *strrchr(disk, '/') = 0;
	else if (has_children(disk, 1)) return 0;
	return usb_or_removable(disk);
}

static int system_esp(blkid_probe p)
{
	const char *uuid;
	if (blkid_probe_lookup_value(p, "UUID", &uuid, NULL)) return 0;
	FILE *f = fopen("/proc/cmdline", "re");
	if (!f) return 0;
	char line[4096], *save;
	int match = 0;
	if (fgets(line, sizeof line, f))
		for (char *arg = strtok_r(line, " \n", &save); arg; arg = strtok_r(NULL, " \n", &save))
			if (!strncmp(arg, "voidix.esp=", 11) && !strcasecmp(arg + 11, uuid)) { match = 1; break; }
	fclose(f);
	return match;
}

static int filesystem(const char *type)
{
	const char *types[] = {"vfat", "exfat", "ntfs", "ext2", "ext3", "ext4", "xfs", "btrfs", "hfs", "hfsplus"};
	for (size_t i = 0; i < sizeof types / sizeof types[0]; i++)
		if (!strcmp(types[i], type)) return 1;
	return 0;
}

/* A disk sequence changes when a new physical device acquires the same name. */
static int inspect(struct media *m, int probe)
{
	if (!eligible(strrchr(m->device, '/') + 1)) { errno = ENODEV; return -1; }
	int fd = open(m->device, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return -1;
	struct stat st;
	unsigned long long seq;
	int r = fstat(fd, &st) || !S_ISBLK(st.st_mode) || ioctl(fd, BLKGETDISKSEQ, &seq);
	if (!r && !probe && (seq != m->seq || st.st_rdev != m->dev)) r = -1;
	if (!r && probe) {
		m->seq = seq;
		m->dev = st.st_rdev;
		blkid_probe p = blkid_new_probe();
		const char *value;
		if (!p || blkid_probe_set_device(p, fd, 0, 0) || blkid_do_safeprobe(p) ||
		    blkid_probe_lookup_value(p, "TYPE", &value, NULL) || system_esp(p)) r = -1;
		else {
			snprintf(m->type, sizeof m->type, "%s", value);
			if (!blkid_probe_lookup_value(p, "LABEL", &value, NULL))
				snprintf(m->label, sizeof m->label, "%s", value);
			for (char *q = m->label; *q; q++) if ((unsigned char)*q < 32 || *q == 127) *q = ' ';
			if (!m->label[0]) snprintf(m->label, sizeof m->label, "%s", strrchr(m->device, '/') + 1);
			snprintf(m->mountpoint, sizeof m->mountpoint, MEDIA_DIR "/%llu-%s", seq, strrchr(m->device, '/') + 1);
			m->readonly = !strcmp(m->type, "hfs") || !strcmp(m->type, "hfsplus");
			int ro = 0;
			if (!ioctl(fd, BLKROGET, &ro) && ro) m->readonly = 1;
		}
		if (p) blkid_free_probe(p);
	}
	close(fd);
	if (r) { errno = ENODEV; return -1; }
	return 0;
}

/* Never mount a volume that is in use anywhere else, including the boot disk.
 * Our mount directory contains no user-controlled path components. */
static int mount_state(struct media *m)
{
	FILE *f = setmntent("/proc/self/mounts", "r");
	if (!f) return -1;
	struct mntent *e;
	int result = 0;
	while ((e = getmntent(f))) {
		if (!strcmp(e->mnt_dir, m->mountpoint)) {
			if (strcmp(e->mnt_fsname, m->device)) { result = -1; break; }
			m->readonly = !!hasmntopt(e, "ro");
			result = 1;
		} else {
			struct stat st;
			if (!strcmp(e->mnt_fsname, m->device) ||
			    (!stat(e->mnt_fsname, &st) && S_ISBLK(st.st_mode) && st.st_rdev == m->dev)) {
				result = -1;
				break;
			}
		}
	}
	endmntent(f);
	return result;
}

static int by_device(const void *a, const void *b)
{
	return strcmp(((const struct media *)a)->device, ((const struct media *)b)->device);
}

static void remove_disconnected(void)
{
	int lock = lock_mounts();
	if (lock < 0) return;
	FILE *f = setmntent("/proc/self/mounts", "r");
	if (!f) { close(lock); return; }
	struct mntent *e;
	while ((e = getmntent(f))) {
		if (!below(MEDIA_DIR, e->mnt_dir) || !strcmp(MEDIA_DIR, e->mnt_dir)) continue;
		struct media old = {0};
		if (strlen(e->mnt_fsname) >= sizeof old.device || strlen(e->mnt_dir) >= sizeof old.mountpoint) continue;
		strcpy(old.device, e->mnt_fsname);
		strcpy(old.mountpoint, e->mnt_dir);
		/* Remove a mount only if the original disk sequence is no longer
		   present. An open volume or active copy will keep it busy. */
		const char *suffix = old.mountpoint + strlen(MEDIA_DIR) + 1;
		char *end;
		old.seq = strtoull(suffix, &end, 10);
		if (end == suffix || *end != '-' || strncmp(old.device, "/dev/", 5)) continue;
		struct stat st;
		if (!stat(old.device, &st)) old.dev = st.st_rdev;
		if (!inspect(&old, 0)) continue;
		if (!umount(old.mountpoint)) rmdir(old.mountpoint);
	}
	endmntent(f);
	close(lock);
}

void media_scan(void)
{
	remove_disconnected();
	DIR *d = opendir("/sys/class/block");
	if (!d) return;
	struct media *found = NULL;
	int n = 0;
	struct dirent *e;
	while ((e = readdir(d))) {
		struct media m = {0};
		if (e->d_name[0] == '.' || snprintf(m.device, sizeof m.device, "/dev/%s", e->d_name) >= (int)sizeof m.device ||
		    inspect(&m, 1)) continue;
		int state = mount_state(&m);
		if (state < 0) continue;
		m.mounted = state;
		struct media *next = realloc(found, (size_t)(n + 1) * sizeof m);
		if (!next) break;
		found = next;
		found[n++] = m;
	}
	closedir(d);
	if (n > 1) qsort(found, (size_t)n, sizeof *found, by_device);
	free(media);
	media = found;
	media_count = n;
}

struct media *media_for(const char *path)
{
	for (int i = 0; i < media_count; i++) if (below(media[i].mountpoint, path)) return &media[i];
	return NULL;
}

static int lock_mounts(void)
{
	if (mkdir(MEDIA_DIR, 0700) && errno != EEXIST) return -1;
	int fd = open(MEDIA_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return -1;
	struct stat st;
	if (fstat(fd, &st) || st.st_uid || (st.st_mode & 077) || flock(fd, LOCK_EX)) {
		close(fd); errno = EPERM; return -1;
	}
	return fd;
}

int media_mount(struct media *m)
{
	int lock = lock_mounts();
	if (lock < 0) return -1;
	int r = -1;
	if (inspect(m, 0)) goto done;
	if (!filesystem(m->type)) { errno = EOPNOTSUPP; goto done; }
	int state = mount_state(m);
	if (state == 1) { r = 0; goto done; }
	if (state < 0) { errno = EBUSY; goto done; }
	if (mkdir(m->mountpoint, 0700)) {
		if (errno != EEXIST || rmdir(m->mountpoint) || mkdir(m->mountpoint, 0700)) goto done;
	}
	const char *type = m->type, *opts = NULL;
	if (!strcmp(type, "ntfs")) { type = "ntfs3"; opts = "uid=0,gid=0,umask=077,iocharset=utf8"; }
	else if (!strcmp(type, "vfat") || !strcmp(type, "exfat")) opts = "uid=0,gid=0,umask=077,iocharset=utf8";
	else if (!strcmp(type, "ext2") || !strcmp(type, "ext3")) type = "ext4";
	unsigned long flags = MS_NOSUID | MS_NODEV | MS_NOEXEC | MS_NOSYMFOLLOW | (m->readonly ? MS_RDONLY : 0);
	r = mount(m->device, m->mountpoint, type, flags, opts);
	if (r && !(flags & MS_RDONLY) && (errno == EROFS || errno == EACCES || errno == EINVAL)) {
		r = mount(m->device, m->mountpoint, type, flags | MS_RDONLY, opts);
		if (!r) m->readonly = 1;
	}
	if (r) {
		int saved = errno;
		rmdir(m->mountpoint);
		errno = saved;
	} else if (inspect(m, 0)) {
		umount(m->mountpoint);
		rmdir(m->mountpoint);
		r = -1;
		errno = ENODEV;
	}
done:
	if (!r) m->mounted = 1;
	int saved = errno;
	close(lock);
	errno = saved;
	return r;
}

int media_eject(struct media *m)
{
	int lock = lock_mounts();
	if (lock < 0) return -1;
	int r = -1;
	if (mount_state(m) == 1) {
		/* A normal unmount flushes writes and refuses while files are open. */
		int fd = open(m->mountpoint, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (fd >= 0) {
			r = syncfs(fd);
			int error = errno;
			close(fd);
			errno = error;
			if (!r) r = umount(m->mountpoint);
		}
		if (!r) { m->mounted = 0; rmdir(m->mountpoint); }
	} else errno = ENODEV;
	int saved = errno;
	close(lock);
	errno = saved;
	return r;
}

int media_pin(const char *path)
{
	struct media *m = media_for(path);
	if (!m) { errno = ENODEV; return -1; }
	int lock = lock_mounts();
	if (lock < 0) return -1;
	int fd = -1;
	if (!inspect(m, 0) && mount_state(m) == 1)
		fd = open(m->mountpoint, O_PATH | O_DIRECTORY | O_CLOEXEC);
	else errno = ENODEV;
	int saved = errno;
	close(lock);
	errno = saved;
	return fd;
}

int media_watch(void)
{
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	if (fd < 0) return -1;
	struct sockaddr_nl a = { .nl_family = AF_NETLINK, .nl_groups = 1 };
	if (bind(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}

int media_event(int fd)
{
	char buf[8192];
	int changed = 0;
	for (;;) {
		struct sockaddr_nl a = {0};
		socklen_t len = sizeof a;
		ssize_t n = recvfrom(fd, buf, sizeof buf - 1, 0, (struct sockaddr *)&a, &len);
		if (n < 0 && errno == ENOBUFS) return 1;
		if (n <= 0) return changed;
		if (a.nl_pid) continue;
		buf[n] = 0;
		for (ssize_t i = 0; i < n; i += (ssize_t)strlen(buf + i) + 1)
			if (!strcmp(buf + i, "SUBSYSTEM=block")) changed = 1;
	}
}
