/* vunlock: the first Voidix program (process 1 inside the boot file).
   Shows the password screen, unlocks the encrypted disk (LUKS2), mounts
   the system, picks the generation and hands over to vinit.
   Kernel command line: voidix.disk=<LUKS UUID>, or on the installer stick voidix.live=<ext4 UUID> (live.c).
   voidix.keys=us: the keyboard is a US one, not UK. */
#define _GNU_SOURCE
#include "crypto.h"
#include "dm.h"
#include "kbd.h"
#include "live.h"
#include "luks2.h"
#include "screen.h"
#include "font.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/input.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

#define ROOT_NAME "voidix-root"
#define SYSROOT "/sysroot"
#define GEN_DIR SYSROOT "/var/lib/vx/generations"
#define BOOT_STATE SYSROOT "/var/lib/vx/boot"

static int kmsg = -1;

static void logmsg(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	int n = snprintf(buf, sizeof buf, "<6>vunlock: ");
	vsnprintf(buf + n, sizeof buf - n, fmt, ap);
	va_end(ap);
	if (kmsg >= 0) write(kmsg, buf, strlen(buf));
}

static long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

/* ---- password screen ------------------------------------------------- */

struct ui {
	struct screen scr;
	int have_screen;
	struct kbd kbd;
	char pw[512];
	size_t pwlen;
	int busy;
	int submit, rollback;
	const char *msg;
	int caps_drawn;
	long long shake_start;        /* 0 = not shaking */
	int full_redraw;
};

static void draw(struct ui *u, int xoff)
{
	if (!u->have_screen) return;
	struct screen *s = &u->scr;
	draw_unlock(s, u->pw, u->pwlen, u->busy, u->kbd.caps, u->msg, xoff, u->full_redraw);
	u->full_redraw = 0;
	u->caps_drawn = u->kbd.caps;
	if (screen_flush(s) < 0) u->have_screen = 0;
}

static void clear_pw(struct ui *u)
{
	wipe(u->pw, sizeof u->pw);
	u->pwlen = 0;
}

static void on_key(void *ctx, const struct kbd_event *e)
{
	struct ui *u = ctx;
	if ((e->mods & MOD_CTRL) && (e->mods & MOD_ALT) && e->key == KEY_DELETE) {
		logmsg("Ctrl+Alt+Delete: restarting\n");
		sync();
		reboot(RB_AUTOBOOT);
	}
	if (u->busy || u->shake_start) return;
	if (e->key == KEY_ENTER || e->key == KEY_KPENTER) {
		if (u->pwlen) { u->submit = 1; u->rollback = (e->mods & MOD_SHIFT) != 0; }
		return;
	}
	if (e->key == KEY_BACKSPACE) {
		while (u->pwlen && ((unsigned char)u->pw[u->pwlen - 1] & 0xc0) == 0x80) u->pw[--u->pwlen] = 0;
		if (u->pwlen) u->pw[--u->pwlen] = 0;
		u->msg = NULL;
		return;
	}
	if (e->key == KEY_ESC || ((e->mods & MOD_CTRL) && e->cp == 'u')) { clear_pw(u); return; }
	if (!e->cp || (e->mods & (MOD_CTRL | MOD_ALT))) return;
	char b[4];
	int n;
	uint32_t c = e->cp;
	if (c < 0x80) { b[0] = c; n = 1; }
	else if (c < 0x800) { b[0] = 0xc0 | (c >> 6); b[1] = 0x80 | (c & 63); n = 2; }
	else { b[0] = 0xe0 | (c >> 12); b[1] = 0x80 | ((c >> 6) & 63); b[2] = 0x80 | (c & 63); n = 3; }
	if (u->pwlen + n < sizeof u->pw - 1) { memcpy(u->pw + u->pwlen, b, n); u->pwlen += n; }
	u->msg = NULL;
}

/* ---- finding and opening the disk ----------------------------------- */

/* Returns 1 unlocked + active, 0 wrong password, -1 error (msg set). */
static int unlock(struct ui *u, const char *disk, char *dmpath, size_t dmlen)
{
	static char err[160];
	int fd = open(disk, O_RDONLY | O_CLOEXEC);
	if (fd < 0) { u->msg = "Could not open the disk"; return -1; }
	struct luks2 h;
	if (luks2_read(fd, &h, err, sizeof err)) {
		logmsg("header: %s\n", err);
		u->msg = "The disk's encryption header is damaged";
		close(fd);
		return -1;
	}
	uint8_t key[LUKS2_MAX_KEY];
	int slot = -1;
	long long t0 = now_ms();
	int kl = luks2_unlock(fd, &h, u->pw, u->pwlen, key, &slot);
	long long t1 = now_ms();
	if (kl <= 0) {
		close(fd);
		if (kl < 0) { u->msg = "Unlocking failed (not enough memory?)"; return -1; }
		logmsg("wrong password (%lld ms)\n", t1 - t0);
		return 0;
	}
	logmsg("unlocked with keyslot %d in %lld ms\n", slot, t1 - t0);
	struct stat st;
	uint64_t bytes = 0;
	fstat(fd, &st);
	ioctl(fd, BLKGETSIZE64, &bytes);
	close(fd);
	char dev[32], table[512], dmuuid[128], hexuuid[40];
	snprintf(dev, sizeof dev, "%u:%u", major(st.st_rdev), minor(st.st_rdev));
	size_t j = 0;
	for (const char *p = h.uuid; *p && j < sizeof hexuuid - 1; p++) if (*p != '-') hexuuid[j++] = *p;
	hexuuid[j] = 0;
	snprintf(dmuuid, sizeof dmuuid, "CRYPT-LUKS2-%s-%s", hexuuid, ROOT_NAME);
	uint64_t sectors;
	int r = luks2_dm_table(&h, key, kl, dev, bytes, LUKS2_DM_DISCARDS | LUKS2_DM_NO_QUEUES, table, sizeof table, &sectors);
	wipe(key, sizeof key);
	if (r == 0) r = dm_create_crypt(ROOT_NAME, dmuuid, sectors, table, dmpath, dmlen);
	wipe(table, sizeof table);
	if (r) {
		logmsg("device-mapper: %s\n", strerror(errno));
		u->msg = "Could not set up the encrypted disk";
		return -1;
	}
	return 1;
}

/* ---- generations ----------------------------------------------------- */

struct boot_state { int current, previous, tries, failed; };

static void read_state(struct boot_state *b)
{
	memset(b, 0, sizeof *b);
	FILE *f = fopen(BOOT_STATE, "r");
	if (f) {
		char line[128], k[32];
		int v;
		while (fgets(line, sizeof line, f))
			if (sscanf(line, " %31[a-z] = %d", k, &v) == 2) {
				if (!strcmp(k, "current")) b->current = v;
				else if (!strcmp(k, "previous")) b->previous = v;
				else if (!strcmp(k, "tries")) b->tries = v;
				else if (!strcmp(k, "failed")) b->failed = v;
			}
		fclose(f);
	}
	if (b->current <= 0) {               /* no state yet: newest generation */
		DIR *d = opendir(GEN_DIR);
		struct dirent *e;
		while (d && (e = readdir(d))) {
			int g = atoi(e->d_name);
			if (g > b->current) b->current = g;
		}
		if (d) closedir(d);
	}
}

static void write_state(const struct boot_state *b)
{
	FILE *f = fopen(BOOT_STATE ".new", "w");
	if (!f) return;
	fprintf(f, "# Written at boot by vunlock; vinit resets tries after a successful boot.\n"
		"current = %d\nprevious = %d\ntries = %d\n", b->current, b->previous, b->tries);
	if (b->failed) fprintf(f, "failed = %d\n", b->failed);
	fflush(f);
	fsync(fileno(f));
	fclose(f);
	rename(BOOT_STATE ".new", BOOT_STATE);
	int d = open(SYSROOT "/var/lib/vx", O_RDONLY | O_DIRECTORY);
	if (d >= 0) { fsync(d); close(d); }
}

static int gen_exists(int g)
{
	char p[128];
	snprintf(p, sizeof p, GEN_DIR "/%d/bin", g);
	return g > 0 && access(p, F_OK) == 0;
}

/* Pick the generation for this boot; returns it, or -1. how: what happened. */
static int pick_generation(int rollback, const char **how)
{
	struct boot_state b;
	read_state(&b);
	*how = "normal";
	if (rollback && gen_exists(b.previous)) {
		*how = "previous version (Shift+Enter)";
		return b.previous;                       /* this boot only */
	}
	if (b.tries >= 2 && gen_exists(b.previous)) {
		logmsg("generation %d failed to boot twice: going back to %d\n", b.current, b.previous);
		b.failed = b.current;
		b.current = b.previous;
		b.previous = 0;
		b.tries = 0;
		*how = "automatic rollback";
	}
	if (!gen_exists(b.current)) return -1;
	b.tries++;
	write_state(&b);
	return b.current;
}

/* ---- handing over ---------------------------------------------------- */

/* Free the boot file's memory: delete everything except mounts and, the
   first time (keep_firmware), the firmware: a driver may still load
   firmware while we switch. */
static void free_initramfs(int dirfd, dev_t rootdev, const char *rel, int keep_firmware)
{
	DIR *d = fdopendir(dirfd);
	if (!d) { close(dirfd); return; }
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char path[600];
		snprintf(path, sizeof path, "%s/%s", rel, e->d_name);
		if (keep_firmware && (!strcmp(path, "/usr/lib/firmware") || !strcmp(path, "/lib"))) continue;
		struct stat st;
		if (fstatat(dirfd, e->d_name, &st, AT_SYMLINK_NOFOLLOW)) continue;
		if (S_ISDIR(st.st_mode)) {
			if (st.st_dev != rootdev) continue;          /* a mount point */
			int sub = openat(dirfd, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
			if (sub >= 0) free_initramfs(sub, rootdev, path, keep_firmware);
			unlinkat(dirfd, e->d_name, AT_REMOVEDIR);
		} else {
			unlinkat(dirfd, e->d_name, 0);
		}
	}
	closedir(d);
}

static int switch_root(void)
{
	struct stat st;
	stat("/", &st);
	int old_root = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);   /* for the second sweep below */
	free_initramfs(open("/", O_RDONLY | O_DIRECTORY), st.st_dev, "", 1);
	const char *m[] = { "/dev", "/proc", "/sys" };
	for (int i = 0; i < 3; i++) {
		char to[64];
		snprintf(to, sizeof to, SYSROOT "%s", m[i]);
		if (mount(m[i], to, NULL, MS_MOVE, NULL)) logmsg("move %s: %s\n", m[i], strerror(errno));
	}
	if (chdir(SYSROOT) || mount(".", "/", NULL, MS_MOVE, NULL) || chroot(".") || chdir("/")) {
		logmsg("switch root: %s\n", strerror(errno));
		return -1;
	}
	/* From here on the kernel reads firmware from the disk (process 1's root is where it looks, and that is now the
	   system's /usr/lib/firmware). The copy in the boot file's memory can no longer be reached by a path, but it would
	   stay in memory for good (about 6 MB): delete it through the folder opened before the switch. */
	if (old_root >= 0) free_initramfs(old_root, st.st_dev, "", 0);
	return 0;
}

static void fatal_screen(struct ui *u, const char *msg)
{
	logmsg("%s\n", msg);
	u->msg = msg;
	u->busy = 0;
	clear_pw(u);
	draw(u, 0);
	u->busy = 1;                                 /* keys do nothing now, except Ctrl+Alt+Delete (restart), see on_key */
	for (;;) {
		struct pollfd p[KBD_MAX + 1];
		int n = kbd_pollfds(&u->kbd, p, KBD_MAX + 1);
		if (n <= 0) pause();
		poll(p, n, -1);
		kbd_read(&u->kbd, on_key, u);
	}
}

/* The system is mounted at SYSROOT: pick its version, let go of the screen and keyboards, start process 1. Returns only when
   that fails. */
static void hand_over(struct ui *u, int rollback)
{
	const char *how;
	int gen = pick_generation(rollback, &how);
	if (gen < 0) fatal_screen(u, "No system version found on the disk");
	char gpath[128];
	snprintf(gpath, sizeof gpath, GEN_DIR "/%d", gen);
	if (mount(gpath, SYSROOT "/usr", NULL, MS_BIND, NULL) ||
	    mount(NULL, SYSROOT "/usr", NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NODEV | MS_NOSUID, NULL))
		fatal_screen(u, "Could not mount the system version");
	logmsg("generation %d (%s)\n", gen, how);
	long long t_hand = now_ms();

	/* Leave the background on screen for vterm (only the dots area needs
	   clearing); release the keyboards. */
	int from_stick = !access(SYSROOT LIVE_START, X_OK);
	u->msg = from_stick ? "Voidix is starting from the stick. This can take a minute." : NULL;      /* it loads the drivers now */
	draw(u, 0);
	if (u->have_screen) screen_close(&u->scr, 1);
	kbd_close(&u->kbd);

	long long t_sw = now_ms();
	if (switch_root()) fatal_screen(u, "Could not switch to the system");
	long long t_wipe = now_ms();
	argon2_wait();                               /* the threads that wipe the password check's memory would end with this program */
	logmsg("timing: screen and keyboard released in %lld ms, switch in %lld ms, waited %lld ms for the wiping; starting vinit\n",
	       t_sw - t_hand, t_wipe - t_sw, now_ms() - t_wipe);
	char genenv[32];
	snprintf(genenv, sizeof genenv, "VOIDIX_GENERATION=%d", gen);
	/* On the stick a script loads this PC's drivers first and then starts vinit itself. */
	char *argv[] = { from_stick ? LIVE_START : "/usr/bin/vinit", NULL };
	char *envp[] = { "PATH=/usr/bin", genenv, NULL };
	if (kmsg >= 0) close(kmsg);
	execve(argv[0], argv, envp);
	kmsg = open("/dev/kmsg", O_WRONLY);
	logmsg("cannot start %s: %s\n", argv[0], strerror(errno));
}

int main(void)
{
	mkdir("/dev", 0755); mkdir("/proc", 0755); mkdir("/sys", 0755); mkdir(SYSROOT, 0755);
	mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
	mount("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
	/* No kernel console: stdin/stdout/stderr may be missing. Fill them. */
	int null = open("/dev/null", O_RDWR);
	if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); if (null > 2) close(null); }
	kmsg = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	/* (The password needs no mlock: there is no swap, our kernel has none. With mlockall one thread had to fill the whole gibibyte of the
	   password check before it began: 0.2 s of every start, 2026-12-27.) */
	int rcu = open("/sys/kernel/rcu_expedited", O_WRONLY | O_CLOEXEC);     /* closing a keyboard takes 0.05 ms, not 45; vinit does it too */
	if (rcu >= 0) { if (write(rcu, "1", 1) < 0) logmsg("rcu_expedited: %s\n", strerror(errno)); close(rcu); }

	static struct ui u;
	char uuid[64], disk[300] = "", dmpath[64];
	luks2_boot_option("voidix.disk", uuid, sizeof uuid);
	crypto_init();
	u.have_screen = screen_open(&u.scr, 3000) == 0;
	if (u.have_screen) logmsg("display %s (%s) %ux%u\n", u.scr.path, u.scr.driver, u.scr.width, u.scr.height);
	else logmsg("no display found; typing the password still works\n");
	long long t_kbd = now_ms();
	char keys[8];
	luks2_boot_option("voidix.keys", keys, sizeof keys);
	kbd_layout(!strcmp(keys, "us"));
	kbd_open(&u.kbd, 1);
	long long t_draw = now_ms();
	u.full_redraw = 1;
	draw(&u, 0);
	logmsg("timing: %d keyboard(s) in %lld ms, first screen drawn in %lld ms\n",
	       u.kbd.n, t_draw - t_kbd, now_ms() - t_draw);
	char live[64], err[160] = "";
	luks2_boot_option("voidix.live", live, sizeof live);
	if (live[0]) {
		u.busy = 1;
		u.msg = "Voidix is starting from the stick. This can take a minute.";
		u.full_redraw = 1;
		draw(&u, 0);
		long long t = now_ms();
		while (live_find(live, disk, sizeof disk)) {       /* USB needs a moment; slow sticks a few seconds */
			if (now_ms() - t > 60000) fatal_screen(&u, "The Voidix stick was not found");
			usleep(100000);
		}
		logmsg("stick %s after %lld ms\n", disk, now_ms() - t);
		if (live_mount(disk, SYSROOT, err, sizeof err)) fatal_screen(&u, err);
		hand_over(&u, 0);
	}
	if (!uuid[0]) fatal_screen(&u, "No disk given (voidix.disk= missing)");

	long long submit_at = 0, scan_ms = 0;
	int scans = 0, prepared = 0;
	for (;;) {
		/* (after the first letter is drawn: its dot must not wait) */
		if (u.pwlen && !prepared && disk[0] && !u.submit && !u.shake_start) { luks2_prepare(disk); prepared = 1; }
		struct pollfd p[KBD_MAX + 1];
		int n = kbd_pollfds(&u.kbd, p, KBD_MAX + 1);
		int timeout = u.shake_start ? 16 :
			(!disk[0] || !u.have_screen || !strcmp(u.scr.driver, "simpledrm")) ? 100 : -1;
		poll(p, n, timeout);
		size_t before = u.pwlen;
		int caps_before = u.kbd.caps;
		kbd_read(&u.kbd, on_key, &u);
		int dirty = before != u.pwlen || caps_before != u.kbd.caps;

		/* The GPU driver replaces the firmware screen: move over to it. */
		if ((u.have_screen && screen_upgrade_ready(&u.scr)) || !u.have_screen) {
			if (u.have_screen) screen_close(&u.scr, 0);
			u.have_screen = screen_open(&u.scr, u.have_screen ? 2000 : 0) == 0;
			if (u.have_screen) {
				logmsg("display now %s (%s)\n", u.scr.path, u.scr.driver);
				u.full_redraw = 1;
				dirty = 1;
			}
		}
		if (!disk[0]) {
			long long t = now_ms();
			int found = luks2_find(uuid, disk, sizeof disk) == 0;
			scans++;
			scan_ms += now_ms() - t;
			if (found) logmsg("disk %s (after %d scans, %lld ms scanning)\n", disk, scans, scan_ms);
		}

		if (u.shake_start) {
			long long t = now_ms() - u.shake_start;
			if (t >= 360) { u.shake_start = 0; clear_pw(&u); draw(&u, 0); continue; }
			double a = (1.0 - t / 360.0) * u.scr.height / 60.0;
			draw(&u, (int)(a * sin(t / 360.0 * 6 * M_PI)));
			continue;
		}
		if (u.submit && !disk[0]) {
			if (!submit_at) submit_at = now_ms();
			if (now_ms() - submit_at > 1500 && !u.msg) { u.msg = "Looking for the Voidix disk\xe2\x80\xa6"; dirty = 1; }
		}
		if (u.submit && disk[0]) {
			u.submit = 0;
			submit_at = 0;
			u.busy = 1;
			u.msg = u.rollback ? "Starting the previous version" : NULL;
			draw(&u, 0);
			int r = unlock(&u, disk, dmpath, sizeof dmpath);
			u.busy = prepared = 0;
			if (r == 1) break;
			if (r == 0) { u.msg = NULL; u.shake_start = now_ms(); continue; }
			clear_pw(&u);
			dirty = 1;
		}
		if (dirty) draw(&u, 0);
	}
	clear_pw(&u);

	if (mount(dmpath, SYSROOT, "ext4", MS_NOATIME, "discard"))
		fatal_screen(&u, "Could not open the system (ext4 mount failed)");
	hand_over(&u, u.rollback);
	return 1;     /* the kernel then stops and shows its log on screen */
}
