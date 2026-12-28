/* A power off or restart that was clicked in the desktop counts as a good start (shutdown_all in core/vinit/main.c, lib/shutdown.h).
   Process 1 of a new PID namespace (click-test.sh): a child without any rights, as vpower is, sends the real signals; the code of vinit
   reads them. Only mount, reboot and the start of vupdate are stand-ins: the real ones would reach this computer. */
#define _GNU_SOURCE
#include <setjmp.h>
#include <stdarg.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <unistd.h>
int fake_mount(const char *a, const char *b, const char *c, unsigned long d, const void *e);
int fake_reboot(int how);
int fake_execl(const char *path, const char *arg, ...);
#define mount fake_mount
#define reboot fake_reboot
#define execl fake_execl
#define main vinit_main
#include "../../core/vinit/main.c"
#undef mount
#undef reboot
#undef execl
#undef main

static int pass, failn, went = -1;
static jmp_buf back;
int fake_mount(const char *a, const char *b, const char *c, unsigned long d, const void *e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 0; }
int fake_reboot(int how) { went = how; longjmp(back, 1); }
int fake_execl(const char *path, const char *arg, ...)          /* vupdate WHAT: leaves /var/lib/vupdate-WHAT, or hangs */
{
	(void)path;
	va_list l; va_start(l, arg);
	char p[100]; snprintf(p, sizeof p, "/var/lib/vupdate-%s", va_arg(l, char *));
	close(open(p, O_CREAT | O_WRONLY, 0600));
	if (!access("/var/lib/hang", F_OK)) for (;;) pause();
	_exit(0);
}
static int ran(const char *what) { char p[100]; snprintf(p, sizeof p, "/var/lib/vupdate-%s", what); return !unlink(p); }

static void ok(int c, const char *what) { printf("%s %s\n", c ? "ok  " : "FAIL", what); if (c) pass++; else failn++; fflush(stdout); }

static void put(const char *text) { FILE *f = fopen(BOOT_STATE, "w"); fputs(text, f); fclose(f); }
static int is(const char *text)
{
	char b[400] = "";
	FILE *f = fopen(BOOT_STATE, "r");
	if (f) { b[fread(b, 1, sizeof b - 1, f)] = 0; fclose(f); }
	return !strcmp(b, text);
}

/* One start that ends with signal `sig`; value: what comes with it (-1: a plain kill). Returns what reboot() was asked for. */
static int ends(int sfd, int sig, int value)
{
	went = -1;
	pid_t p = fork();
	if (!p) {
		struct __user_cap_header_struct h = { _LINUX_CAPABILITY_VERSION_3, 0 };
		struct __user_cap_data_struct d[2] = { { 0 } };
		if (syscall(SYS_capset, &h, d)) _exit(3);
		int r = value < 0 ? kill(1, sig) : sigqueue(1, sig, (union sigval){ .sival_int = value });
		_exit(r ? 4 : 0);
	}
	struct pollfd f = { .fd = sfd, .events = POLLIN };
	if (!setjmp(back)) for (int i = 0; i < 20 && went < 0; i++) if (poll(&f, 1, 500) > 0) handle_signals(sfd);
	return went;
}

#define BEFORE(t) "# Written at boot\ncurrent = 136\nprevious = 135\ntries = " #t "\n"
int main(void)
{
	if (getpid() != 1) { fprintf(stderr, "run me with click-test.sh\n"); return 2; }
	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGCHLD); sigaddset(&mask, SIGTERM); sigaddset(&mask, SIGINT); sigaddset(&mask, SIGUSR2); sigaddset(&mask, SIGHUP);
	sigprocmask(SIG_BLOCK, &mask, NULL);
	int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
	mkdir("/var/lib/vx", 0755); mkdir("/var/lib/voidix", 0755);
	close(open("/var/lib/voidix/kernel-trial", O_CREAT | O_WRONLY, 0600));

	put(BEFORE(2));
	ok(ends(sfd, SIGTERM, SHUTDOWN_BY_CLICK) == RB_AUTOBOOT && is(BEFORE(0)), "restart by a click: it restarts, and the count of starts is 0 again");
	boot_confirmed = 0; put(BEFORE(1));
	ok(ends(sfd, SIGUSR2, SHUTDOWN_BY_CLICK) == RB_POWER_OFF && is(BEFORE(0)), "power off by a click: the same");
	ok(!ran("started"), "a new kernel on trial is not judged in a shutdown");
	ok(ran("again"), "but the next start tries it again");
	boot_confirmed = 0; put(BEFORE(1));
	ok(ends(sfd, SIGUSR2, -1) == RB_POWER_OFF && is(BEFORE(1)), "power button (a plain signal): off, and the start still counts as failed");
	ok(ends(sfd, SIGTERM, -1) == RB_AUTOBOOT && is(BEFORE(1)), "the command reboot, Ctrl+Alt+Delete: the same");
	ok(ends(sfd, SIGTERM, 1) == RB_AUTOBOOT && is(BEFORE(1)), "another value: the same");
	ok(ends(sfd, SIGINT, -1) == RB_AUTOBOOT && is(BEFORE(1)), "the kernel's Ctrl+Alt+Delete: the same");
	ok(!ran("again"), "after these, a new kernel is not tried again");
	boot_confirmed = 1; put(BEFORE(7));
	ok(ends(sfd, SIGTERM, SHUTDOWN_BY_CLICK) == RB_AUTOBOOT && is(BEFORE(7)), "a start that counts already: the file is left alone");
	ok(ran("again"), "a new kernel that is still being looked at then is tried again, too");
	close(open("/var/lib/hang", O_CREAT | O_WRONLY, 0600));
	long long t = now_ms();
	ok(ends(sfd, SIGTERM, SHUTDOWN_BY_CLICK) == RB_AUTOBOOT && now_ms() - t < AGAIN_S * 1000 + 2000, "when vupdate hangs, the PC restarts all the same");
	unlink("/var/lib/hang"); ran("again"); unlink(KERNEL_TRIAL);
	ok(ends(sfd, SIGTERM, SHUTDOWN_BY_CLICK) == RB_AUTOBOOT && !ran("again"), "without a new kernel on trial, vupdate is not started");
	close(open(KERNEL_TRIAL, O_CREAT | O_WRONLY, 0600));
	boot_confirmed = 0; unlink(BOOT_STATE);
	ok(ends(sfd, SIGTERM, SHUTDOWN_BY_CLICK) == RB_AUTOBOOT && access(BOOT_STATE, F_OK), "no file: it restarts all the same");
	boot_confirmed = 0; mkdir(BOOT_STATE ".new", 0755); put(BEFORE(1));
	ok(ends(sfd, SIGTERM, SHUTDOWN_BY_CLICK) == RB_AUTOBOOT && is(BEFORE(1)), "a file that cannot be written: it restarts all the same");
	rmdir(BOOT_STATE ".new"); boot_confirmed = 0;
	confirm_boot();
	for (int i = 0; i < 50 && access("/var/lib/vupdate-started", F_OK); i++) usleep(20000);
	ok(is(BEFORE(0)) && !access("/var/lib/vupdate-started", F_OK), "after boot-ok-after seconds: as before, with the look at the kernel");
	printf("%d passed, %d failed\n", pass, failn);
	return failn != 0;
}
