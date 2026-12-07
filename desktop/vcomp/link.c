/* The connection to vpower. See link.h. */
#define _GNU_SOURCE
#include "link.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

void link_init(struct link *l, const char *path)
{
	memset(l, 0, sizeof *l);
	l->fd = -1;
	if (path && strcmp(path, "none")) snprintf(l->path, sizeof l->path, "%s", path);
}

int link_expected(const struct link *l)
{
	if (!l->path[0]) return 0;
	char dir[200];
	snprintf(dir, sizeof dir, "%s", l->path);
	char *slash = strrchr(dir, '/');
	if (slash) *slash = 0;
	struct stat st;
	return stat(dir, &st) == 0;
}

int link_connect(struct link *l, const char *state)
{
	if (!l->path[0] || l->fd >= 0) return -1;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(l->path) >= sizeof a.sun_path) { close(fd); return -1; }
	strcpy(a.sun_path, l->path);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	l->fd = fd;
	l->inlen = 0;
	char b[40];
	snprintf(b, sizeof b, "hello %s", state);
	link_send(l, b);
	return l->fd >= 0 ? 0 : -1;
}

void link_close(struct link *l)
{
	if (l->fd >= 0) close(l->fd);
	l->fd = -1;
	l->inlen = 0;
}

void link_send(struct link *l, const char *line)
{
	if (l->fd < 0) return;
	char b[80];
	int n = snprintf(b, sizeof b, "%s\n", line);
	if (send(l->fd, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) link_close(l);
}

int link_next(struct link *l)
{
	if (l->fd < 0) return LINK_NONE;
	for (;;) {
		char *nl = memchr(l->in, '\n', (size_t)l->inlen);
		if (nl) {
			*nl = 0;
			int what = !strcmp(l->in, "take") ? LINK_TAKE : !strcmp(l->in, "release") ? LINK_RELEASE : !strcmp(l->in, "idle?") ? LINK_IDLE :
				   !strcmp(l->in, "saver 1") ? LINK_SAVER_ON : !strcmp(l->in, "saver 0") ? LINK_SAVER_OFF :
				   !strcmp(l->in, "watch-input") ? LINK_WATCH_INPUT : LINK_NONE;
			int used = (int)(nl - l->in) + 1;
			memmove(l->in, l->in + used, (size_t)(l->inlen - used));
			l->inlen -= used;
			if (what != LINK_NONE) return what;
			continue;                                   /* an unknown line: ignored */
		}
		if (l->inlen >= (int)sizeof l->in - 1) l->inlen = 0;
		ssize_t n = recv(l->fd, l->in + l->inlen, sizeof l->in - 1 - (size_t)l->inlen, MSG_DONTWAIT);
		if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { link_close(l); return LINK_GONE; }
		if (n < 0) return LINK_NONE;
		l->inlen += (int)n;
	}
}
