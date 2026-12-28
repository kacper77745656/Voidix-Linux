/* `vworkshop mcp SOCKET SECRET`: started by each Claude Code of the team for the team's tools (workshop.h). It says the secret,
 * by which the app knows who this is, and then only passes lines both ways. It ends when either side does.
 */
#define _GNU_SOURCE
#include "workshop.h"
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int pass(int from, int to)
{
	char t[65536];
	ssize_t n = read(from, t, sizeof t);
	if (n < 0 && errno == EINTR) return 1;
	for (ssize_t at = 0, w; at < n; at += w) if ((w = write(to, t + at, (size_t)(n - at))) < 0) { if (errno != EINTR) return 0; w = 0; }
	return n > 0;
}

int workshop_mcp(const char *path, const char *secret)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (s < 0 || strlen(path) >= sizeof a.sun_path) return 1;
	strcpy(a.sun_path, path);
	if (connect(s, (struct sockaddr *)&a, sizeof a)) { fprintf(stderr, "workshop: the app does not answer: %s\n", strerror(errno)); return 1; }
	if (dprintf(s, "%s\n", secret) < 0) return 1;
	struct pollfd p[2] = { { 0, POLLIN, 0 }, { s, POLLIN, 0 } };
	for (;;) {
		if (poll(p, 2, -1) < 0 && errno != EINTR) return 1;
		if ((p[0].revents && !pass(0, s)) || (p[1].revents && !pass(s, 1))) return 0;
	}
}
