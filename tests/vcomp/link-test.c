/* link-test: vcomp's link to vpower reads each line vpower can send (2026-12-07: "watch-input", for the dimmed screen).
   Build and run: cc -Idesktop/vcomp -o /tmp/link-test tests/vcomp/link-test.c desktop/vcomp/link.c && /tmp/link-test */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include "link.h"
int main(void)
{
	int sv[2], fails = 0;
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv)) { perror("socketpair"); return 1; }
	struct link l;
	link_init(&l, "none");
	l.fd = sv[0];
	const char *in = "take\nrelease\nidle?\nsaver 1\nsaver 0\nwatch-input\nsomething new\nidle?\n";
	if (write(sv[1], in, strlen(in)) < 0) return 1;
	int want[] = { LINK_TAKE, LINK_RELEASE, LINK_IDLE, LINK_SAVER_ON, LINK_SAVER_OFF, LINK_WATCH_INPUT, LINK_IDLE, LINK_NONE };
	for (unsigned i = 0; i < sizeof want / sizeof want[0]; i++) {
		int got = link_next(&l);
		if (got != want[i]) { printf("FAIL line %u: got %d, want %d\n", i, got, want[i]); fails++; }
	}
	link_send(&l, "input");
	char b[32] = "";
	ssize_t n = read(sv[1], b, sizeof b - 1);
	if (n != 6 || strcmp(b, "input\n")) { printf("FAIL sent %zd bytes: \"%s\"\n", n, b); fails++; }
	printf("%s link: %d failures\n", fails ? "FAIL" : "PASS", fails);
	return fails != 0;
}
