/* crash.so: a crash report from Mistral's WebKit processes (2026-11-20: pages on Amazon and claude.ai end WebKit's web page
 * process in Mistral, and nothing says why: WebKit's JavaScript engine catches the crash signals itself, so the kernel logs
 * nothing). Loaded into WebKit's processes with LD_PRELOAD when Mistral is started with MISTRAL_TEST containing x (engine_wpe.c).
 * On a fatal signal it writes to stderr (Mistral's log) which process, the signal, the address and the chain of calls (each
 * as library + offset, with the nearest exported name), then lets the signal do what it would have done.
 * JSC chains to the handler it found when it installs its own, so ours still runs for crashes that are not JSC's own. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static char comm[32] = "?";

static void say(const char *s) { (void)!write(2, s, strlen(s)); }

static const char *sig_name(int sig)
{
	switch (sig) {
	case SIGSEGV: return "SIGSEGV (bad memory access)";
	case SIGBUS: return "SIGBUS (bad memory access)";
	case SIGILL: return "SIGILL (bad instruction: often WebKit's own CRASH())";
	case SIGTRAP: return "SIGTRAP (WebKit's own CRASH() or an assertion)";
	case SIGABRT: return "SIGABRT (abort: g_error, an assertion or std::terminate)";
	case SIGFPE: return "SIGFPE (arithmetic)";
	case SIGSYS: return "SIGSYS (a system call the sandbox forbids)";
	}
	return "other";
}

static void on_fatal(int sig, siginfo_t *si, void *uc)
{
	(void)uc;
	static volatile sig_atomic_t busy;
	if (busy) { signal(sig, SIG_DFL); return; }        /* a crash in the report itself */
	busy = 1;
	char line[512];
	snprintf(line, sizeof line, "crash: %s (pid %d): signal %d %s, code %d, address %p\n", comm, (int)getpid(), sig, sig_name(sig),
	         si ? si->si_code : 0, si ? si->si_addr : NULL);
	say(line);
	void *fr[64];
	int n = backtrace(fr, 64);
	for (int i = 0; i < n; i++) {
		Dl_info di;
		if (dladdr(fr[i], &di) && di.dli_fname) {
			const char *base = strrchr(di.dli_fname, '/');
			base = base ? base + 1 : di.dli_fname;
			unsigned long off = (unsigned long)((char *)fr[i] - (char *)di.dli_fbase);
			if (di.dli_sname && di.dli_saddr)
				snprintf(line, sizeof line, "crash:  #%d %s+0x%lx (%s+0x%lx)\n", i, base, off, di.dli_sname,
				         (unsigned long)((char *)fr[i] - (char *)di.dli_saddr));
			else
				snprintf(line, sizeof line, "crash:  #%d %s+0x%lx\n", i, base, off);
		} else
			snprintf(line, sizeof line, "crash:  #%d %p\n", i, fr[i]);
		say(line);
	}
	/* The default action back, then return: the fault runs again (or abort() raises again) and the process ends as it would
	   have without us. (Done here, not only by SA_RESETHAND: when JSC's handler calls ours, SA_RESETHAND does nothing, and
	   the fault would come back to us for ever.) */
	signal(sig, SIG_DFL);
}

__attribute__((constructor)) static void crash_init(void)
{
	int fd = open("/proc/self/comm", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		ssize_t r = read(fd, comm, sizeof comm - 1);
		close(fd);
		comm[r > 0 ? r : 0] = 0;
		char *nl = strchr(comm, '\n');
		if (nl) *nl = 0;
	}
	void *warm[2];
	backtrace(warm, 2);                       /* loads the unwinder now, not inside the signal handler */
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_fatal;
	sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
	sigemptyset(&sa.sa_mask);
	static const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGABRT, SIGFPE, SIGSYS };
	for (size_t i = 0; i < sizeof sigs / sizeof *sigs; i++) sigaction(sigs[i], &sa, NULL);
}
