/* Argon2 in core/luks/crypto.c, with its own memory: helper threads fetch the pages and wipe them afterwards. The keys must be those of
   the plain library; whatever is given back must be wiped; there is never more than one memory; no thread or no memory to be had must
   not matter; the processors that the program may use stay the same. Memory fetched beforehand (argon2_prepare) is used, or given back. Built and run by argon-memory.sh. "exit": a program that ends
   right after the check has wiped everything too (run as a child of its own). */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *base; static size_t size, mapped; static int maps, two, dirty, no_threads, no_memory, used, little;
static FILE *test_fopen(const char *path, const char *mode)          /* (a computer with little memory left) */
{
	static char text[] = "MemTotal: 9999999 kB\nMemAvailable: 100000 kB\n";
	return little && !strcmp(path, "/proc/meminfo") ? fmemopen(text, sizeof text - 1, "r") : fopen(path, mode);
}
static void *test_mmap(void *a, size_t n, int pr, int fl, int fd, off_t off)
{
	if (no_memory) { errno = ENOMEM; return MAP_FAILED; }
	void *p = mmap(a, n, pr, fl, fd, off);
	pthread_mutex_lock(&mu); if (mapped) two++; base = p; size = mapped = (n + 4095) & ~(size_t)4095; maps++; pthread_mutex_unlock(&mu);
	return p;
}
static int test_munmap(void *a, size_t n)
{
	uint8_t *p = a; int bad = 0;
	for (size_t i = 0; i < n; i++) bad |= p[i];
	pthread_mutex_lock(&mu); dirty += bad != 0; mapped -= (n + 4095) & ~(size_t)4095; pthread_mutex_unlock(&mu);
	return munmap(a, n);
}
static int test_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) { return no_threads ? EAGAIN : pthread_create(t, a, fn, arg); }
#define mmap test_mmap
#define munmap test_munmap
#define pthread_create test_pthread_create
#define fopen test_fopen
#include "../../core/luks/crypto.c"
#undef mmap
#undef munmap
#undef pthread_create
#undef fopen

static int fails;
static void ok(const char *what, int good) { printf("%s  %s\n", good ? "PASS" : "FAIL", what); fails += !good; }
static void at_the_end(void) { if (mapped || dirty || !used) _exit(9); }

/* Does the library wipe the memory itself although the caller has a free function? (Then ours would be wiped twice, and slowly.) */
static uint8_t own[65536 * 1024]; static int left;
static int own_get(uint8_t **p, size_t n) { *p = n <= sizeof own ? own : NULL; return 0; }
static void own_free(uint8_t *p, size_t n) { left = 0; for (size_t i = 0; i < n; i++) left |= p[i]; }

int main(int argc, char **argv)
{
	uint8_t out[64], want[64], salt[32], pw[] = "a password";
	cpu_set_t before, after, one;
	sched_getaffinity(0, sizeof before, &before);
	setpriority(PRIO_PROCESS, 0, 3);
	for (int i = 0; i < 32; i++) salt[i] = (uint8_t)(i * 7 + 1);
	if (argc > 1 && !strcmp(argv[1], "exit")) {
		atexit(at_the_end);                 /* (runs after the one of crypto.c, which is set later) */
		used = !argon2_derive(2, pw, sizeof pw - 1, salt, 32, 1, 65536, 4, out, 64);
		return 0;
	}
	static const struct { unsigned t, m, p; } set[] = { { 1, 8, 1 }, { 1, 32, 4 }, { 3, 37, 1 }, { 2, 64, 8 }, { 4, 1000, 3 }, { 1, 4097, 2 }, { 2, 16384, 4 }, { 4, 65536, 4 }, { 1, 65539, 5 }, { 1, 131072, 16 } };
	int n = sizeof set / sizeof set[0], same = 1;
	for (int round = 0; round < 2; round++) for (int i = 0; i < n; i++) for (int type = 1; type <= 2; type++) for (int len = 32; len <= 64; len += 32) {
		int r = argon2_derive(type, pw, sizeof pw - 1, salt, 32, set[i].t, set[i].m, set[i].p, out, (size_t)len);
		int e = (type == 1 ? argon2i_hash_raw : argon2id_hash_raw)(set[i].t, set[i].m, set[i].p, pw, sizeof pw - 1, salt, 32, want, (size_t)len);
		if (r || e || memcmp(out, want, (size_t)len)) { same = 0; printf("      t %u m %u p %u type %d len %d: %d %d\n", set[i].t, set[i].m, set[i].p, type, len, r, e); }
	}
	argon2_wait();
	ok("the same keys as the plain library, 80 times", same);
	ok("everything was wiped before it was given back", !dirty && maps == 80);
	ok("nothing is left, and there were never two at once", !mapped && !two);

	argon2_context c = { .out = out, .outlen = 64, .pwd = pw, .pwdlen = sizeof pw - 1, .salt = salt, .saltlen = 32, .t_cost = 1, .m_cost = 65536, .lanes = 4,
			     .threads = 4, .version = ARGON2_VERSION_13, .allocate_cbk = own_get, .free_cbk = own_free };
	argon2_ctx(&c, Argon2_id);
	ok("the library leaves the wiping to us", left);

	no_threads = 1; dirty = 0;
	int r = argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64);
	argon2id_hash_raw(4, 65536, 4, pw, sizeof pw - 1, salt, 32, want, 64);
	ok("no helper threads to be had: the same key, and wiped", !r && !memcmp(out, want, 64) && !dirty && !mapped);
	no_threads = 0; no_memory = 1;
	ok("no memory: it says so", argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64) == -1);
	no_memory = 0;
	ok("too much memory asked for: it says so", argon2_derive(2, pw, sizeof pw - 1, salt, 32, 1, 4 * 1024 * 1024 + 4, 4, out, 64) == -1);
	r = argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64);
	ok("and works again afterwards", !r && !memcmp(out, want, 64));
	r = argon2_derive(2, pw, sizeof pw - 1, salt, 4, 1, 8, 4, out, 64);        /* too little memory and salt: Argon2 refuses before it asks for any */
	argon2_wait();
	ok("settings that Argon2 refuses: refused, nothing left", r == -1 && !mapped && !dirty);

	/* Fetched beforehand. */
	int got = maps;
	size_t in = 0, pages = 65536 / 4;
	static unsigned char there[65536 / 4];
	argon2_prepare(65536);
	join_parts(fetching);
	if (memory && !mincore(memory, 65536 * 1024, there)) for (size_t i = 0; i < pages; i++) in += there[i] & 1;
	argon2_prepare(65536);
	r = argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64);
	argon2_wait();
	ok("memory fetched beforehand: all there, used, the same key, wiped", in == pages && maps == got + 1 && !r && !memcmp(out, want, 64) && !mapped && !dirty);
	argon2_prepare(65536);
	r = argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64);
	ok("... without waiting until it is there", !r && !memcmp(out, want, 64));
	got = maps;
	argon2_prepare(4096);
	r = argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64);
	argon2_wait();
	ok("... too little of it: given back, and new", maps == got + 2 && !r && !memcmp(out, want, 64) && !mapped && !dirty && !two);
	argon2_prepare(131072);
	r = argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64);
	argon2_wait();
	ok("... more than needed: used, wiped", maps == got + 3 && !r && !memcmp(out, want, 64) && !mapped && !dirty);
	argon2_prepare(65536);
	argon2_forget();
	argon2_forget();
	argon2_wait();
	ok("... not needed after all: given back", !memory && !mapped);
	argon2_prepare(0);
	argon2_prepare(4 * 1024 * 1024 + 4);
	little = 1;
	argon2_prepare(65536);
	ok("little memory left: none is fetched beforehand", !memory && !mapped);
	r = argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64);
	little = 0;
	ok("... and the check works all the same", !r && !memcmp(out, want, 64));
	no_threads = 1;
	argon2_prepare(65536);
	argon2_forget();
	argon2_prepare(65536);
	r = argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64);
	no_threads = 0;
	ok("... no helper threads: given back, and the check works", !r && !memcmp(out, want, 64) && !mapped && !dirty);

	sched_getaffinity(0, sizeof after, &after);
	ok("the program may use the same processors as before, and has the priority it had", CPU_EQUAL(&before, &after) && getpriority(PRIO_PROCESS, 0) == 3);
	int last = 0;
	for (int c = 0; c < CPU_SETSIZE; c++) if (CPU_ISSET(c, &before)) last = c;
	CPU_ZERO(&one); CPU_SET(last, &one); sched_setaffinity(0, sizeof one, &one);
	r = argon2_derive(2, pw, sizeof pw - 1, salt, 32, 4, 65536, 4, out, 64);
	sched_getaffinity(0, sizeof after, &after);
	ok("a program that may use only one processor stays on it", !r && CPU_EQUAL(&one, &after) && !memcmp(out, want, 64));
	sched_setaffinity(0, sizeof before, &before);
	cpu_set_t fast; int f = fast_cores(&fast, &before);
	printf("      (fast cores here: %d)\n", f);
	argon2_wait();

	int st = 0; pid_t child = fork();
	if (!child) { execl("/proc/self/exe", argv[0], "exit", (char *)NULL); _exit(8); }
	waitpid(child, &st, 0);
	ok("a program that ends right after the check has wiped it all", WIFEXITED(st) && WEXITSTATUS(st) == 0);
	printf("%s\n", fails ? "SOME FAILED" : "all passed");
	return fails != 0;
}
