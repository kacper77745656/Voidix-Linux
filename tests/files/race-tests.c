/* A program that keeps swapping a folder for a link while root copies, shares, moves and removes the tree around it: what a
   sandboxed app could do in Downloads. Nothing outside the tree may be copied, opened to apps or removed (desktop/vapps/fops.c).
   Usage: race-tests [SECONDS]   (run by run-tests.sh) */
#define _GNU_SOURCE
#include "../../desktop/vapps/fops.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char T[200], folder[300], lure[300];
static volatile int stop;

static void *swapper(void *x)
{
	while (!stop) renameat2(AT_FDCWD, folder, AT_FDCWD, lure, RENAME_EXCHANGE);
	return x;
}

static void sh(const char *f, ...) __attribute__((format(printf, 1, 2)));
static void sh(const char *f, ...)
{
	char c[1000];
	va_list ap;
	va_start(ap, f);
	int n = snprintf(c, sizeof c, "cd '%s' && ", T);
	vsnprintf(c + n, sizeof c - (size_t)n, f, ap);
	va_end(ap);
	if (system(c)) fprintf(stderr, "failed: %s\n", c);
}

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* The copy holds the private file itself, not just a link to its folder. */
static int leaked(const char *copy)
{
	char p[400];
	struct stat st;
	snprintf(p, sizeof p, "%s/sub", copy);
	if (lstat(p, &st) || !S_ISDIR(st.st_mode)) return 0;
	strcat(p, "/key");
	return !access(p, F_OK);
}

int main(int argc, char **argv)
{
	double end = now() + (argc > 1 ? atof(argv[1]) : 6);
	int gone = 0, opened = 0, copied = 0, rounds = 0;
	snprintf(T, sizeof T, "%s/voidix-race.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
	if (!mkdtemp(T)) return 2;
	char tree[300], copy[300], moved[300], key[300];
	snprintf(tree, sizeof tree, "%s/d/tree", T);
	snprintf(copy, sizeof copy, "%s/copy", T);
	snprintf(moved, sizeof moved, "%s/moved", T);
	snprintf(key, sizeof key, "%s/private/key", T);
	snprintf(folder, sizeof folder, "%s/sub", tree);
	snprintf(lure, sizeof lure, "%s/d/lure", T);
	for (; now() < end; rounds++) {
		sh("rm -rf d private copy moved; mkdir -p private d/tree/sub; echo secret > private/key; chmod 600 private/key; chmod 700 private; "
		   "ln -s '%s/private' d/lure; cd d/tree; touch 1 2 3 4 5 6 7 8 9", T);
		stop = 0;
		pthread_t t;
		pthread_create(&t, NULL, swapper, NULL);
		struct stat st;
		uint64_t bytes, items;
		for (int i = 0; i < 40; i++) {
			fops_share(tree, 20000);
			fops_measure(tree, &bytes, &items);
			if (!(i & 1 ? fops_copy : fops_import)(tree, copy, NULL, NULL)) copied += leaked(copy);
			fops_remove(copy, NULL, NULL);
		}
		opened += !stat(key, &st) && ((st.st_mode & 077) || st.st_gid == 20000);
		fops_move(tree, moved, NULL, NULL);
		fops_remove(moved, NULL, NULL);
		fops_remove(tree, NULL, NULL);
		stop = 1;
		pthread_join(t, NULL);
		gone += access(key, F_OK) != 0;
	}
	sh("cd / && rm -rf '%s'", T);
	int bad = gone || opened || copied;
	printf("%s  a folder swapped for a link meanwhile (%d rounds): private file removed %d, opened to apps %d, copied %d times\n", bad ? "FAIL" : "PASS", rounds, gone, opened, copied);
	return bad;
}
