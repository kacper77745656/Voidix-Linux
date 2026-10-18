/* fakesrv: stand-ins for the two system servers the desktop shell talks to, for the shell bench (milestone 7, step 6).
     fakesrv power SOCKET FIFO    plays vpower's shell socket: sends the first state lines to every client that connects, prints each
                                  line a client sends as "FAKE power: LINE"; lines written to FIFO are passed on to all clients:
                                  "push TEXT" sends TEXT, "drop" closes all clients (the shell must reconnect), "quit" ends
     fakesrv launch SOCKET        plays vinit's launch socket: reads "launch ID", prints "FAKE launch: launch ID", answers "ok",
                                  or "error cannot start" for the id "broken", and closes
   Everything goes to stdout, which the bench reads from the console. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define MAXC 8
struct conn { int fd; char buf[512]; size_t len; };

static int listen_on(const char *path)
{
	unlink(path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	strncpy(a.sun_path, path, sizeof a.sun_path - 1);
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) || listen(fd, 4)) { perror("fakesrv: listen"); exit(1); }
	return fd;
}

static void say(const char *kind, const char *line)
{
	printf("FAKE %s: %s\n", kind, line);
	fflush(stdout);
}

static void send_all(struct conn *cs, const char *text)
{
	char b[300];
	int n = snprintf(b, sizeof b, "%s\n", text);
	for (int i = 0; i < MAXC; i++) if (cs[i].fd > 0) (void)!send(cs[i].fd, b, (size_t)n, MSG_NOSIGNAL);
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (argc < 3) return 2;
	int power = !strcmp(argv[1], "power");
	if (power && argc < 4) return 2;
	int lfd = listen_on(argv[2]);
	int ffd = -1;
	if (power) {
		mkfifo(argv[3], 0600);
		ffd = open(argv[3], O_RDWR | O_NONBLOCK);
	}
	struct conn cs[MAXC] = { { 0 } };
	char fifo[600];
	size_t fl = 0;
	say(power ? "power" : "launch", "listening");
	for (;;) {
		struct pollfd pf[2 + MAXC];
		int n = 0, map[MAXC];
		pf[n++] = (struct pollfd){ .fd = lfd, .events = POLLIN };
		pf[n++] = (struct pollfd){ .fd = ffd, .events = POLLIN };
		for (int i = 0; i < MAXC; i++) { map[i] = -1; if (cs[i].fd > 0) { map[i] = n; pf[n++] = (struct pollfd){ .fd = cs[i].fd, .events = POLLIN }; } }
		if (poll(pf, (nfds_t)n, -1) < 0 && errno != EINTR) break;
		if (pf[0].revents & POLLIN) {
			int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
			int placed = 0;
			for (int i = 0; fd >= 0 && i < MAXC && !placed; i++)
				if (cs[i].fd <= 0) { cs[i] = (struct conn){ .fd = fd }; placed = 1; }
			if (fd >= 0 && !placed) close(fd);
			if (placed && power) {
				say("power", "connected");
				const char *init[] = { "volume 40 0", "brightness 8 16", "airplane 0", "wifi connected Home-5G" };
				for (int k = 0; k < 4; k++) { char b[100]; int m = snprintf(b, sizeof b, "%s\n", init[k]); (void)!send(fd, b, (size_t)m, MSG_NOSIGNAL); }
			}
		}
		if (ffd >= 0 && (pf[1].revents & POLLIN)) {
			ssize_t r = read(ffd, fifo + fl, sizeof fifo - 1 - fl);
			if (r > 0) fl += (size_t)r;
			char *nl;
			fifo[fl] = 0;
			while ((nl = memchr(fifo, '\n', fl))) {
				*nl = 0;
				if (!strncmp(fifo, "push ", 5)) send_all(cs, fifo + 5);
				else if (!strcmp(fifo, "drop")) {
					for (int i = 0; i < MAXC; i++) if (cs[i].fd > 0) { close(cs[i].fd); cs[i].fd = 0; }
				} else if (!strcmp(fifo, "quit")) return 0;
				size_t used = (size_t)(nl - fifo) + 1;
				memmove(fifo, fifo + used, fl - used);
				fl -= used;
			}
			if (fl >= sizeof fifo - 1) fl = 0;
		}
		for (int i = 0; i < MAXC; i++) {
			if (map[i] < 0 || !(pf[map[i]].revents & (POLLIN | POLLHUP | POLLERR))) continue;
			struct conn *c = &cs[i];
			ssize_t r = recv(c->fd, c->buf + c->len, sizeof c->buf - 1 - c->len, 0);
			if (r <= 0) { if (power) say("power", "disconnected"); close(c->fd); c->fd = 0; continue; }
			c->len += (size_t)r;
			c->buf[c->len] = 0;
			char *nl;
			while ((nl = memchr(c->buf, '\n', c->len))) {
				*nl = 0;
				say(power ? "power" : "launch", c->buf);
				if (!power) {
					const char *ans = !strcmp(c->buf, "launch broken") ? "error cannot start\n" : "ok\n";
					(void)!send(c->fd, ans, strlen(ans), MSG_NOSIGNAL);
					close(c->fd);
					c->fd = 0;
					break;
				}
				size_t used = (size_t)(nl - c->buf) + 1;
				memmove(c->buf, c->buf + used, c->len - used);
				c->len -= used;
			}
			if (c->fd > 0 && c->len >= sizeof c->buf - 1) c->len = 0;
		}
	}
	return 0;
}
