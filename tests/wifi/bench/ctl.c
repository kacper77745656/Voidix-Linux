/* Test helper: send one line to vwifi's control socket as root with every
   capability dropped (the way vpower does) and print the reply.
     ctl 'pause sleep' */
#define _GNU_SOURCE
#include <linux/capability.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc != 2) return 2;
	for (int c = 0; c <= 40; c++) prctl(PR_CAPBSET_DROP, c, 0, 0, 0);
	struct __user_cap_header_struct h = { .version = _LINUX_CAPABILITY_VERSION_3 };
	struct __user_cap_data_struct d[2] = { 0 };
	if (syscall(SYS_capset, &h, d)) { perror("capset"); return 1; }
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/run/vwifi/control" };
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { perror("connect"); return 1; }
	char line[128];
	snprintf(line, sizeof line, "%s\n", argv[1]);
	if (send(fd, line, strlen(line), 0) < 0) { perror("send"); return 1; }
	char buf[512];
	ssize_t n, total = 0;
	while ((n = recv(fd, buf, sizeof buf - 1, 0)) > 0) {
		buf[n] = 0;
		fputs(buf, stdout);
		total += n;
		if (strstr(buf, "end\n")) break;
	}
	return total ? 0 : 1;
}
