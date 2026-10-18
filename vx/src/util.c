/* Small helpers: errors, memory, files, processes, string lists. */
#define _GNU_SOURCE
#include "vx.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

_Noreturn void die(const char *fmt, ...)
{
	va_list ap;
	fputs("vx: error: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	exit(1);
}

void warn(const char *fmt, ...)
{
	va_list ap;
	fputs("vx: warning: ", stderr);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

void info(const char *fmt, ...)
{
	va_list ap;
	fputs("vx: ", stdout);
	va_start(ap, fmt);
	vfprintf(stdout, fmt, ap);
	va_end(ap);
	fputc('\n', stdout);
	fflush(stdout);
}

void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p) die("out of memory");
	return p;
}

void *xrealloc(void *p, size_t n)
{
	p = realloc(p, n ? n : 1);
	if (!p) die("out of memory");
	return p;
}

char *xstrdup(const char *s)
{
	char *d = strdup(s);
	if (!d) die("out of memory");
	return d;
}

char *xasprintf(const char *fmt, ...)
{
	va_list ap;
	char *s;
	va_start(ap, fmt);
	if (vasprintf(&s, fmt, ap) < 0) die("out of memory");
	va_end(ap);
	return s;
}

int mkdir_p(const char *path, unsigned mode)
{
	char *p = xstrdup(path);
	for (char *s = p + 1; *s; s++) {
		if (*s != '/') continue;
		*s = 0;
		if (mkdir(p, 0755) && errno != EEXIST) { free(p); return -1; }
		*s = '/';
	}
	int r = mkdir(p, mode);
	free(p);
	return (r && errno != EEXIST) ? -1 : 0;
}

int rm_rf(const char *path)
{
	struct stat st;
	if (lstat(path, &st)) return errno == ENOENT ? 0 : -1;
	if (!S_ISDIR(st.st_mode)) return unlink(path);
	DIR *d = opendir(path);
	if (!d) return -1;
	struct dirent *e;
	int r = 0;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		char *c = xasprintf("%s/%s", path, e->d_name);
		if (rm_rf(c)) r = -1;
		free(c);
	}
	closedir(d);
	if (rmdir(path)) r = -1;
	return r;
}

char *read_file(const char *path, size_t *len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	size_t cap = 4096, n = 0;
	char *buf = xmalloc(cap);
	for (;;) {
		if (n + 1 >= cap) buf = xrealloc(buf, cap *= 2);
		ssize_t r = read(fd, buf + n, cap - n - 1);
		if (r < 0) { if (errno == EINTR) continue; close(fd); free(buf); return NULL; }
		if (r == 0) break;
		n += r;
	}
	close(fd);
	buf[n] = 0;
	if (len) *len = n;
	return buf;
}

int write_file(const char *path, const void *data, size_t len, unsigned mode)
{
	char *tmp = xasprintf("%s.vxtmp", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
	if (fd < 0) { free(tmp); return -1; }
	const char *p = data;
	while (len) {
		ssize_t w = write(fd, p, len);
		if (w < 0) { if (errno == EINTR) continue; close(fd); unlink(tmp); free(tmp); return -1; }
		p += w; len -= w;
	}
	if (fsync(fd) || close(fd) || rename(tmp, path)) { unlink(tmp); free(tmp); return -1; }
	free(tmp);
	return 0;
}

/* Write everything on the disk that holds dir to the device, once (instead of after every file). */
int sync_fs(const char *dir)
{
	int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0) { warn("cannot open %s: %s", dir, strerror(errno)); return -1; }
	int r = syncfs(fd);
	if (r) warn("cannot write %s to the disk: %s", dir, strerror(errno));
	close(fd);
	return r ? -1 : 0;
}

int run(char *const argv[])
{
	pid_t pid = fork();
	if (pid < 0) return -1;
	if (pid == 0) {
		execvp(argv[0], argv);
		fprintf(stderr, "vx: cannot run %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	int st;
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR) return -1;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

int is_dir(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int exists(const char *path)
{
	struct stat st;
	return lstat(path, &st) == 0;
}

char *trim(char *s)
{
	while (*s == ' ' || *s == '\t') s++;
	char *e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
	return s;
}

void sl_add(struct strlist *l, const char *s)
{
	if (l->n == l->cap) l->v = xrealloc(l->v, (l->cap = l->cap ? l->cap * 2 : 8) * sizeof *l->v);
	l->v[l->n++] = xstrdup(s);
}

int sl_has(const struct strlist *l, const char *s)
{
	for (size_t i = 0; i < l->n; i++)
		if (!strcmp(l->v[i], s)) return 1;
	return 0;
}

static int cmpstr(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

void sl_sort(struct strlist *l)
{
	if (l->n) qsort(l->v, l->n, sizeof *l->v, cmpstr);
}

void sl_free(struct strlist *l)
{
	for (size_t i = 0; i < l->n; i++) free(l->v[i]);
	free(l->v);
	l->v = NULL; l->n = l->cap = 0;
}
