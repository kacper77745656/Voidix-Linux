/* The small programs of tests/update/again-vm.sh, in one file.
     as process 1 (started by vunlock as the stick's own start program): finds out which boot file the PC took, as the kernels of real
       PCs know it from their command line, puts the PC's own disk in place of the stick and starts vinit
     vcomp        a service that only stays: the compositor
     vterm        a service that stands in for the desktop. Line N of /etc/plan says what it does in start N of the PC:
                  setup       the new kernel is on trial from the next start, as after an update; then as click 2
                  click N     a click on Restart, N seconds after its start
                  off N       a click on Shut down
                  button      the test presses the power button
                  judged      waits until vupdate has decided, then as click 1 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/io.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static void tell(const char *s) { if (!ioperm(0xe9, 1, 1)) while (*s) outb(*s++, 0xe9); }     /* to the test, through QEMU's debug port */
static void stop(const char *why) { tell("STOP: "); tell(why); tell("\n"); for (;;) pause(); }

#define GLOBAL "-8be4df61-93ca-11d2-aa0d-00e098032b8c"
static int var(const char *name, unsigned char *b, int n)
{
	char p[200];
	snprintf(p, sizeof p, "/new/efi/%s" GLOBAL, name);
	int f = open(p, O_RDONLY), r = f < 0 ? -1 : (int)read(f, b, n);
	if (f >= 0) close(f);
	return r;
}

/* The name at the end of the boot file that the firmware started. */
static void kernel_name(char *name, size_t n)
{
	unsigned char b[2000];
	char entry[20], label[200] = "", path[80], tail[64] = "";
	if (mount("efi", "/new/efi", "efivarfs", 0, NULL)) stop("no EFI variables");
	if (var("BootCurrent", b, sizeof b) < 6) stop("no BootCurrent");
	snprintf(entry, sizeof entry, "Boot%04X", b[4] | b[5] << 8);
	int r = var(entry, b, sizeof b);
	for (int i = 10, k = 0; i + 1 < r && b[i] && k < 199; i += 2) { label[k++] = (char)b[i]; label[k] = 0; }
	umount("/new/efi");
	if (mount("/dev/sda1", "/new/efi", "vfat", MS_RDONLY, NULL)) stop("no boot partition");
	snprintf(path, sizeof path, "/new/efi/EFI/%s", strstr(label, "(new kernel)") ? "voidix/next.efi" : strstr(label, "(previous") ? "voidix/previous.efi" : "BOOT/BOOTX64.EFI");
	int f = open(path, O_RDONLY);
	if (f < 0 || lseek(f, -16, SEEK_END) < 0 || read(f, tail, 16) != 16) stop("no boot file");
	close(f);
	umount("/new/efi");
	snprintf(name, n, "%s", tail);
	tell("start: "); tell(label[0] ? label : "?"); tell(", kernel "); tell(name); tell("\n");
}

static void first(void)
{
	static char kernel[200], esp[200];
	mount(NULL, "/", NULL, MS_REMOUNT, NULL);
	mkdir("/new", 0755);
	for (int i = 0; mount("/dev/sda3", "/new", "ext4", 0, NULL); i++) { if (i > 200) stop("no disk"); usleep(50000); }
	char name[64];
	kernel_name(name, sizeof name);
	if (mount("/new/var/lib/vx/generations/1", "/new/usr", NULL, MS_BIND, NULL)) stop("no /usr");
	mount(NULL, "/new/usr", NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NODEV | MS_NOSUID, NULL);
	const char *m[] = { "/dev", "/proc", "/sys" };
	for (int i = 0; i < 3; i++) { char to[32]; snprintf(to, sizeof to, "/new%s", m[i]); mount(m[i], to, NULL, MS_MOVE, NULL); }
	if (chdir("/new") || mount(".", "/", NULL, MS_MOVE, NULL) || chroot(".") || chdir("/")) stop("no switch");
	snprintf(kernel, sizeof kernel, "CMDLINE=quiet voidix.esp=ABCD-1234 voidix.kernel=%s", name);
	snprintf(esp, sizeof esp, "KERNEL=%s", name);
	char *argv[] = { "/usr/bin/vinit", NULL }, *envp[] = { "PATH=/usr/bin", "VOIDIX_GENERATION=1", kernel, esp, "VUPDATE_HOLD=6", NULL };
	execve(argv[0], argv, envp);
	stop("no vinit");
}

int main(int argc, char **argv)
{
	(void)argc;
	if (getpid() == 1) first();
	if (strstr(argv[0], "vcomp")) for (;;) pause();

	/* which start is it, and what is to be done in it? */
	int n = 0, after = 1;
	char line[80] = "", b[200];
	FILE *f = fopen("/var/starts", "r");
	if (f) { if (fscanf(f, "%d", &n) != 1) n = 0; fclose(f); }
	f = fopen("/var/starts", "w"); fprintf(f, "%d\n", n + 1); fflush(f); fsync(fileno(f)); fclose(f);
	f = fopen("/etc/plan", "r");
	for (int i = 0; f && i <= n; i++) if (!fgets(line, sizeof line, f)) line[0] = 0;
	line[strcspn(line, "\n")] = 0;
	snprintf(b, sizeof b, "  %s\n", line); tell(b);

	/* the desktop: what vupdate looks for, and the line to vpower */
	mkdir("/run/vshell", 0755);
	struct sockaddr_un c = { .sun_family = AF_UNIX, .sun_path = "/run/vshell/ctl" }, a = { .sun_family = AF_UNIX, .sun_path = "/run/vpower/shell" };
	int ctl = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0), s = -1;
	unlink(c.sun_path);
	if (bind(ctl, (struct sockaddr *)&c, sizeof c)) stop("no desktop socket");
	for (int i = 0; i < 500 && s < 0; i++) {
		s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (connect(s, (struct sockaddr *)&a, sizeof a)) { close(s); s = -1; usleep(20000); }
	}
	if (s < 0) stop("no vpower");
	if (!strcmp(line, "setup")) { if (system("sh /etc/setup >/var/setup.log 2>&1")) stop("setup"); after = 2; }
	else if (!strcmp(line, "judged")) { for (int i = 0; !access("/var/lib/voidix/kernel-trial", F_OK); i++) { if (i > 90) stop("not judged"); sleep(1); } }
	else if (!strcmp(line, "button")) { sleep(2); tell("  press-now\n"); for (;;) pause(); }
	else if (sscanf(line, "%*s %d", &after) != 1) stop("nothing planned");
	sleep(after);
	const char *send = !strncmp(line, "off", 3) ? "poweroff\n" : "reboot\n";
	if (write(s, send, strlen(send)) < 0) stop("no write");
	for (;;) pause();
}
