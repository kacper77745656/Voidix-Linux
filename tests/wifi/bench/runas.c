/* Test helper: run a program as another user keeping only the given
   capabilities (the way vinit starts services), e.g.
     runas 102 net_admin -- /usr/bin/vwifi */
#define _GNU_SOURCE
#include <grp.h>
#include <linux/capability.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc < 5 || strcmp(argv[3], "--")) { fprintf(stderr, "usage: runas UID CAP[,CAP] -- PROGRAM ARGS\n"); return 2; }
	uid_t id = atoi(argv[1]);
	unsigned long long caps = 0;
	for (char *t = strtok(argv[2], ","); t; t = strtok(NULL, ",")) {
		if (!strcmp(t, "net_admin")) caps |= 1ULL << CAP_NET_ADMIN;
		else if (!strcmp(t, "net_raw")) caps |= 1ULL << CAP_NET_RAW;
		else if (!strcmp(t, "net_bind_service")) caps |= 1ULL << CAP_NET_BIND_SERVICE;
		else if (!strcmp(t, "sys_time")) caps |= 1ULL << CAP_SYS_TIME;
		else if (strcmp(t, "none")) { fprintf(stderr, "runas: unknown capability %s\n", t); return 2; }
	}
	prctl(PR_SET_KEEPCAPS, 1, 0, 0, 0);
	if (setgroups(0, NULL) || setgid(id) || setuid(id)) { perror("runas"); return 1; }
	struct __user_cap_header_struct h = { _LINUX_CAPABILITY_VERSION_3, 0 };
	struct __user_cap_data_struct d[2] = { 0 };
	d[0].effective = d[0].permitted = d[0].inheritable = (unsigned)caps;
	d[1].effective = d[1].permitted = d[1].inheritable = (unsigned)(caps >> 32);
	if (syscall(SYS_capset, &h, d)) { perror("capset"); return 1; }
	for (int b = 0; b < 64; b++)
		if (caps & (1ULL << b) && prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, b, 0, 0)) { perror("ambient"); return 1; }
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	execv(argv[4], argv + 4);
	perror(argv[4]);
	return 127;
}
