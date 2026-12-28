/* Two small programs for tests/vinit/stop-vm.sh. As process 1: what vunlock does before it starts vinit (without a password and a screen).
   Otherwise the service "vterm": it stands in for the desktop (vshell), which passes a person's click on to vpower.
     usage as a service: vterm restart | off | button | stay */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/io.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static void tell(const char *s) { if (!ioperm(0xe9, 1, 1)) while (*s) outb(*s++, 0xe9); }     /* to the test, through QEMU's debug port */

static void first(void)
{
	mkdir("/dev", 0755); mkdir("/proc", 0755); mkdir("/sys", 0755); mkdir("/new", 0755);
	mount("dev", "/dev", "devtmpfs", 0, "mode=0755"); mount("proc", "/proc", "proc", 0, NULL); mount("sys", "/sys", "sysfs", 0, NULL);
	tell("first ");
	const char *disk[] = { "/dev/sda", "/dev/nvme0n1" };
	int up = 0;
	for (int i = 0; i < 1200 && !up; i++) {
		up = !mount(disk[i % 2], "/new", "ext4", 0, NULL);
		if (!up) usleep(50000);
	}
	if (!up) { tell("no-disk "); for (;;) pause(); }
	if (mount("/new/var/lib/vx/generations/1", "/new/usr", NULL, MS_BIND, NULL)) tell("no-usr ");
	mount(NULL, "/new/usr", NULL, MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NODEV | MS_NOSUID, NULL);
	const char *m[] = { "/dev", "/proc", "/sys" };
	for (int i = 0; i < 3; i++) { char to[32]; snprintf(to, sizeof to, "/new%s", m[i]); mount(m[i], to, NULL, MS_MOVE, NULL); }
	if (chdir("/new") || mount(".", "/", NULL, MS_MOVE, NULL) || chroot(".") || chdir("/")) tell("no-switch ");
	char *argv[] = { "/usr/bin/vinit", NULL }, *envp[] = { "PATH=/usr/bin", "VOIDIX_GENERATION=1", NULL };
	execve(argv[0], argv, envp);
	tell("no-vinit ");
	for (;;) pause();
}

static double since_start(void) { static double t0; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); double n = t.tv_sec + t.tv_nsec / 1e9; if (!t0) t0 = n; return n - t0; }

int main(int argc, char **argv)
{
	if (getpid() == 1) first();
	const char *what = argc > 1 ? argv[1] : "";
	since_start();
	int s = -1;
	for (int i = 0; i < 500; i++) {                     /* vpower opens its sockets at about the same time */
		struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/run/vpower/shell" };
		s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (!connect(s, (struct sockaddr *)&a, sizeof a)) break;
		close(s); s = -1; usleep(20000);
	}
	if (s < 0) { tell("no-vpower "); pause(); }
	if (write(s, "asks\n", 5) != 5) tell("no-write ");
	sleep(2);                                           /* "within seconds of the desktop appearing" */
	const char *send = !strcmp(what, "restart") ? "reboot\n" : !strcmp(what, "off") ? "poweroff\n" : NULL;
	if (!strcmp(what, "stay")) { sleep(12); send = "poweroff\n"; }
	if (!send) { tell("press-now "); for (;;) pause(); }     /* the test presses the PC's power button */
	char line[64]; snprintf(line, sizeof line, "sent-after-%.1f-s ", since_start());
	if (write(s, send, strlen(send)) < 0) tell("no-write ");
	tell(line);
	printf("test: %s after %.1f s\n", what, since_start()); fflush(stdout);
	for (;;) pause();
}
